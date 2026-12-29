#include "python/PythonRunner.h"

#include "core/config/AppPaths.h"
#include "core/i18n/LanguageManager.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "core/privacy/LogRedact.h"
#include "core/process/ProcessTree.h"
#include "core/telemetry/UsageReporter.h"
#include "python/PythonSetupManager.h"
#include "python/PythonWorker.h"
#include "storage/secure/SecureStorage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1String>
#include <QMetaObject>
#include <QMutex>
#include <QPair>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <memory>

namespace fincept::python {

// ── yfinance_data.py CLI → daemon dispatch translation ───────────────────────
// Returns true if the CLI args were recognised and routed to the persistent
// PythonWorker daemon, avoiding the ~3s subprocess + yfinance/pandas import
// cost. Unrecognised actions return false so the caller falls through to the
// subprocess path (preserves correctness for future actions added to the CLI
// but not yet wired into the daemon dispatch table).
//
// Action names match scripts/yfinance_data.py::_daemon_dispatch.
//
// `expect_json` mirrors RunOptions::expect_json: the daemon reply gets the same
// script-level {"error": ...} envelope check as the subprocess path. Without it
// a payload like {"error": "No data for XYZ"} reached every non-streaming
// caller as success (EquityResearchService then cached the empty result).
static bool extract_error_envelope(const QJsonDocument& doc, QString* out);
static bool route_yfinance_to_daemon(const QStringList& args, bool expect_json, std::function<void(PythonResult)> cb) {
    if (args.isEmpty())
        return false;
    const QString action = args[0];
    QJsonObject payload;

    auto sym = [&](int i) -> QString { return i < args.size() ? args[i] : QString(); };
    auto split_csv = [](const QString& s) {
        QJsonArray a;
        for (const QString& x : s.split(',', Qt::SkipEmptyParts))
            a.append(x.trimmed());
        return a;
    };

    if (action == "quote" || action == "info" || action == "financials" || action == "company_profile" ||
        action == "financial_ratios") {
        if (args.size() < 2)
            return false;
        payload["symbol"] = sym(1);
    } else if (action == "resolve_symbol") {
        // The text may be a company name ("apple inc"), so the remaining
        // arguments are the query, not separate parameters. Routed to the warm
        // daemon because a resolve runs right after a failed load — a cold
        // subprocess would add ~6 s of interpreter + pandas start-up to it.
        if (args.size() < 2)
            return false;
        payload["symbol"] = args.mid(1).join(QLatin1Char(' ')).trimmed();
    } else if (action == "news") {
        if (args.size() < 2)
            return false;
        payload["symbol"] = sym(1);
        payload["count"] = args.size() > 2 ? args[2].toInt() : 20;
    } else if (action == "search") {
        if (args.size() < 2)
            return false;
        payload["query"] = sym(1);
        payload["limit"] = args.size() > 2 ? args[2].toInt() : 50;
    } else if (action == "historical_period") {
        if (args.size() < 2)
            return false;
        payload["symbol"] = sym(1);
        payload["period"] = args.size() > 2 ? args[2] : QStringLiteral("6mo");
        payload["interval"] = args.size() > 3 ? args[3] : QStringLiteral("1d");
    } else if (action == "historical") {
        if (args.size() < 4)
            return false;
        payload["symbol"] = sym(1);
        payload["start_date"] = sym(2);
        payload["end_date"] = sym(3);
        payload["interval"] = args.size() > 4 ? args[4] : QStringLiteral("1d");
    } else if (action == "multiple_ratios" || action == "multiple_profiles") {
        if (args.size() < 2)
            return false;
        payload["symbols"] = split_csv(args[1]);
    } else if (action == "batch_quotes" || action == "batch_sparklines") {
        if (args.size() < 2)
            return false;
        QJsonArray syms;
        for (int i = 1; i < args.size(); ++i)
            syms.append(args[i]);
        payload["symbols"] = syms;
    } else if (action == "batch_all") {
        // batch_all carries a JSON blob (or @file spill). Skip routing for @file
        // — daemon would need separate file-read support. Parse inline JSON.
        if (args.size() < 2 || args[1].startsWith('@'))
            return false;
        auto doc = QJsonDocument::fromJson(args[1].toUtf8());
        if (!doc.isObject())
            return false;
        payload = doc.object();
    } else {
        return false; // unknown action — let subprocess path handle it
    }

    // The reply's heavy handling — the error-envelope check and serialising the
    // whole result back into the JSON text callers expect (megabytes for a long
    // history) — runs on PythonWorker's decode thread as the Prepare step; only
    // the finished PythonResult reaches this thread. The caller's callback is
    // shared, never copied over there, and only the continuation (destroyed on
    // this thread) outlives the step.
    auto shared_cb = std::make_shared<std::function<void(PythonResult)>>(std::move(cb));
    PythonWorker::instance().submit_prepared(
        action, payload,
        [shared_cb, action, expect_json](bool ok, const QJsonObject& result,
                                         const QString& error) -> std::function<void()> {
            // Daemon may legitimately not know an action; fail cleanly so caller
            // sees a structured error instead of a silent hang.
            if (!ok) {
                PythonResult r{false, {}, error.isEmpty() ? ("daemon error for " + action) : error, -1};
                return [shared_cb, r = std::move(r)]() mutable { (*shared_cb)(std::move(r)); };
            }
            QString envelope;
            if (expect_json && extract_error_envelope(QJsonDocument(result), &envelope)) {
                PythonResult r{false, QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)),
                               envelope, 0};
                return [shared_cb, action, r = std::move(r)]() mutable {
                    LOG_WARN("Python", QString("Daemon request failed script=yfinance_data.py action=%1 error=\"%2\"")
                                           .arg(action, privacy::redact_text(r.error.left(200))));
                    (*shared_cb)(std::move(r));
                };
            }
            PythonResult r;
            r.success = true;
            // PythonWorker wraps non-object results (e.g. the bare JSON array
            // that historical_period/historical/batch_sparklines return) under
            // "_value" so its object-callback API always hands back an object.
            // The string-output path callers (e.g. EquityResearchService) expect
            // the same raw JSON the subprocess path prints — a bare array, not a
            // {"_value":[...]} wrapper. Unwrap so both paths are byte-identical.
            if (result.size() == 1 && result.contains(QLatin1String("_value"))) {
                const QJsonValue v = result.value(QLatin1String("_value"));
                QJsonDocument doc;
                if (v.isArray())
                    doc.setArray(v.toArray());
                else if (v.isObject())
                    doc.setObject(v.toObject());
                else
                    doc = QJsonDocument::fromVariant(v.toVariant());
                r.output = QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
            } else {
                r.output = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
            }
            r.exit_code = 0;
            return [shared_cb, r = std::move(r)]() mutable { (*shared_cb)(std::move(r)); };
        });
    return true;
}

// ── Credential catalogue ─────────────────────────────────────────────────────
// Env-var names that SettingsScreen lets the user configure and store in
// SecureStorage (see SettingsScreen.cpp CRED_KEYS). build_python_env() pulls
// each from SecureStorage and injects it into the subprocess env so Python
// scripts that read os.environ.get("FRED_API_KEY") work whether or not the
// user has the variable in their shell. SecureStorage is the source of truth:
// the injected value overrides any inherited shell value.
//
// Keep this list in sync with SettingsScreen.cpp CRED_KEYS. C++-only services
// (Binance/Kraken/Polymarket) are listed too — injection is harmless when no
// Python script reads them, and it future-proofs new scripts.
static const QStringList kManagedCredentialKeys = {
    "ALPHA_VANTAGE_API_KEY", "POLYGON_API_KEY",    "DATABENTO_API_KEY", "FRED_API_KEY",       "NEWSAPI_KEY",
    "BINANCE_API_KEY",       "BINANCE_SECRET_KEY", "KRAKEN_API_KEY",    "KRAKEN_SECRET_KEY",
    "FINNHUB_API_KEY",       "TIINGO_API_KEY",     "QUANDL_API_KEY",    "POLYMARKET_API_KEY", "POLYMARKET_SECRET",
    "POLYMARKET_PASSPHRASE", "POLYMARKET_WALLET",
// Keyed data-connector provider keys (auto-generated; see MCP data_* tools /
// Settings › Credentials). Kept in sync with CredentialsSection.cpp CRED_KEYS
// via the same shared X-macro include.
#define FINCEPT_KEYED_CRED(KEY, NAME) KEY, // NOLINT(cppcoreguidelines-macro-usage) — X-macro list expansion
#include "config/KeyedConnectorCredentials.inc"
#undef FINCEPT_KEYED_CRED
};

// ── Decrypted credential cache ───────────────────────────────────────────────
// build_python_env() runs on the GUI thread for every script spawn and used to
// read all of kManagedCredentialKeys (~90 keys: one SQLite SELECT plus one
// AES-GCM decrypt each) every time. The values are kept here instead, in
// memory only, keyed on SecureStorage::generation() (bumped by every store /
// remove / reset), so a changed key is picked up by the next spawn. Never
// written to disk and never logged; dropped when the terminal locks and at
// quit (forget_credentials()). A pass in which any read FAILED is not cached:
// the next spawn tries again instead of keeping the gap.
namespace {
struct CredentialCache {
    QMutex mutex;
    quint64 generation = 0; // 0 = empty (SecureStorage generations start at 1)
    QList<QPair<QString, QString>> values;
    quint64 warned_generation = 0;
};

CredentialCache& credential_cache() {
    static CredentialCache c;
    return c;
}

std::atomic<PythonRunner*> g_runner{nullptr};
} // namespace

static QList<QPair<QString, QString>> managed_credentials() {
    auto& store = SecureStorage::instance();
    CredentialCache& c = credential_cache();
    const quint64 gen = store.generation();
    {
        QMutexLocker lock(&c.mutex);
        if (c.generation != 0 && c.generation == gen)
            return c.values;
    }
    QElapsedTimer clock;
    clock.start();
    QList<QPair<QString, QString>> values;
    int unreadable = 0;
    for (const QString& key : kManagedCredentialKeys) {
        const SecretRead r = store.read(key); // a failure is logged there, once per key and kind
        if (r.found()) {
            if (!r.value.isEmpty())
                values.append({key, r.value});
        } else if (r.failed()) {
            ++unreadable;
        }
    }
    QMutexLocker lock(&c.mutex);
    if (unreadable == 0) {
        c.generation = gen; // the generation read BEFORE the values: a store meanwhile re-reads next time
        c.values = values;
        LOG_DEBUG("Python", QString("Credentials for Python scripts read count=%1 read_ms=%2")
                                .arg(values.size())
                                .arg(clock.elapsed()));
    } else if (c.warned_generation != gen) {
        c.warned_generation = gen;
        LOG_WARN("Python", QString("Some stored credentials could not be read for Python scripts unreadable=%1; "
                                   "they are left out and read again for the next script")
                               .arg(unreadable));
    }
    return values;
}

void PythonRunner::forget_credentials() {
    CredentialCache& c = credential_cache();
    QMutexLocker lock(&c.mutex);
    c.generation = 0;
    c.values.clear();
}

void PythonRunner::shutdown() {
    if (PythonRunner* r = g_runner.load())
        r->shutdown_now();
    forget_credentials();
}

void PythonRunner::shutdown_now() {
    if (QThread::currentThread() != thread()) {
        LOG_WARN("Python", "Script shutdown requested off the runner's thread; skipped");
        return;
    }
    if (shutting_down_)
        return;
    shutting_down_ = true;
    const int queued = lanes_.waiting();
    lanes_.clear(); // dropped: no callback runs during teardown
    queue_check_.stop();
    const QList<QProcess*> running = proc_buffers_.keys();
    for (QProcess* p : running) {
        p->disconnect(this); // finished / errorOccurred / readyRead no longer reach the runner
        process::kill_tree(p);
    }
    for (QProcess* p : running) {
        if (p->state() != QProcess::NotRunning)
            p->waitForFinished(1000); // aboutToQuit only; the tree is already being killed
        for (const QString& f : p->property("spilled_files").toStringList())
            QFile::remove(f);
        delete p;
    }
    proc_buffers_.clear();
    active_.clear();
    if (!running.isEmpty() || queued > 0)
        LOG_INFO("Python", QString("Scripts stopped for shutdown running=%1 queued=%2").arg(running.size()).arg(queued));
}

// ── Sensitive shell-env stripping ────────────────────────────────────────────
// After SecureStorage injection, drop any *other* credential-shaped variable
// the user may have inherited from their shell. This prevents unrelated keys
// (e.g. a developer's GITHUB_TOKEN, AWS_SECRET_ACCESS_KEY) from leaking into
// Python subprocesses where they'd be visible via /proc/<pid>/environ on
// Linux or process inspection tools elsewhere.
//
// Suffix list narrowed vs. PR #214: we omit bare _TOKEN because legitimate
// non-credential vars use it (CSRF_TOKEN, GITHUB_TOKEN for tooling). The
// kManagedCredentialKeys allow-list is checked first so any key the user
// configured in Settings is preserved, regardless of suffix.
static void strip_unmanaged_credentials(QProcessEnvironment& env, const QStringList& managed) {
    static const QStringList kSuffixes = {
        "_API_KEY", "_SECRET", "_SECRET_KEY", "_ACCESS_TOKEN", "_AUTH_TOKEN", "_PASSWORD", "_PRIVATE_KEY",
    };
    const QStringList all_keys = env.keys();
    for (const QString& k : all_keys) {
        if (managed.contains(k))
            continue; // we just injected this one — keep it
        const QString upper = k.toUpper();
        for (const QString& sfx : kSuffixes) {
            if (upper.endsWith(sfx)) {
                env.remove(k);
                break;
            }
        }
    }
}

// ── Argument-spill opt-in ────────────────────────────────────────────────────
// start_next() can replace an oversized argv entry with "@<temp-path>" to dodge
// the Windows ~32 KB command-line limit. That only works for scripts that
// implement the convention (read the file, delete it, use its contents). It was
// applied unconditionally, so any *other* script handed a >8 KB payload — a
// portfolio config from PortfolioAnalyticsService, a backtest spec from
// BacktestingService, an option chain from OptionChainService, a Databento
// query — received the literal string "@C:\...\fincept_arg_*.json" and failed
// with "malformed JSON" on exactly the inputs that had grown past 8 KB.
//
// So spilling is opt-in: only the scripts verified below (grep `resolve_arg` /
// `startswith("@")` under scripts/) get it.
//
// PREFER stdin FOR NEW LARGE PAYLOADS. PythonRunner::run() takes `stdin_data`;
// it has no size limit, never touches disk, and is invisible to same-user
// process inspection. New scripts should take `--stdin` rather than grow another
// `@file` reader.
static bool script_supports_arg_spill(const QString& script, const QStringList& args) {
    // yfinance_data.py reads `@file` only for its batch_all action; every other
    // action takes plain scalar args and would choke on an "@..." string.
    if (script == QLatin1String("yfinance_data.py"))
        return !args.isEmpty() && args[0] == QLatin1String("batch_all");

    static const QStringList kSpillCapableScripts = {
        // scripts/Analytics/options/*.py — resolve_arg(). No screen calls them; they
        // take a whole option chain as JSON and are run by AI agents through the
        // MCP `python` tool, which goes through run_with_options() like any caller.
        QStringLiteral("Analytics/options/gex_calculator.py"),
        QStringLiteral("Analytics/options/iv_smile.py"),
        QStringLiteral("Analytics/options/iv_surface.py"),
        QStringLiteral("Analytics/options/straddle_simulator.py"),
    };
    return kSpillCapableScripts.contains(script);
}

// ── Watchdog budgets ─────────────────────────────────────────────────────────
// Every spawn gets a kill-timer. Without one, a script blocked on a socket
// holds one of the THREE concurrency slots forever; three such hangs wedge
// every Python-backed feature in the terminal until the app is restarted, and
// nothing is ever shown to the user because the callback simply never fires.
//
// This is a *floor* policy, not a per-script tuning knob: callers that know
// better pass RunOptions::timeout_ms (see BacktestingService). The table below
// only exists because a handful of scripts legitimately run for many minutes
// and their callers live in files this change does not touch.
static constexpr int kDefaultTimeoutMs = 300'000;  //  5 min — ordinary fetch/analytics
static constexpr int kLongRunTimeoutMs = 3'600'000; // 60 min — training / backtests

// Dynamic property the cancel poller sets on a process it kills for
// RunOptions::cancel_token, so finished / errorOccurred report "Cancelled".
static constexpr const char* kPyRunnerCancelledProp = "fincept_cancelled";
// Set when a run's stdout passed RunOptions::max_output_bytes and it was killed.
static constexpr const char* kPyRunnerOutputCappedProp = "fincept_output_capped";

static QString pyrunner_output_capped_message() {
    return QStringLiteral("The script printed more output than allowed and was stopped. Ask it for less data "
                          "(fewer symbols, a shorter period, a summary option).");
}

static int default_timeout_for_script(const QString& script) {
    // Prefix match on the script's directory. These trees train models, build
    // FAISS indexes, run multi-year backtests or drive multi-step LLM agents —
    // minutes is normal for them and 5 min would kill real work.
    //   vision_quant/setup_index.py  — CNN training + index build
    //   ai_quant_lab/qlib_rl.py      — RL training (streams progress for ages)
    //   ai_quant_lab/qlib_rolling_retraining.py
    //   Analytics/backtesting/*      — full backtests / walk-forward / optimise
    //   agents/*                     — LLM agent chains
    static const QStringList kLongRunPrefixes = {
        QStringLiteral("vision_quant/"),
        QStringLiteral("ai_quant_lab/"),
        QStringLiteral("agents/"),
        QStringLiteral("Analytics/backtesting/"),
    };
    for (const QString& p : kLongRunPrefixes) {
        if (script.startsWith(p))
            return kLongRunTimeoutMs;
    }
    return kDefaultTimeoutMs;
}

// ── Script-level error envelope ──────────────────────────────────────────────
// Scripts across the tree print a well-formed `{"error": "..."}` (often with
// `{"success": false}` alongside) to describe a failure. Two things went wrong
// with that before:
//   * on exit 0 the envelope was treated as a *successful* payload, so the
//     caller got success=true with data it could not use and rendered blank;
//   * on a non-zero exit the caller surfaced `result.error`, which was stderr —
//     and stderr is empty in exactly this case, so the real diagnostic sat
//     unread in `result.output`.
// Returns true and fills `*out` when the document carries a usable message.
//
// Deliberately NOT triggered by `success: false` alone: several providers emit
// `{"success": true, "data": {...}, "error": null}`, and BacktestingService
// already unwraps nested `success` flags itself with better messages.
static bool extract_error_envelope(const QJsonDocument& doc, QString* out) {
    if (!doc.isObject())
        return false;
    const QJsonObject obj = doc.object();
    const QJsonValue err = obj.value(QLatin1String("error"));
    if (err.isUndefined() || err.isNull())
        return false; // absent, or explicitly "no error"

    QString msg;
    if (err.isBool()) {
        // `"error": false` is the "no error" half of a boolean flag (databento_provider.py,
        // Analytics/options/*) and must not be read as a failure whose text is "false".
        // `"error": true` is a failure; the explanation, if any, lives in `message`.
        if (!err.toBool())
            return false;
        msg = obj.value(QLatin1String("message")).toString().trimmed();
        if (msg.isEmpty())
            msg = QStringLiteral("Script reported an error");
    } else if (err.isString())
        msg = err.toString();
    else if (err.isObject()) {
        // Error objects ({"error": {"type":"CFTCError","error":"No COT data found…",…}}): show their
        // message, not the raw JSON. Compact JSON only when no message member exists.
        const QJsonObject eo = err.toObject();
        for (const char* key : {"error", "message", "detail"}) {
            const QJsonValue m = eo.value(QLatin1String(key));
            if (m.isString() && !m.toString().trimmed().isEmpty()) {
                msg = m.toString();
                break;
            }
        }
        if (msg.isEmpty())
            msg = QString::fromUtf8(QJsonDocument(eo).toJson(QJsonDocument::Compact));
    } else if (err.isArray())
        msg = QString::fromUtf8(QJsonDocument(err.toArray()).toJson(QJsonDocument::Compact));
    else
        msg = err.toVariant().toString();

    msg = msg.trimmed();
    if (msg.isEmpty() || msg == QLatin1String("{}") || msg == QLatin1String("[]"))
        return false; // `"error": ""` / `{}` is not a failure signal
    *out = msg;
    return true;
}

// While PythonSetupManager is still installing libraries (first run after an
// early launch, or a background sync), an import failure means "not installed
// yet", not "broken" — tell the user that instead of a traceback.
static bool pyrunner_is_import_error(const QString& text) {
    return text.contains(QLatin1String("ModuleNotFoundError")) || text.contains(QLatin1String("No module named")) ||
           text.contains(QLatin1String("ImportError"));
}

static QString pyrunner_setup_pending_message() {
    return PythonRunner::tr("Analytics libraries are still installing (%1%). This feature will work when setup "
                            "finishes.")
        .arg(PythonSetupManager::instance().overall_percent());
}

static QString pyrunner_not_set_up_message() {
    return PythonRunner::tr("Python is not set up yet — click PYTHON ENV · SET UP in the status bar, or open "
                            "Settings → Python Env.");
}

QString PythonRunner::python_unavailable_message() {
    auto& setup = PythonSetupManager::instance();
    if (setup.is_running())
        return pyrunner_setup_pending_message();
    if (setup.is_repairing())
        return tr("The Python environment is being repaired. This feature will work when that is done.");
    return pyrunner_not_set_up_message();
}

// Install on demand. First run installs only the essentials, so an import
// failure usually means "part of the optional full set": say so, and let
// PythonSetupManager offer the full install (status-bar chip). While a run that
// will bring the module is still going, it means "not installed yet". In a
// complete environment it is a real error and the traceback is kept.
static void pyrunner_explain_import_error(PythonResult& result, const QString& script) {
    auto& setup = PythonSetupManager::instance();
    if (setup.is_running() && (setup.running_scope() == SetupScope::Full || !setup.is_core_ready())) {
        result.error = pyrunner_setup_pending_message(); // any ImportError, named module or not
        return;
    }
    const QString text = result.error + QLatin1Char('\n') + result.output;
    const QString explained = setup.explain_missing_module(text, script);
    if (explained != text)
        result.error = explained;
}

// ── Finished-script output decoding ──────────────────────────────────────────
// Turning a finished script's output into its PythonResult — UTF-8 decoding,
// extract_json()'s scan and the parse that validates the payload — is
// O(output), and a large reply (a long history, a big table) is megabytes. A
// pure function of its inputs, so it can run on any thread.
static PythonResult pyrunner_decode_output(const QByteArray& stdout_bytes, const QByteArray& stderr_bytes,
                                           int exit_code, bool is_code, bool expect_json) {
    PythonResult result;
    result.exit_code = exit_code;
    QString stdout_str = QString::fromUtf8(stdout_bytes);
    QString stderr_str = QString::fromUtf8(stderr_bytes);

    if (is_code) {
        // For notebook cells: return raw stdout, not JSON-extracted
        result.success = (exit_code == 0);
        result.output = std::move(stdout_str);
        result.error = std::move(stderr_str);
        return result;
    }

    // For scripts: extract JSON from output.
    //
    // Success used to be `exit_code == 0 && !json_out.isEmpty()`,
    // which laundered two distinct failures into empty success:
    //   * a script printing {"error": "rate limited"} and exiting 0
    //   * extract_json's fallback returning an UNBALANCED fragment
    //     (first bracket → EOF) that never parses
    // Callers then saw success-with-no-rows and rendered a blank
    // screen instead of falling back to cached data.
    QString json_out = extract_json(stdout_str);
    // expect_json=false means "this output is not (only) JSON":
    // hand it over whole. Extracting here replaced text such as
    // `… [done]` or a markdown `[link](url)` with its last
    // bracketed fragment. Every such caller (MCP python tool,
    // notebook runner, SEC workflow node) parses the text itself.
    result.output = (!expect_json || json_out.isEmpty()) ? stdout_str : json_out;
    result.error = std::move(stderr_str);
    result.success = (exit_code == 0);

    if (expect_json) {
        QJsonParseError pe{};
        const QJsonDocument doc = QJsonDocument::fromJson(json_out.toUtf8(), &pe);
        const bool parsed = !json_out.isEmpty() && pe.error == QJsonParseError::NoError;

        if (result.success && !parsed) {
            result.success = false;
            if (result.error.isEmpty()) {
                result.error = json_out.isEmpty()
                                   ? QStringLiteral("script produced no JSON payload")
                                   : QStringLiteral("script produced malformed JSON: %1").arg(pe.errorString());
            }
        }

        // A script-level {"error": ...} envelope is a failure even
        // on exit 0 — and on a NON-zero exit it is the only useful
        // diagnostic, because result.error is stderr and these
        // scripts write their message to stdout. ~412 sites do this.
        QString envelope;
        if (parsed && extract_error_envelope(doc, &envelope)) {
            result.success = false;
            result.error = envelope;
        }
    }
    return result;
}

/// Output up to this size is decoded inline — the thread hop would cost more.
static constexpr qsizetype kPyRunnerInlineDecodeBytes = 64LL * 1024;
/// Off-thread decodes not yet delivered. Runner thread only. While non-zero a
/// small result takes the pool too, so completions keep their finish order.
static int g_pyrunner_decodes_in_flight = 0;

/// Decode a finished script's output and hand the result to `finish` on the
/// runner's thread. Large output is decoded on a one-thread pool (one thread:
/// results come back in the order the scripts finished), so the GUI thread
/// never pays for it. `finish` owns the caller's callback; it is moved into the
/// queued call, never destroyed on the pool thread.
static void pyrunner_decode_then(QObject* runner, QByteArray out, QByteArray err, int exit_code, bool is_code,
                                 bool expect_json, std::function<void(PythonResult)> finish) {
    if (g_pyrunner_decodes_in_flight == 0 && out.size() + err.size() <= kPyRunnerInlineDecodeBytes) {
        finish(pyrunner_decode_output(out, err, exit_code, is_code, expect_json));
        return;
    }
    // A child of the runner (a process-lifetime singleton), so its destructor
    // waits for a decode still running and nothing posts to a dead object.
    static QThreadPool* const pool = [runner]() {
        auto* p = new QThreadPool(runner);
        p->setObjectName(QStringLiteral("PythonRunnerDecode"));
        p->setMaxThreadCount(1);
        return p;
    }();
    ++g_pyrunner_decodes_in_flight;
    (void)QtConcurrent::run(pool, [runner, out = std::move(out), err = std::move(err), exit_code, is_code,
                                   expect_json, finish = std::move(finish)]() mutable {
        PythonResult result = pyrunner_decode_output(out, err, exit_code, is_code, expect_json);
        out = QByteArray(); // the raw output is freed here, not on the runner's thread
        err = QByteArray();
        QMetaObject::invokeMethod(
            runner,
            [finish = std::move(finish), result = std::move(result)]() mutable {
                --g_pyrunner_decodes_in_flight;
                finish(std::move(result));
            },
            Qt::QueuedConnection);
    });
}

/// Why a run was ended on purpose — by its caller or by a repair of the environment — which is
/// then its error text. Empty when it ended by itself, timed out or crashed.
static QString pyrunner_ended_because(const QProcess* proc) {
    if (proc->property(kPyRunnerCancelledProp).toBool())
        return QStringLiteral("Cancelled");
    return process::stop_reason(proc);
}

// Scripts that require NumPy 1.x environment
static const QStringList kNumpy1Scripts = {
    // gluonts_wrapper / functime_wrapper are not listed: they use scikit-learn and
    // statsmodels (numpy2 environment), not the libraries they are named after.
    "vectorbt", "backtesting", "pyportfolioopt", "financepy", "ffn", "ffn_wrapper",
};

PythonRunner& PythonRunner::instance() {
    static PythonRunner s;
    return s;
}

PythonRunner::PythonRunner() {
    g_runner.store(this);
    scripts_dir_ = find_scripts_dir();
    queue_check_.setInterval(1000);
    connect(&queue_check_, &QTimer::timeout, this, &PythonRunner::start_next);

    // Try fast, non-blocking venv detection first
    python_path_ = find_python_sync();

    if (!python_path_.isEmpty()) {
        python_init_done_ = true;
        LOG_INFO("Python", QString("Python environment state=ready interpreter=%1 scripts=%2")
                               .arg(privacy::redact_home(python_path_), privacy::redact_home(scripts_dir_)));
    } else {
        LOG_DEBUG("Python", QString("No managed venv yet, probing the system interpreter scripts=%1")
                                .arg(privacy::redact_home(scripts_dir_)));
        // System python detection requires a process spawn — do it async
        find_python_async();
    }

    // Both signals are emitted on the GUI thread (PythonSetupManager lives
    // there), and `this` as context makes the slots run on our own thread.
    auto& setup = PythonSetupManager::instance();
    connect(&setup, &PythonSetupManager::core_ready, this, &PythonRunner::refresh_interpreter);
    connect(&setup, &PythonSetupManager::setup_complete, this, [this](bool success, const QString&) {
        if (success)
            refresh_interpreter();
    });
    // A repair has moved the environment away and installs it anew: until core_ready() there is
    // no interpreter, and requests are answered with the progress instead of a failed start.
    connect(&setup, &PythonSetupManager::running_changed, this, [this](bool running) {
        if (running && QFileInfo(python_path_).isAbsolute() && !QFileInfo::exists(python_path_)) {
            python_path_.clear();
            start_next();
        }
    });
}

void PythonRunner::refresh_interpreter() {
    const QString resolved = find_python_sync();
    if (resolved.isEmpty())
        return;
    if (resolved != python_path_)
        LOG_INFO("Python", "Python interpreter re-resolved after setup interpreter=" + privacy::redact_home(resolved));
    python_path_ = resolved;
    python_init_done_ = true;
    // PythonWorker restarts its daemon on python_ready; AgentService resumes
    // requests parked while no interpreter existed.
    emit python_ready();
    start_next();
}

bool PythonRunner::is_available() const {
    return !python_path_.isEmpty();
}

QString PythonRunner::python_path() const {
    return python_path_;
}
QString PythonRunner::scripts_dir() const {
    return scripts_dir_;
}

// ── Standard Python environment ──────────────────────────────────────────────
// Shared by PythonRunner::run() and external direct-QProcess callers
// (e.g., AgentService's stdin/stream paths). Anything every Python spawn needs
// — encoding pins, FINCEPT_DATA_DIR, FINAGENT_DATA_DIR, base PYTHONPATH — lives
// here. Script-specific path additions (parent-of-pkg) stay in run().
QProcessEnvironment PythonRunner::build_python_env() const {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // A PYTHONHOME inherited from the user's shell (another Python install) makes
    // the managed venv's interpreter load that install's standard library — or
    // fail to start ("init_fs_encoding"). The managed runtime knows its own home.
    env.remove(QStringLiteral("PYTHONHOME"));
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONDONTWRITEBYTECODE", "1");
    env.insert("PYTHONUNBUFFERED", "1");

    // Cap numeric-library thread pools. BLAS / OpenMP (numpy, qlib, LightGBM,
    // torch) otherwise start one worker per core in every script process, which
    // on a many-core machine starves the terminal and everything else. A value
    // the user already set in their environment is kept.
    const QString numeric_threads = QString::number(qBound(1, QThread::idealThreadCount() / 2, 4));
    for (const char* var : {"OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS", "NUMEXPR_NUM_THREADS",
                            "VECLIB_MAXIMUM_THREADS"}) {
        if (!env.contains(QLatin1String(var)))
            env.insert(QLatin1String(var), numeric_threads);
    }

    // The user's own market, for scripts whose default would otherwise be American.
    for (const auto& [name, value] : fincept::core::market::home_market_environment())
        env.insert(name, value);
    // Some sources name a company in the local script and in English.
    env.insert(QStringLiteral("FINCEPT_UI_LANGUAGE"), fincept::i18n::LanguageManager::instance().current_language());

    const QString install_dir = PythonSetupManager::instance().install_dir();
    env.insert("FINCEPT_DATA_DIR", install_dir);

    // FINAGENT_DATA_DIR: default to <FINCEPT_DATA_DIR>/finagent. Always overwrite
    // so we match what resources.py expects regardless of what the user shell
    // inherited — the app owns its own per-persona storage root.
    env.insert("FINAGENT_DATA_DIR", install_dir + "/finagent");

    // FINAGENT_RUNTIME_CACHE_SIZE: respect user override if already set; otherwise
    // leave unset so persona_registry.py uses its own default (8).
    // (No insert here by design.)

    // Base PYTHONPATH: scripts_dir on front, preserve whatever the user had.
#ifdef _WIN32
    const QChar kPathSep = ';';
#else
    const QChar kPathSep = ':';
#endif
    const QString existing_pypath = env.value("PYTHONPATH");
    QString new_pypath = existing_pypath.isEmpty() ? scripts_dir_ : (scripts_dir_ + kPathSep + existing_pypath);
    env.insert("PYTHONPATH", new_pypath);

    // Inject credentials stored via SettingsScreen → SecureStorage. SecureStorage
    // is the source of truth: any value found there overrides whatever the user's
    // shell happened to have. Without this, Python scripts like fred_data.py that
    // read os.environ.get("FRED_API_KEY") only worked when the user happened to
    // export the variable in their shell before launching the app.
    // Read through the in-memory cache above (see managed_credentials()).
    for (const auto& kv : managed_credentials())
        env.insert(kv.first, kv.second);

    // Strip any other credential-shaped variable the user inherited from their
    // shell. The allow-list above is preserved; everything else matching the
    // sensitive suffixes is removed before the subprocess sees it.
    strip_unmanaged_credentials(env, kManagedCredentialKeys);

    return env;
}

// ── Venv routing ─────────────────────────────────────────────────────────────
// Routes scripts to the correct venv based on their name.

static QString select_venv_for_script(const QString& script) {
    QString lower = script.toLower();
    for (const auto& keyword : kNumpy1Scripts) {
        if (lower.contains(keyword)) {
            return "venv-numpy1";
        }
    }
    return "venv-numpy2";
}

// ── Find Python ──────────────────────────────────────────────────────────────

// Fast, non-blocking detection: checks only file existence (no process spawns)
QString PythonRunner::find_python_sync() const {
    // 1. Use UV-managed venvs from PythonSetupManager (preferred)
    auto& setup = PythonSetupManager::instance();
    QString venv2_py = setup.python_path("venv-numpy2");
    if (QFileInfo::exists(venv2_py)) {
        LOG_DEBUG("Python", "Using managed venv venv=venv-numpy2 interpreter=" + privacy::redact_home(venv2_py));
        return venv2_py;
    }

    QString venv1_py = setup.python_path("venv-numpy1");
    if (QFileInfo::exists(venv1_py)) {
        LOG_DEBUG("Python", "Using managed venv venv=venv-numpy1 interpreter=" + privacy::redact_home(venv1_py));
        return venv1_py;
    }

    // 2. Check venv next to executable (dev / portable)
    QString exe_dir = QCoreApplication::applicationDirPath();
    for (const auto& venv : {"venv-numpy2", "venv-numpy1", "venv", ".venv"}) {
#ifdef _WIN32
        QString candidate = exe_dir + "/" + venv + "/Scripts/python.exe";
#else
        QString candidate = exe_dir + "/" + venv + "/bin/python3";
#endif
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }

    return {}; // No venv found — need async system python check
}

// Async detection: spawns `python --version` without blocking the UI thread
void PythonRunner::find_python_async() {
#ifdef _WIN32
    QString sys_python = "python";
#else
    QString sys_python = "python3";
#endif

    auto* proc = new QProcess(this);

#ifdef _WIN32
    proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* cpa) {
        cpa->flags |= 0x08000000; // CREATE_NO_WINDOW
    });
#endif

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, sys_python](int exit_code, QProcess::ExitStatus) {
                proc->deleteLater();
                if (!python_path_.isEmpty()) {
                    // refresh_interpreter() found the managed venv while this probe
                    // ran — never downgrade it to the system interpreter.
                } else if (exit_code == 0) {
                    python_path_ = sys_python;
                    LOG_INFO("Python", "Python environment state=ready interpreter=" + sys_python + " source=system");
                } else {
                    // Not set up yet is a state, not a fault (Settings > Python offers the setup).
                    LOG_INFO("Python", QString("Python environment state=missing probe_exit=%1").arg(exit_code));
                }
                python_init_done_ = true;
                if (!python_path_.isEmpty()) {
                    emit python_ready();
                }

                // Drain any requests that were queued while we were detecting
                start_next();
            });

    connect(proc, &QProcess::errorOccurred, this, [this, proc, sys_python](QProcess::ProcessError) {
        proc->deleteLater();
        LOG_WARN("Python", QString("No Python interpreter found interpreter=%1 error=\"%2\"")
                               .arg(sys_python, proc->errorString().left(200)));
        python_init_done_ = true;

        // Drain requests queued during detection so they fail fast
        // ("Python not available") instead of sitting in the queue forever.
        start_next();
    });

    proc->start(sys_python, {"--version"});
}

// ── Find Scripts Directory ───────────────────────────────────────────────────

QString PythonRunner::find_scripts_dir() const {
    QString exe_dir = QCoreApplication::applicationDirPath();

    // Check relative to exe: scripts/, ../scripts/, etc.
    // macOS-canonical first: signed bundles must keep scripts/ in
    // Contents/Resources/ (not Contents/MacOS/) — anything other than
    // Mach-Os in MacOS/ makes codesign reject the bundle as malformed.
    QStringList candidates = {
        exe_dir + "/../Resources/scripts", // macOS canonical (.app/Contents/Resources/scripts)
        exe_dir + "/../share/fincept-terminal/scripts", // Linux FHS / Flatpak (cmake --install)
        exe_dir + "/scripts",
        exe_dir + "/../scripts",
        exe_dir + "/../../scripts",
        exe_dir + "/../../../scripts",
        exe_dir + "/../../../../scripts", // deep dev: build/Release/../../scripts
        exe_dir + "/resources/scripts",
    };

    // Also check project root (for dev: fincept-qt/scripts)
    QDir dir(exe_dir);
    while (dir.cdUp()) {
        if (QFileInfo::exists(dir.filePath("scripts/yfinance_data.py"))) {
            return dir.filePath("scripts");
        }
        if (dir.isRoot())
            break;
    }

    for (const auto& c : candidates) {
        if (QFileInfo::exists(c + "/yfinance_data.py")) {
            return QDir::cleanPath(c);
        }
    }

    // Last resort: current directory
    if (QFileInfo::exists("scripts/yfinance_data.py")) {
        return QDir::cleanPath("scripts");
    }

    LOG_WARN("Python", "Scripts directory not found exe_dir=" + privacy::redact_home(exe_dir));
    return exe_dir + "/scripts";
}

// ── Run Script ───────────────────────────────────────────────────────────────

void PythonRunner::run(const QString& script, const QStringList& args, Callback cb, StreamCallback on_line,
                       const QByteArray& stdin_data) {
    RunOptions opts;
    opts.stdin_data = stdin_data;
    run_with_options(script, args, opts, std::move(cb), std::move(on_line));
}

void PythonRunner::run_with_options(const QString& script, const QStringList& args, const RunOptions& opts, Callback cb,
                                    StreamCallback on_line) {
    // Thread-affinity guard. PythonRunner is a QObject singleton living on
    // whatever thread first called instance() — in practice the main thread,
    // because main.cpp warms it at startup. But run() is invoked from
    // anywhere: UI code, services, and (critically) MCP tool handlers that
    // execute on worker threads. If a worker calls into start_next() it ends
    // up doing `new QProcess(this)` from a thread that's NOT this->thread(),
    // which Qt warns about and which leaves the QProcess with bad thread
    // affinity. Destruction of that QProcess later corrupts the heap and the
    // app crashes silently (no WER, no Qt fatal). Marshal back to our own
    // thread so the queue + QProcess creation always happens here.
    if (QThread::currentThread() != this->thread()) {
        Callback cb_copy = std::move(cb);
        StreamCallback on_line_copy = std::move(on_line);
        QMetaObject::invokeMethod(
            this,
            [this, script, args, opts, cb_copy = std::move(cb_copy),
             on_line_copy = std::move(on_line_copy)]() mutable {
                run_with_options(script, args, opts, std::move(cb_copy), std::move(on_line_copy));
            },
            Qt::QueuedConnection);
        return;
    }

    if (python_init_done_ && python_path_.isEmpty()) {
        cb({false, {}, python_unavailable_message(), -1});
        return;
    }

    QString script_path = scripts_dir_ + "/" + script;
    if (!QFileInfo::exists(script_path)) {
        cb({false, {}, "Script not found: " + script_path, -1});
        return;
    }

    // Daemon fast-path: yfinance_data.py runs as a long-lived worker
    // (PythonWorker). Routing single-shot calls through the daemon avoids the
    // ~3s subprocess + import cost and bypasses the max_concurrent_=3 queue
    // bottleneck. Only used when no stream callback is requested — the daemon
    // doesn't surface intermediate stdout lines. Falls through to subprocess
    // if the action isn't supported by the daemon dispatcher.
    if (!on_line && script == QLatin1String("yfinance_data.py")) {
        if (route_yfinance_to_daemon(args, opts.expect_json, cb))
            return;
    }

    // Queue the request and start if under concurrency limit.
    // kTimeoutFromScript defers to the per-tree table; an explicit 0 disables the
    // watchdog, which is why the sentinel is negative rather than 0.
    const bool budget_from_script = opts.timeout_ms == kTimeoutFromScript;
    const int resolved_timeout = budget_from_script ? default_timeout_for_script(script) : opts.timeout_ms;
    // The budget of a whole script folder says how long its longest command may take,
    // not how long this one will: there the command decides. A caller's own budget does.
    const bool long_run = opts.length != RunLength::Auto ? opts.length == RunLength::Long
                          : budget_from_script           ? known_long_run(script, args)
                                               : resolved_timeout <= 0 || resolved_timeout > kDefaultTimeoutMs;

    enqueue({script, args, std::move(cb), std::move(on_line), opts.stdin_data, script_supports_arg_spill(script, args),
             opts.expect_json, resolved_timeout, opts.cancel_token, opts.credential_allowlist, opts.max_output_bytes,
             opts.stream_stdout, long_run});
}

void PythonRunner::enqueue(QueuedRequest request) {
    const bool long_run = request.long_run;
    lanes_.add(std::move(request), long_run);
    start_next();
}

int PythonRunner::running_long() const {
    return static_cast<int>(std::count_if(active_.cbegin(), active_.cend(), [](const ActiveRun& run) {
        return run.long_run || run.started.hasExpired(kDefaultTimeoutMs);
    }));
}

PythonRunner::QueueState PythonRunner::queue_state() const {
    return {static_cast<int>(active_.size()), running_long(), lanes_.waiting(), lanes_.waiting_long(), max_concurrent_};
}

/// Run arbitrary Python code (for notebook/colab cells).
/// Creates a temp file, executes it, returns output.
void PythonRunner::run_code(const QString& code, Callback cb) {
    // Same thread-affinity guard as run(). See the comment there.
    if (QThread::currentThread() != this->thread()) {
        Callback cb_copy = std::move(cb);
        QMetaObject::invokeMethod(
            this, [this, code, cb_copy = std::move(cb_copy)]() mutable { run_code(code, std::move(cb_copy)); },
            Qt::QueuedConnection);
        return;
    }

    if (python_init_done_ && python_path_.isEmpty()) {
        cb({false, {}, python_unavailable_message(), -1});
        return;
    }

    // Write code to a temp file. The filename must be unique even when several
    // run_code() calls fire within the same millisecond (e.g. several notebook
    // cells or tool calls started together). A bare millisecond timestamp collided, so one cell's completion
    // would delete the temp file out from under another still-pending cell
    // ("can't open file … No such file or directory"). A UUID guarantees
    // uniqueness regardless of timing. In the edition's own temp folder
    // (AppPaths::temp()): the OS temp folder is swept by another build's
    // uninstaller (%TEMP%\fincept_*) and shared by every account.
    const QString temp_path = AppPaths::temp_file(QStringLiteral("cell_%1_%2.py")
                                                      .arg(QDateTime::currentMSecsSinceEpoch())
                                                      .arg(QUuid::createUuid().toString(QUuid::Id128)));

    QFile file(temp_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        LOG_ERROR("Python", QString("Temp script file could not be created path=%1 error=\"%2\"")
                                .arg(privacy::redact_home(temp_path), file.errorString()));
        cb({false, {}, "Failed to create temp script file", -1});
        return;
    }
    file.write(code.toUtf8());
    file.close();

    // Queue as a special request — use the temp file path directly
    // A watchdog floor here too: an endless cell would otherwise hold one of the
    // three concurrency slots forever. A notebook cell may legitimately train for
    // a long time, so use the long-run budget rather than the 5-minute default.
    // Nothing says how long this code takes, and a workflow step usually takes
    // seconds: it waits as a short run, and counts as a long one once it proves to be.
    enqueue({"__code__:" + temp_path,
             {},
             std::move(cb),
             {},
             {},
             false,
             true,
             kLongRunTimeoutMs,
             nullptr,
             std::nullopt,
             0,
             true,
             false});
}

void PythonRunner::start_next() {
    // After shutdown() nothing is spawned; queued requests are dropped.
    if (shutting_down_) {
        lanes_.clear();
        return;
    }
    // Cancelled while it waited: answered now, not when its turn would have come.
    const auto cancelled =
        lanes_.take_if([](const QueuedRequest& r) { return r.cancel_token && r.cancel_token->load(); });
    for (const QueuedRequest& r : cancelled)
        r.cb({false, {}, QStringLiteral("Cancelled"), -1});

    // Not while Python detection is still in progress, and not while a repair looks at the
    // environments or moves them (queue_check_ goes on asking).
    if (python_init_done_ && !PythonSetupManager::instance().holds_programs())
        start_waiting();

    // A callback above may have shut the runner down or changed the queue.
    if (shutting_down_)
        return;
    if (lanes_.is_empty())
        queue_check_.stop();
    else if (!queue_check_.isActive())
        queue_check_.start();
    if (const QueueState now = queue_state(); now != last_state_) {
        last_state_ = now;
        emit queue_changed();
    }
}

void PythonRunner::start_waiting() {
    while (auto next = lanes_.take(static_cast<int>(active_.size()), running_long(), max_concurrent_)) {
        QueuedRequest req = std::move(*next);

        if (python_path_.isEmpty()) {
            // Python became unavailable — fail the request
            req.cb({false, {}, python_unavailable_message(), -1});
            continue;
        }

        // Raised since the queue was looked through: never spawn it, never take a slot.
        if (req.cancel_token && req.cancel_token->load()) {
            req.cb({false, {}, QStringLiteral("Cancelled"), -1});
            continue;
        }

        const quint64 run_no = ++last_run_;
        ActiveRun& active = active_[run_no];
        active.long_run = req.long_run;
        active.started.start();

        // Determine if this is inline code or a script file
        bool is_code = req.script.startsWith("__code__:");
        QString script_path;
        QString python_exe = python_path_;
        QString temp_file;

        if (is_code) {
            // Inline code execution (notebook cells)
            temp_file = req.script.mid(9); // strip "__code__:" prefix
            script_path = temp_file;
            // Always use venv-numpy2 for notebook code
            QString venv2 = PythonSetupManager::instance().python_path("venv-numpy2");
            if (QFileInfo::exists(venv2))
                python_exe = venv2;
        } else {
            script_path = scripts_dir_ + "/" + req.script;
            // Route to correct venv based on script name
            QString venv_name = select_venv_for_script(req.script);
            QString venv_py = PythonSetupManager::instance().python_path(venv_name);
            if (QFileInfo::exists(venv_py))
                python_exe = venv_py;
        }

        auto* proc = new QProcess(this);
        QStringList full_args;

        // If the script is inside a sub-package (contains '/'), use -m <module>
        // so Python can resolve relative imports (from .core import ...). This
        // only works if every directory along the path has an `__init__.py` —
        // otherwise the package's `__init__.py` may rely on absolute imports
        // (e.g. `from finagent_core.x import ...`) that resolve against the
        // top-level `sys.path` entry the bare-script invocation sets up via
        // its own `sys.path.insert(...)` bootstrap. When any ancestor dir is
        // missing `__init__.py`, fall back to direct script invocation so the
        // script's bootstrap can run before the failing import.
        bool use_module_form = false;
        if (!is_code && req.script.contains('/')) {
            use_module_form = true;
            QString check_path = scripts_dir_;
            QStringList parts = req.script.split('/');
            parts.removeLast(); // drop the file itself
            for (const QString& p : parts) {
                check_path += "/" + p;
                if (!QFileInfo::exists(check_path + "/__init__.py")) {
                    use_module_form = false;
                    break;
                }
            }
        }
        if (use_module_form) {
            QString module = req.script;
            module.remove(".py");
            module.replace('/', '.');
            full_args << "-m" << module;
        } else {
            full_args << script_path;
        }
        if (!is_code) {
            // Spill large args to temp files to avoid Windows 32KB command-line limit.
            // Python scripts support "@/path/to/file" — they read and delete the file.
            // OPT-IN ONLY: see script_supports_arg_spill(). Spilling for a script
            // that can't read "@file" turns a working call into a parse error.
            static constexpr int kArgSpillThreshold = 8192; // 8 KB
            QStringList spilled_files;
            QStringList safe_args;
            for (const QString& arg : req.args) {
                if (arg.size() > kArgSpillThreshold && req.supports_arg_spill) {
                    // The edition's own temp folder (AppPaths::temp(), owner-only
                    // on POSIX), never a shared name in the OS temp folder.
                    const QString temp_path = AppPaths::temp_file(
                        QStringLiteral("arg_%1.json").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
                    QFile tf(temp_path);
                    if (tf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        // 0600 BEFORE the write. The fallback folder is /tmp on Linux
                        // and macOS, where the default umask leaves the file 0644 —
                        // world-readable. Spilled payloads routinely carry LLM
                        // provider API keys, the Fincept session key and the MCP
                        // bridge token, so any local user could read them off disk
                        // for the lifetime of the file.
                        tf.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                        const QByteArray payload = arg.toUtf8();
                        const bool written = tf.write(payload) == payload.size();
                        const QString write_error = tf.errorString();
                        tf.close();
                        if (written) {
                            safe_args << ("@" + temp_path);
                            spilled_files << temp_path;
                        } else {
                            LOG_ERROR("Python", QString("Argument spill file could not be written script=%1 path=%2 "
                                                        "bytes=%3 error=\"%4\"")
                                                    .arg(req.script, privacy::redact_home(temp_path))
                                                    .arg(payload.size())
                                                    .arg(write_error));
                            QFile::remove(temp_path);
                            safe_args << arg; // fallback: pass as-is (may fail, but don't crash)
                        }
                    } else {
                        LOG_ERROR("Python", QString("Argument spill file could not be written script=%1 path=%2 "
                                                    "bytes=%3 error=\"%4\"")
                                                .arg(req.script, privacy::redact_home(temp_path))
                                                .arg(arg.size())
                                                .arg(tf.errorString()));
                        safe_args << arg; // fallback: pass as-is (may fail, but don't crash)
                    }
                } else {
                    if (arg.size() > kArgSpillThreshold) {
                        // Not spillable. Windows caps the whole command line at
                        // ~32 KB, so this can still fail to start — the fix is to
                        // move the payload to run()'s `stdin_data`, not to spill.
                        LOG_WARN("Python", QString("Script %1 passed a %2 KB argument on argv (no @file support) — "
                                                   "move this payload to stdin")
                                               .arg(req.script)
                                               .arg(arg.size() / 1024));
                    }
                    safe_args << arg;
                }
            }
            full_args.append(safe_args);
            // Store spilled paths so BOTH the finished and errorOccurred handlers
            // can sweep them. Scripts are supposed to delete the file in
            // resolve_arg(), but we must not depend on that — see the comment in
            // the finished handler.
            if (!spilled_files.isEmpty()) {
                // Attach to process via dynamic property for cleanup in both handlers
                proc->setProperty("spilled_files", QVariant::fromValue(spilled_files));
            }
        }

        // Start from the shared base env (encoding pins, FINCEPT_DATA_DIR,
        // FINAGENT_DATA_DIR, base PYTHONPATH = scripts_dir_). Timed with the
        // spawn below: both run on the GUI thread.
        QElapsedTimer spawn_clock;
        spawn_clock.start();
        QProcessEnvironment env = build_python_env();
        const qint64 env_ms = spawn_clock.elapsed();

        // NOTE: do NOT prepend parent-of-pkg (e.g. <scripts>/fincept_mcp) to
        // PYTHONPATH for sub-package scripts. scripts_dir_ is already on
        // PYTHONPATH (see build_python_env), so `python -m fincept_mcp.edgar.main`
        // resolves both the package itself AND its relative imports correctly.
        //
        // Adding parent-of-pkg used to *shadow* third-party libraries: if a
        // local sub-package shares a name with a venv package (e.g. our
        // `<scripts>/fincept_mcp/edgar/` vs the `edgartools` PyPI library which
        // exports module `edgar`), Python's `from edgar import Company` would
        // resolve to the local empty package and fail with `ImportError:
        // cannot import name 'Company' from 'edgar'`. Removing this block
        // fixes the SEC EDGAR tools — and any other tool whose Python deps
        // share a top-level name with a local package. The same trap is why
        // the package is `fincept_mcp`, not `mcp`: with scripts_dir_ on
        // PYTHONPATH, a top-level `scripts/mcp/` hid the `mcp` SDK from every
        // script (agno's MCP tools, rdagents' FastMCP server).

        if (req.credential_allowlist.has_value()) {
            // Agent-started run: only the credentials this script reads.
            const QStringList allowed = req.credential_allowlist.value_or(QStringList{});
            int withheld = 0;
            for (const QString& key : kManagedCredentialKeys) {
                if (!allowed.contains(key) && env.contains(key)) {
                    env.remove(key);
                    ++withheld;
                }
            }
            if (withheld > 0)
                LOG_DEBUG("Python", QString("Withheld %1 credentials the script does not read").arg(withheld));
        }
        proc->setProcessEnvironment(env);
        proc->setWorkingDirectory(scripts_dir_);

        // The script and everything it starts form one tree (Windows: a job
        // object the child is put in before it runs; POSIX: its own process
        // group). Cancel, timeout, output cap and quit kill the whole tree — a
        // wrapper such as `fincept_connector.py run` takes its connector with
        // it — and a script that ends by itself leaves what it started on
        // purpose running (see the finished handler). No console window.
        process::own_tree(proc);

        // Initialize incremental output buffers (carry stream callback from the request)
        proc_buffers_[proc] = {};
        proc_buffers_[proc].on_line = req.on_line;
        proc_buffers_[proc].start_ms = QDateTime::currentMSecsSinceEpoch();
        proc_buffers_[proc].stream_stdout = req.stream_stdout;

        // Helper: drain complete \n-terminated lines from a buffer starting at `offset`,
        // invoke `on_line(line, is_stderr)` per line, advance `offset`. Trailing
        // partial line (no \n yet) stays in the buffer for the next read. A channel
        // that is not streamed (no callback; stdout with RunOptions::stream_stdout
        // = false) is not scanned or decoded at all.
        auto drain_lines = [this, proc](bool is_stderr) {
            while (true) {
                // Look the buffers up afresh on every line: the stream callback may
                // re-enter run() → start_next(), which inserts into proc_buffers_ and
                // can rehash it, leaving any reference taken before the call dangling.
                auto it = proc_buffers_.find(proc);
                if (it == proc_buffers_.end() ||
                    !stream_detail::streams_channel(static_cast<bool>(it->on_line), it->stream_stdout, is_stderr))
                    return;
                const QByteArray& buf = is_stderr ? it->stderr_buf : it->stdout_buf;
                int& off = is_stderr ? it->stderr_streamed : it->stdout_streamed;
                QByteArray line;
                if (!stream_detail::next_line(buf, &off, &line))
                    break;
                const StreamCallback on_line = it->on_line; // copy: the hash entry may move during the call
                on_line(QString::fromUtf8(line), is_stderr);
            }
        };

        // Buffer stdout/stderr incrementally. After each append, drain complete lines
        // to the optional stream callback. The full buffer is still available for the
        // `finished` handler's authoritative parse.
        const qint64 max_output = req.max_output_bytes;
        connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc, drain_lines, max_output]() {
            if (proc->property(kPyRunnerOutputCappedProp).toBool()) {
                (void)proc->readAllStandardOutput(); // already over the cap and being killed: discard
                return;
            }
            proc_buffers_[proc].stdout_buf.append(proc->readAllStandardOutput());
            if (max_output > 0 && proc_buffers_[proc].stdout_buf.size() > max_output) {
                proc->setProperty(kPyRunnerOutputCappedProp, true);
                LOG_WARN("Python", QString("Script output over the cap, stopping it cap_mb=%1").arg(max_output >> 20));
                process::kill_tree(proc);
                return;
            }
            drain_lines(false);
        });
        connect(proc, &QProcess::readyReadStandardError, this, [this, proc, drain_lines]() {
            proc_buffers_[proc].stderr_buf.append(proc->readAllStandardError());
            drain_lines(true);

            // stderr is only ever used as the error text, so only its tail matters.
            // A chatty script (tqdm bars, per-row warnings) under a 60-minute
            // watchdog otherwise grows this buffer without bound. Complete lines were
            // already streamed above, so dropping the head loses nothing.
            constexpr qsizetype kStderrKeepBytes = qsizetype{1} << 20;
            auto it = proc_buffers_.find(proc);
            if (it != proc_buffers_.end() && it->stderr_buf.size() > 2 * kStderrKeepBytes) {
                const qsizetype drop = it->stderr_buf.size() - kStderrKeepBytes;
                it->stderr_buf.remove(0, drop);
                it->stderr_streamed = static_cast<int>(qMax<qsizetype>(0, it->stderr_streamed - drop));
            }
        });

        // Share cb across both slots and gate on a once-flag so exactly one of
        // finished/errorOccurred runs cleanup + cb. (cb was previously MOVED into
        // the finished lambda, leaving errorOccurred holding an empty std::function
        // → std::bad_function_call → app crash on any subprocess FailedToStart or
        // Crash, e.g. a broken venv python or a segfault in numpy/torch/faiss.)
        auto cb = std::make_shared<Callback>(std::move(req.cb));
        auto handled = std::make_shared<std::atomic_bool>(false);
        // Set by the watchdog just before it kills the process, so the completion
        // handlers can report "timed out" rather than a bare crash with no message.
        auto timed_out = std::make_shared<std::atomic_bool>(false);
        // A cancelled run is marked by the cancel poller (RunOptions::cancel_token)
        // setting kPyRunnerCancelledProp on the process just before it kills it, so the
        // completion handlers report "Cancelled".
        const int budget_ms = req.timeout_ms;
        auto script_name = std::move(req.script);

        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, run_no, proc, cb, handled, timed_out, budget_ms, script_name, is_code, temp_file,
                 expect_json = req.expect_json](int exit_code, QProcess::ExitStatus exit_status) {
                    if (handled->exchange(true))
                        return; // errorOccurred already handled this proc
                    // Why it ended, read now: `proc` is gone by the time an
                    // off-thread decode of its output comes back.
                    const bool was_timed_out = timed_out->load();
                    const QString ended_because = pyrunner_ended_because(proc);
                    const bool was_capped = proc->property(kPyRunnerOutputCappedProp).toBool();
                    // Ended by itself (not by the watchdog, a cancel or the output
                    // cap): what it started on purpose — rdagents' log viewer, the
                    // MCP server mcp_tools.py launches — keeps running. Any other
                    // end leaves the rest of the tree to its job's kill-on-close
                    // (Windows), which reaps it when `proc` is deleted below.
                    if (exit_status == QProcess::NormalExit && !was_timed_out && ended_because.isEmpty() && !was_capped)
                        process::release_tree(proc);
                    // Collect any remaining buffered data
                    auto& bufs = proc_buffers_[proc];
                    bufs.stdout_buf.append(proc->readAllStandardOutput());
                    bufs.stderr_buf.append(proc->readAllStandardError());

                    const qint64 duration_ms =
                        bufs.start_ms > 0 ? QDateTime::currentMSecsSinceEpoch() - bufs.start_ms : 0;

                    QByteArray stdout_bytes = std::move(bufs.stdout_buf);
                    QByteArray stderr_bytes = std::move(bufs.stderr_buf);

                    proc_buffers_.remove(proc);

                    // Clean up any spilled arg temp files. The @file convention says
                    // the script deletes them, but that only holds when the script
                    // actually reached its resolve_arg() (it may have exited early,
                    // crashed, or been handed the file for an argument it ignores).
                    // Only errorOccurred used to sweep these, so every *successful*
                    // spilling call leaked one temp file — containing the payload —
                    // into TempLocation for the life of the machine.
                    for (const QString& f : proc->property("spilled_files").toStringList())
                        QFile::remove(f);

                    proc->deleteLater();

                    // Clean up temp file for inline code
                    if (is_code && !temp_file.isEmpty()) {
                        QFile::remove(temp_file);
                    }

                    auto finish = [this, run_no, cb, budget_ms, script_name, is_code, exit_code, duration_ms,
                                   was_timed_out, ended_because, was_capped](PythonResult result) {
                        if (shutting_down_)
                            return; // decoded after shutdown(): nobody is waiting any more
                        if (was_timed_out) {
                            result.success = false;
                            if (result.error.isEmpty())
                                result.error =
                                    QString("Script timed out after %1 s and was killed").arg(budget_ms / 1000);
                        }
                        if (!ended_because.isEmpty()) {
                            result.success = false;
                            result.error = ended_because;
                        }
                        if (was_capped) {
                            result.success = false;
                            result.output.clear();
                            result.error = pyrunner_output_capped_message();
                        }

                        if (!result.success &&
                            (pyrunner_is_import_error(result.error) || pyrunner_is_import_error(result.output)))
                            pyrunner_explain_import_error(result, script_name);

                        if (!result.success && !is_code) {
                            // One line per outcome: the watchdog already wrote the timeout
                            // and the cancel poller the cancel.
                            const QString first_line = result.error.section(QLatin1Char('\n'), 0, 0).left(200);
                            if (was_capped)
                                LOG_ERROR("Python", QString("Script failed script=%1 exit=%2 duration_ms=%3 "
                                                            "reason=output_cap")
                                                        .arg(script_name)
                                                        .arg(exit_code)
                                                        .arg(duration_ms));
                            else if (!was_timed_out && ended_because.isEmpty())
                                LOG_ERROR("Python", QString("Script failed script=%1 exit=%2 duration_ms=%3 reason=error "
                                                            "error=\"%4\"")
                                                        .arg(script_name)
                                                        .arg(exit_code)
                                                        .arg(duration_ms)
                                                        .arg(privacy::redact_text(first_line)));
                            // A timeout was counted by the watchdog; ended on purpose is not a failure.
                            if (!was_timed_out && ended_because.isEmpty())
                                telemetry::UsageReporter::note_python_error(
                                    script_name, QStringLiteral("exit=%1").arg(exit_code), result.error);
                        } else if (!is_code) {
                            if (duration_ms > 10'000)
                                LOG_INFO("Python", QString("Script finished script=%1 duration_ms=%2")
                                                       .arg(script_name)
                                                       .arg(duration_ms));
                            else
                                LOG_DEBUG("Python", QString("Script finished script=%1 duration_ms=%2")
                                                        .arg(script_name)
                                                        .arg(duration_ms));
                        }

                        (*cb)(std::move(result));

                        active_.remove(run_no);
                        start_next(); // drain queue
                    };
                    // Decoding the output (UTF-8, JSON extraction, the validating
                    // parse) is O(output) — off this thread when it is large.
                    pyrunner_decode_then(this, std::move(stdout_bytes), std::move(stderr_bytes), exit_code, is_code,
                                         expect_json, std::move(finish));
                });

        connect(proc, &QProcess::errorOccurred, this,
                [this, run_no, proc, cb, handled, timed_out, budget_ms, is_code, temp_file,
                 error_script = script_name](QProcess::ProcessError err) {
                    // WriteError (the script exited without reading stdin) and ReadError
                    // are not fatal: the process is alive or about to emit finished()
                    // with its real output. Treating them as terminal reported a failure
                    // for a script that went on to print a good result, and freed the
                    // concurrency slot while the process still ran.
                    if (err == QProcess::WriteError || err == QProcess::ReadError || err == QProcess::Timedout) {
                        LOG_DEBUG("Python", QString("Script process I/O error (non-fatal) error=\"%1\"")
                                                .arg(proc->errorString()));
                        return;
                    }
                    if (handled->exchange(true))
                        return; // finished already handled this proc
                    QString error_msg = proc->errorString();
                    // A crash (segfault in numpy/torch, or the watchdog's kill) arrives
                    // here BEFORE finished(), so the output buffered so far would
                    // otherwise be discarded — keep stderr's tail for the message.
                    QString stderr_tail;
                    const auto bufs_it = proc_buffers_.find(proc);
                    if (bufs_it != proc_buffers_.end()) {
                        bufs_it->stderr_buf.append(proc->readAllStandardError());
                        stderr_tail = QString::fromUtf8(bufs_it->stderr_buf.right(2000)).trimmed();
                    }
                    proc_buffers_.remove(proc);
                    // Clean up any spilled arg temp files
                    auto spilled = proc->property("spilled_files").toStringList();
                    for (const QString& f : spilled)
                        QFile::remove(f);
                    proc->deleteLater();
                    if (is_code && !temp_file.isEmpty())
                        QFile::remove(temp_file);
                    QString message = "Process error: " + error_msg;
                    const QString ended_because = pyrunner_ended_because(proc);
                    if (!ended_because.isEmpty())
                        message = ended_because;
                    else if (proc->property(kPyRunnerOutputCappedProp).toBool())
                        message = pyrunner_output_capped_message();
                    else if (timed_out->load())
                        message = QString("Script timed out after %1 s and was killed").arg(budget_ms / 1000);
                    else if (err == QProcess::FailedToStart && PythonSetupManager::instance().is_running())
                        message = pyrunner_setup_pending_message(); // venv still being created
                    else if (err == QProcess::Crashed && !stderr_tail.isEmpty())
                        message += "\n" + stderr_tail;
                    // Timeout / cancel / output cap were logged where they happened.
                    if (!is_code && !timed_out->load() && ended_because.isEmpty() &&
                        !proc->property(kPyRunnerOutputCappedProp).toBool())
                        LOG_ERROR("Python", QString("Script failed script=%1 reason=%2 error=\"%3\"")
                                                .arg(error_script,
                                                     err == QProcess::FailedToStart ? QStringLiteral("start_failed")
                                                                                    : QStringLiteral("crash"),
                                                     privacy::redact_text(error_msg.left(200))));
                    (*cb)({false, {}, message, -1});

                    active_.remove(run_no);
                    start_next(); // drain queue
                });

        const QString started_name = is_code ? QStringLiteral("<cell>") : script_name;
        proc->start(python_exe, full_args);
        // GUI-thread cost of this spawn: the environment (credential reads on a
        // cache miss) plus CreateProcess / fork+exec. Over 50 ms is a visible hitch.
        const qint64 spawn_ms = spawn_clock.elapsed();
        const QString started_line =
            QString("Script started script=%1 lane=%2 active=%3 max=%4 queued=%5 "
                    "timeout_s=%6 env_ms=%7 spawn_ms=%8 tree=%9")
                .arg(started_name, req.long_run ? QStringLiteral("long") : QStringLiteral("short"))
                .arg(active_.size())
                .arg(max_concurrent_)
                .arg(lanes_.waiting())
                .arg(req.timeout_ms / 1000)
                .arg(env_ms)
                .arg(spawn_ms)
                .arg(process::tree_owned(proc) ? QStringLiteral("owned") : QStringLiteral("none"));
        if (spawn_ms >= 50)
            LOG_WARN("Python", "Slow script spawn on the GUI thread: " + started_line);
        else
            LOG_DEBUG("Python", started_line);

        // Secret / large payloads arrive on stdin instead of argv. QProcess
        // buffers the write until the channel is actually open, so this is safe
        // immediately after start() and needs no waitForStarted() (P1).
        //
        // The close is GATED on non-empty stdin_data on purpose. Every existing
        // caller passes nothing and none of them writes to the child's stdin, so
        // leaving the channel untouched in that case keeps the streaming
        // (on_line) and daemon-fallback paths byte-for-byte as they are. Only a
        // caller that opts into stdin gets the EOF it is waiting for.
        if (!req.stdin_data.isEmpty()) {
            proc->write(req.stdin_data);
            proc->closeWriteChannel();
        }

        // Runaway-kill watchdog.
        //
        // This used to be deliberately absent, on the reasoning that several
        // scripts legitimately run for minutes. True — but the consequence was
        // that a script blocked on a socket held one of only max_concurrent_ (3)
        // slots FOREVER, so three hangs silently killed every Python-backed
        // feature in the terminal until restart, with no error surfaced. The
        // supposed cover in mcp/tools/PythonTools.cpp resolves the promise, never
        // the QProcess, so the slot stayed occupied either way.
        //
        // The objection is answered by the budget being per-script-tree rather
        // than blanket (default_timeout_for_script: 60 min for training/backtest/
        // agent trees, 5 min otherwise), and by callers being able to override or
        // disable it via RunOptions::timeout_ms.
        //
        // kill() drives the normal errorOccurred/finished path, so the slot is
        // released and the caller gets a real failure instead of silence.
        if (req.timeout_ms > 0) {
            auto* watchdog = new QTimer(proc);
            watchdog->setSingleShot(true);
            watchdog->setInterval(req.timeout_ms);
            // req.script was moved into script_name above, so name the script from there.
            const QString wd_script = is_code ? QStringLiteral("<cell>") : script_name;
            const int wd_budget = req.timeout_ms;
            connect(watchdog, &QTimer::timeout, proc, [proc, wd_script, wd_budget, timed_out]() {
                if (proc->state() == QProcess::NotRunning)
                    return;
                LOG_ERROR("Python", QString("Script timed out script=%1 budget_ms=%2").arg(wd_script).arg(wd_budget));
                telemetry::UsageReporter::note_python_error(wd_script, QStringLiteral("timeout"), QString());
                timed_out->store(true);
                process::kill_tree(proc);
            });
            watchdog->start();
        }

        // Cancellation (RunOptions::cancel_token). Polled rather than signalled:
        // the token is a plain atomic the caller may raise from any thread, and a
        // 250 ms poll owned by the process (deleted with it) needs no extra
        // cross-thread plumbing. kill() drives the normal finished/errorOccurred
        // path, so the slot is released and the callback reports "Cancelled".
        if (req.cancel_token) {
            auto* cancel_poll = new QTimer(proc);
            cancel_poll->setInterval(250);
            const auto token = req.cancel_token;
            const QString cancel_script = is_code ? QStringLiteral("<cell>") : script_name;
            connect(cancel_poll, &QTimer::timeout, proc, [proc, cancel_poll, token, cancel_script]() {
                if (!token->load())
                    return;
                cancel_poll->stop();
                if (proc->state() == QProcess::NotRunning)
                    return;
                LOG_INFO("Python", QString("Script cancelled script=%1").arg(cancel_script));
                proc->setProperty(kPyRunnerCancelledProp, true);
                process::kill_tree(proc);
            });
            cancel_poll->start();
        }
    }
}

// ── Extract JSON ─────────────────────────────────────────────────────────────

QString extract_json(const QString& output) {
    // Return the LAST complete top-level JSON value in the output.
    //
    // Script/agent stdout is frequently polluted with leading log lines — some
    // of which contain braces (e.g. a Python dict repr like
    // "ERROR ... {'error': {...}, 'status': 401}" leaked onto stdout by a
    // third-party logger). The old "first '{' to end" logic grabbed that dict
    // repr and QJsonDocument::fromJson() then returned null → the caller saw a
    // spurious "exit=0" failure. Our scripts always print their real JSON
    // envelope LAST, so we scan forward tracking brace/bracket depth (respecting
    // double-quoted strings) and keep the final value whose depth returns to 0.
    int best_start = -1, best_end = -1; // [start, end) of the last balanced value
    int cur_start = -1, depth = 0;
    bool in_str = false, esc = false;
    for (int i = 0; i < output.size(); ++i) {
        const QChar c = output[i];
        if (in_str) {
            if (esc)
                esc = false;
            else if (c == '\\')
                esc = true;
            else if (c == '"')
                in_str = false;
            continue;
        }
        if (c == '"') {
            in_str = true;
            continue;
        }
        if (depth == 0) {
            if (c == '{' || c == '[') {
                cur_start = i;
                depth = 1;
            }
        } else {
            if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) {
                    best_start = cur_start;
                    best_end = i + 1;
                }
            }
        }
    }

    if (best_start >= 0)
        return output.mid(best_start, best_end - best_start).trimmed();

    // Fallback: original heuristic (first bracket to end) for partial output.
    int brace = output.indexOf('{');
    int bracket = output.indexOf('[');
    int start = -1;
    if (brace >= 0 && bracket >= 0)
        start = qMin(brace, bracket);
    else if (brace >= 0)
        start = brace;
    else if (bracket >= 0)
        start = bracket;
    if (start < 0)
        return {};
    return output.mid(start).trimmed();
}

} // namespace fincept::python
