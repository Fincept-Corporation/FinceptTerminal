// Multi-provider LLM API client. Sync paths block on QEventLoop and must run on a worker thread.

#include "services/llm/LlmService.h"

#include "auth/AuthManager.h"
#include "core/config/AppConfig.h"
#include "core/config/Brand.h"
#include "core/logging/Logger.h"
#include "core/market/MarketProfile.h"
#include "datahub/DataHub.h"
#include "datahub/TopicPolicy.h"
#include "mcp/GeminiSchema.h"
#include "mcp/McpProvider.h"
#include "mcp/McpService.h"
#include "services/llm/LlmContentExtractors.h"
#include "services/llm/LlmCostLedger.h"
#include "services/llm/LlmErrors.h"
#include "services/llm/LlmHistoryBudget.h"
#include "services/llm/LlmRequestPolicy.h"
#include "services/llm/LlmToolActivity.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/ModelListParse.h"
#include "services/llm/ModelRouter.h"
#include "services/llm/ProviderCatalog.h"
#include "storage/repositories/LlmConfigRepository.h"
#include "storage/repositories/SettingsRepository.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSet>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <memory>
#include <vector>

namespace fincept::ai_chat {

static constexpr const char* kLlmSvcTag = "LlmService";

// The one INFO line per LLM request (policy B.4): who answered, how long, what it
// cost. Never the prompt or the answer.
static void llm_svc_log_request_finished(const LlmResponse& resp, const QString& feature, bool stream,
                                         qint64 duration_ms) {
    if (!Logger::instance().should_log(LogLevel::Info, kLlmSvcTag))
        return;
    QList<LogField> fields{{"provider", resp.provider},
                           {"model", resp.model},
                           {"feature", feature},
                           {"stream", stream},
                           {"duration_ms", duration_ms},
                           {"tokens_in", resp.prompt_tokens},
                           {"tokens_out", resp.completion_tokens},
                           {"result", resp.success ? "ok" : (resp.cancelled ? "cancelled" : "error")}};
    if (resp.cost_usd >= 0)
        fields.append(LogField("cost_usd", resp.cost_usd));
    if (!resp.success && !resp.cancelled)
        fields.append(LogField("error", resp.error));
    LOG_INFO(kLlmSvcTag, logf("LLM request finished", fields));
}

static std::vector<HistoryTurnSize> llm_svc_measure_turns(const std::vector<ConversationMessage>& history,
                                                          qsizetype (*measure)(const ConversationMessage&)) {
    std::vector<HistoryTurnSize> out;
    out.reserve(history.size());
    for (const ConversationMessage& m : history) {
        HistoryTurnSize t;
        t.role = m.role == QLatin1String("system")      ? HistoryTurnSize::Role::System
                 : m.role == QLatin1String("assistant") ? HistoryTurnSize::Role::Assistant
                                                        : HistoryTurnSize::Role::User;
        t.size = measure(m);
        out.push_back(t);
    }
    return out;
}

// The whole conversation is re-posted with every request, so a long AI Chat session would
// eventually exceed the model's context window and every further message would fail. The
// OLDEST turns are dropped once the transcript passes a character budget (~4 chars/token, so
// the 200k default is ~50k tokens — under a 128k window with room for the system prompt, tool
// schemas and the reply); `llm/history_max_chars` overrides, 0 disables. A local model often
// has far less room than that, and Ollama cuts what does not fit without a word, so its real
// context decides there.
LlmService::HistoryToSend LlmService::history_to_send(const QString& user_message,
                                                      const std::vector<ConversationMessage>& history) const {
    std::size_t first_turn = 0; // leading system messages are always sent
    while (first_turn < history.size() && history[first_turn].role == QLatin1String("system"))
        ++first_turn;

    std::size_t keep_from = first_turn;
    const qsizetype max_chars =
        std::max(0, AppConfig::instance().get("llm/history_max_chars", QVariant(200000)).toInt());
    if (max_chars > 0)
        // The text of PDFs has a budget of its own (resolve_media): the chat is about them.
        keep_from = history_keep_from(
            llm_svc_measure_turns(
                history, [](const ConversationMessage& m) -> qsizetype { return m.content.size() - m.attached; }),
            max_chars,
            /*keep_newest=*/true);

    HistoryToSend out;
    if (provider_ == QLatin1String("ollama")) {
        qsizetype fixed = approx_tokens(system_prompt_) + approx_tokens(user_message);
        const bool tools_on = detail::effective_tools_enabled(tools_enabled_);
        if (tools_on)
            fixed += approx_tokens(QString::fromUtf8(QJsonDocument(mcp::McpService::instance().format_tools_for_openai(
                                                                       detail::apply_request_policy(tool_filter_)))
                                                         .toJson(QJsonDocument::Compact)));
        if (const int context = ollama_context_tokens(); context > 0) {
            ModelFacts known;
            known.context_window = context;
            ModelCatalog::learn(provider_, {{model_, known}});
            const ContextFit fit = fit_history_to_context(
                llm_svc_measure_turns(history, [](const ConversationMessage& m) { return approx_tokens(m.content); }),
                fixed, context, max_tokens_);
            keep_from = std::max(keep_from, fit.keep_from);
            if (!fit.request_fits) {
                out.context_notice = context_too_small_notice(context, fit.needed, tools_on);
                LOG_WARN(kLlmSvcTag, logf("Request is larger than the local model's context",
                                          {{"model", model_},
                                           {"context_tokens", context},
                                           {"request_tokens", static_cast<qint64>(fit.needed)}}));
            }
        }
    }

    out.dropped = static_cast<int>(keep_from - first_turn);
    if (out.dropped == 0) {
        out.turns = history;
        return out;
    }
    LOG_WARN(kLlmSvcTag, logf("Conversation too long for the model, oldest messages not sent",
                              {{"provider", provider_}, {"model", model_}, {"dropped", out.dropped}}));
    out.turns.assign(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(first_turn));
    out.turns.insert(out.turns.end(), history.begin() + static_cast<std::ptrdiff_t>(keep_from), history.end());
    return out;
}

void LlmService::note_history(LlmResponse& resp, const HistoryToSend& sent, const QString& media_notice) {
    // The Fincept path drops more on its own, to fit its server's limit, and has counted that.
    resp.history_dropped += sent.dropped;
    QStringList notices{resp.without_tools ? without_tools_notice() : QString(), media_notice,
                        sent.context_notice.isEmpty() ? history_dropped_notice(resp.history_dropped)
                                                      : sent.context_notice};
    notices.removeAll(QString());
    resp.history_notice = notices.join(QLatin1Char(' '));
}

int LlmService::ollama_context_tokens() const {
    const QString root = ollama_root(base_url_);
    const QMap<QString, QString> headers = get_headers();
    HttpResult running = blocking_get(root + QStringLiteral("/api/ps"), headers, 2000);
    if (!running.success)
        return 0;
    int context = parse_ollama_context(running.body, model_);
    if (context > 0)
        return context;

    // The context is only known once the model is loaded. A generate request without a prompt
    // loads it, which the chat request would have to wait for anyway. Not again for a model
    // that is loaded and still not reported (one Ollama runs in its cloud).
    static QMutex unreported_mutex;
    static QSet<QString> unreported;
    const QString key = root + QLatin1Char('\n') + model_;
    {
        QMutexLocker lock(&unreported_mutex);
        if (unreported.contains(key))
            return 0;
    }
    const QByteArray load = QJsonDocument(QJsonObject{{"model", model_}}).toJson(QJsonDocument::Compact);
    if (!eventloop_request("POST", root + QStringLiteral("/api/generate"), load, headers, 120000).success)
        return 0;
    running = blocking_get(root + QStringLiteral("/api/ps"), headers, 2000);
    if (running.success)
        context = parse_ollama_context(running.body, model_);
    if (context == 0) {
        QMutexLocker lock(&unreported_mutex);
        unreported.insert(key);
    }
    return context;
}

// Executor for chat_streaming() requests. A turn can hold its thread for minutes
// (reasoning model + multi-round tool loop); on QThreadPool::globalInstance() that
// starved every other QtConcurrent user. Threads never expire, so each keeps its
// thread_nam() — and its warm TLS connection to the provider — between chat turns.
// Deliberately leaked: it must outlive every singleton a request touches, and a
// static pool would block process exit on an in-flight request.
static QThreadPool& llm_svc_request_pool() {
    static QThreadPool* const pool = []() {
        auto* p = new QThreadPool();
        p->setObjectName(QStringLiteral("fincept-llm"));
        p->setMaxThreadCount(6);
        p->setExpiryTimeout(-1);
        return p;
    }();
    return *pool;
}

// Soft cap on concurrent blocking chat() requests (workflow / agent nodes, the
// non-streaming AI Chat path), so a workflow fanning out many agent nodes can't
// hammer the provider into 429s. Interactive chat_streaming() requests never wait
// on it. Soft because chat() can legitimately be called while another request
// waits on it (a tool inside a running turn that itself calls chat()); a hard
// semaphore would deadlock that nesting once the cap is reached, so after
// kLlmSvcSlotWaitMs a request proceeds without a slot.
constexpr int kLlmSvcMaxConcurrentChats = 4;
constexpr int kLlmSvcSlotWaitMs = 30000;

class LlmSvcChatSlot {
  public:
    LlmSvcChatSlot() = default;
    ~LlmSvcChatSlot() {
        if (held_)
            semaphore().release();
    }
    LlmSvcChatSlot(const LlmSvcChatSlot&) = delete;
    LlmSvcChatSlot& operator=(const LlmSvcChatSlot&) = delete;

    /// Waits for a slot (or the soft-cap timeout). Returns false only when a
    /// request armed on this thread was cancelled while waiting.
    bool acquire() {
        QElapsedTimer waited;
        waited.start();
        while (!semaphore().tryAcquire(1, 100)) {
            if (detail::cancel_requested())
                return false;
            if (waited.elapsed() >= kLlmSvcSlotWaitMs) {
                LOG_WARN(kLlmSvcTag, QString("All %1 chat() slots busy for %2 s — proceeding without one")
                                         .arg(kLlmSvcMaxConcurrentChats)
                                         .arg(kLlmSvcSlotWaitMs / 1000));
                return true;
            }
        }
        held_ = true;
        return true;
    }

  private:
    static QSemaphore& semaphore() {
        static QSemaphore s(kLlmSvcMaxConcurrentChats);
        return s;
    }
    bool held_ = false;
};

// ── Fincept credentials, copied on AuthManager's thread ─────────────────────
// AuthManager's session is plain GUI-thread state, and it is now cleared while
// the app runs (handle_unauthorized forgets a replaced session token, logout,
// key rotation). Requests read the key and X-Session-Token on worker threads,
// so reading session() there raced those writes. AuthManager offers no
// thread-safe accessor (and gets no lock of ours), so this copy is written ONLY
// on AuthManager's thread — on every auth_state_changed / logged_out, and
// whenever a caller on that thread asks — and read by everyone else under its
// own mutex. Lock order: LlmService::mutex_ (ensure_config) → this one.
namespace {
QMutex g_llm_svc_creds_mutex;
QString g_llm_svc_creds_key;   // guarded by g_llm_svc_creds_mutex
QString g_llm_svc_creds_token; // guarded by g_llm_svc_creds_mutex
bool g_llm_svc_creds_seeded = false;
} // namespace

// AuthManager's thread only.
static void llm_svc_refresh_creds_on_auth_thread() {
    auto& am = fincept::auth::AuthManager::instance();
    const QString key = am.fincept_api_key();
    const QString token = am.session().session_token;
    QMutexLocker lock(&g_llm_svc_creds_mutex);
    g_llm_svc_creds_key = key;
    g_llm_svc_creds_token = token;
    g_llm_svc_creds_seeded = true;
}

static void llm_svc_install_creds_mirror() {
    [[maybe_unused]] static const bool installed = []() {
        auto* am = &fincept::auth::AuthManager::instance();
        QObject::connect(am, &fincept::auth::AuthManager::auth_state_changed, am,
                         &llm_svc_refresh_creds_on_auth_thread);
        QObject::connect(am, &fincept::auth::AuthManager::logged_out, am, &llm_svc_refresh_creds_on_auth_thread);
        if (QThread::currentThread() == am->thread())
            llm_svc_refresh_creds_on_auth_thread();
        else
            QMetaObject::invokeMethod(am, &llm_svc_refresh_creds_on_auth_thread, Qt::QueuedConnection);
        return true;
    }();
}

LlmService::FinceptCredentials LlmService::fincept_credentials() {
    llm_svc_install_creds_mirror();
    auto& am = fincept::auth::AuthManager::instance();
    if (QThread::currentThread() == am.thread()) {
        llm_svc_refresh_creds_on_auth_thread(); // live values, and the copy stays current
    } else {
        QMutexLocker lock(&g_llm_svc_creds_mutex);
        if (!g_llm_svc_creds_seeded) {
            // A worker got here before the queued first copy ran (only possible
            // when LlmService is first used off the GUI thread at startup): read
            // directly once, as every request used to.
            lock.unlock();
            return FinceptCredentials{am.fincept_api_key(), am.session().session_token};
        }
    }
    QMutexLocker lock(&g_llm_svc_creds_mutex);
    return FinceptCredentials{g_llm_svc_creds_key, g_llm_svc_creds_token};
}

QString LlmService::handle_fincept_refusal(const HttpResult& r, const QString& sent_session_token) {
    if (r.status == 401 && r.session_expired && !sent_session_token.isEmpty()) {
        // The server says this token is dead: stop sending it from this turn's
        // next round on, before AuthManager's thread has processed the report.
        QMutexLocker lock(&g_llm_svc_creds_mutex);
        if (g_llm_svc_creds_token == sent_session_token)
            g_llm_svc_creds_token.clear();
    }
    const QString error = report_fincept_refusal(r.status, r.body, sent_session_token, r.session_expired);
    if (r.status == 401) {
        // Re-copy once AuthManager has acted on the report (queued behind it):
        // the key or token held here may be the stale half.
        QMetaObject::invokeMethod(&fincept::auth::AuthManager::instance(), &llm_svc_refresh_creds_on_auth_thread,
                                  Qt::QueuedConnection);
    }
    return error;
}

LlmService::LlmService() = default;

LlmService& LlmService::instance() {
    static LlmService s;
    // Start mirroring AuthManager as early as possible (normally on the GUI thread).
    llm_svc_install_creds_mirror();
    return s;
}

void LlmService::reload_config() {
    {
        QMutexLocker lock(&mutex_);
        config_loaded_ = false;
        ensure_config();
    }
    emit config_changed();
}

void LlmService::ensure_config() const {
    // Called with mutex_ held. Cache is one-shot except for Fincept credentials —
    // those re-resolve every call so a login that happens after first ensure_config() doesn't 401 forever.
    if (config_loaded_) {
        if (provider_ == "fincept") {
            // Resolve via AuthManager (session → SecureStorage), through the
            // thread-safe copy: this runs on request threads too. Never the
            // legacy plaintext settings row (CR-08).
            const QString key = fincept_credentials().api_key;
            if (!key.isEmpty())
                api_key_ = key;
        }
        return;
    }

    provider_ = model_ = api_key_ = base_url_ = system_prompt_ = {};
    temperature_ = 0.7;
    // 0 means "no user override → ModelCatalog::reply_limit()". The v15 migration reset legacy 2000 defaults.
    max_tokens_ = 0;
    tools_enabled_ = true;

    auto providers = LlmConfigRepository::instance().list_providers();
    if (providers.is_ok()) {
        for (const auto& c : providers.value()) {
            if (c.is_active) {
                provider_ = c.provider.toLower();
                api_key_ = c.api_key;
                base_url_ = c.base_url;
                model_ = c.model;
                tools_enabled_ = c.tools_enabled;
                break;
            }
        }
        // No active provider — pick the first one.
        if (provider_.isEmpty() && !providers.value().isEmpty()) {
            const auto& c = providers.value().first();
            provider_ = c.provider.toLower();
            api_key_ = c.api_key;
            base_url_ = c.base_url;
            model_ = c.model;
            tools_enabled_ = c.tools_enabled;
        }
    }

    // Nothing configured — default to Fincept with the session key.
    if (provider_.isEmpty()) {
        provider_ = "fincept";
        model_ = "MiniMax-M2.7";
        base_url_ = {};
        LOG_INFO(kLlmSvcTag, "No LLM provider configured — using Fincept default");
    }

    // Fincept key resolves via AuthManager (live session → encrypted
    // SecureStorage). The legacy plaintext settings row is no longer read (CR-08).
    if (provider_ == "fincept") {
        const QString key = fincept_credentials().api_key;
        if (!key.isEmpty())
            api_key_ = key;
    }

    auto gs = LlmConfigRepository::instance().get_global_settings();
    if (gs.is_ok()) {
        temperature_ = gs.value().temperature;
        max_tokens_ = gs.value().max_tokens;
        system_prompt_ = gs.value().system_prompt;
        // Clamp [1, 200] so a corrupt DB row can't lock the loop at 0 or run forever.
        max_tool_rounds_ = std::clamp(gs.value().max_tool_rounds, 1, 200);
    }

    // Default system prompt — primes the model to use the terminal's tools instead of
    // declining tool-feasible requests. Kept short: it is re-sent on every tool round.
    default_system_prompt_ = system_prompt_.trimmed().isEmpty();
    if (default_system_prompt_) {
        system_prompt_ =
            "You are Fincept AI, the assistant inside Fincept Terminal, a professional financial terminal. "
            "You work the terminal the way the user does, through tools: ui_overview (what is open — call it "
            "first), ui_open (open any screen, optionally on a symbol), ui_snapshot (a panel's controls, each "
            "with a ref), ui_act (click, type, select by ref or by the words on a control; several steps per "
            "call), ui_read (a table, text or chart in full), ui_wait (until something loads), ui_screenshot, "
            "ui_workspace (arrange panels and layouts), ui_invoke (the terminal's own commands) and python "
            "(find and run the bundled analytics scripts).\n"
            "\n"
            "Rules:\n"
            "- Use the tools whenever a request needs live data or an action in the terminal; never say you "
            "cannot open screens or read data. Greetings and questions you can answer from knowledge need no "
            "tool call.\n"
            "- Look before you act: ui_overview, then ui_snapshot the panel you need, then act by ref. After "
            "starting a load, ui_wait(until=\"idle\") before reading results.\n"
            "- Every figure you report must come from what the terminal shows or a script returns. Never "
            "invent numbers.\n"
            "- For analytics: python(action=\"search\") to find a script, action=\"info\" for its commands, "
            "then run it.\n"
            "- Orders, money moves, spends and deletions ask the user in the terminal first; if they decline, "
            "stop and say so. Never try to read or type secrets (API keys, passwords, PINs).\n"
            "- Finish with a concise answer in chat: the findings, the numbers and where they came from.";
    }

    config_loaded_ = true;
    const int resolved = resolved_max_tokens();
    const int catalog_cap = ModelCatalog::output_cap(provider_, model_);
    LOG_INFO(kLlmSvcTag, QString("LLM config loaded: provider=%1 model=%2 tools_enabled=%3 "
                                 "max_tokens(user=%4 catalog=%5 resolved=%6)")
                             .arg(provider_, model_, tools_enabled_ ? "TRUE" : "FALSE")
                             .arg(max_tokens_)
                             .arg(catalog_cap)
                             .arg(resolved));
}

LlmService::ConfigSnapshot LlmService::snapshot_config_locked() const {
    // Called with mutex_ held, after ensure_config().
    ConfigSnapshot s;
    s.provider = provider_;
    s.api_key = api_key_;
    s.base_url = base_url_;
    s.model = model_;
    s.system_prompt = system_prompt_;
    if (default_system_prompt_) // read now: the user may have changed their region since the prompt was built
        if (const QString home = core::market::home_market_note(); !home.isEmpty())
            s.system_prompt += QStringLiteral("\n- ") + home;
    s.temperature = temperature_;
    s.max_tokens = max_tokens_;
    s.max_tool_rounds = max_tool_rounds_;
    s.tools_enabled = tools_enabled_;
    s.tool_filter = tool_filter_;
    s.harness_effort = harness_effort_;
    s.feature = route_feature_;
    s.harness_require_key_source = harness_require_key_source_;
    return s;
}

void LlmService::adopt_config_snapshot(const ConfigSnapshot& snap) {
    // Only ever called on a private per-request instance, before its request
    // starts and on the thread that runs it.
    QMutexLocker lock(&mutex_);
    provider_ = snap.provider;
    api_key_ = snap.api_key;
    base_url_ = snap.base_url;
    model_ = snap.model;
    system_prompt_ = snap.system_prompt;
    temperature_ = snap.temperature;
    max_tokens_ = snap.max_tokens;
    max_tool_rounds_ = snap.max_tool_rounds;
    tools_enabled_ = snap.tools_enabled;
    tool_filter_ = snap.tool_filter;
    harness_effort_ = snap.harness_effort;
    route_feature_ = snap.feature;
    harness_require_key_source_ = snap.harness_require_key_source;
    config_loaded_ = true; // never re-read the DB; Fincept still refreshes its key
}

// ── Routes (ModelRouter) ─────────────────────────────────────────────────────

QVector<ModelChoice> LlmService::route_chain(const ChatRoute& route) {
    const QString feature = route.feature.isEmpty() ? QString::fromLatin1(kFeatureAiChat) : route.feature;
    QVector<ModelChoice> chain = ModelRouter::instance().resolve_chain(feature, route.context_id);
    if (!route.skip_harness.isEmpty()) {
        chain.erase(std::remove_if(chain.begin(), chain.end(),
                                   [&route](const ModelChoice& c) {
                                       return c.is_harness() && c.harness_id == route.skip_harness;
                                   }),
                    chain.end());
    }
    if (chain.isEmpty()) {
        ModelChoice fincept;
        fincept.kind = ModelChoice::Kind::Fincept;
        fincept.provider = QStringLiteral("fincept");
        fincept.label = QStringLiteral("Fincept LLM");
        fincept.reason = QStringLiteral("fincept_fallback");
        fincept.vendor = QStringLiteral("Fincept");
        chain.append(fincept);
    }
    return chain;
}

LlmService::ConfigSnapshot LlmService::snapshot_for(const ModelChoice& choice, const QString& feature) {
    ConfigSnapshot s;
    QString legacy_provider;
    {
        QMutexLocker lock(&mutex_);
        ensure_config();
        s = snapshot_config_locked(); // globals + the active provider row (what LlmService always used)
        legacy_provider = provider_;
    }
    s.feature = feature;
    s.harness_effort.clear();
    s.harness_require_key_source = true;
    switch (choice.kind) {
        case ModelChoice::Kind::Harness:
            s.provider = choice.provider_id();
            s.model = choice.model;
            s.api_key.clear(); // a harness authenticates with the user's own CLI setup
            s.base_url.clear();
            s.tools_enabled = true; // the request's ToolPolicy still decides
            s.harness_effort = choice.effort;
            s.harness_require_key_source = choice.require_api_key_source;
            break;
        case ModelChoice::Kind::Fincept: {
            const bool row_is_fincept = legacy_provider == QLatin1String("fincept");
            s.provider = QStringLiteral("fincept");
            if (!choice.model.isEmpty())
                s.model = choice.model;
            else if (!row_is_fincept)
                s.model = QStringLiteral("MiniMax-M2.7");
            s.base_url.clear();
            if (!row_is_fincept)
                s.tools_enabled = true;
            s.api_key = fincept_credentials().api_key;
            break;
        }
        case ModelChoice::Kind::Api:
            if (!choice.profile_id.isEmpty()) {
                const auto p = LlmProfileRepository::instance().get_profile(choice.profile_id);
                if (p.is_ok()) {
                    const LlmProfile& prof = p.value();
                    s.provider = prof.provider.toLower();
                    s.model = prof.model_id;
                    s.api_key = prof.api_key;
                    s.base_url = prof.base_url;
                    s.temperature = prof.temperature;
                    if (prof.max_tokens > 0)
                        s.max_tokens = prof.max_tokens;
                    if (!prof.system_prompt.trimmed().isEmpty())
                        s.system_prompt = prof.system_prompt;
                    s.tools_enabled = true;
                }
            }
            // No profile: the active provider row — already in the snapshot.
            break;
    }
    // The workflow's Tool Picker, for one, reads text from upstream nodes and only names a tool:
    // the next node runs it, under the workflow's own checks.
    if (!feature_uses_tools(feature))
        s.tools_enabled = false;
    return s;
}

void LlmService::stamp_route(LlmResponse& resp, const ModelChoice& choice, const ConfigSnapshot& cfg,
                             const QString& fallback_notice) {
    resp.provider = choice.provider_id();
    if (resp.model.isEmpty())
        resp.model = cfg.model; // a harness reports its own; the others answer with the configured one
    resp.route_label = choice.label;
    if (choice.is_harness() && !resp.model.isEmpty() && resp.model != choice.model)
        resp.route_label = ModelRouter::harness_label(choice.label.section(QStringLiteral(" · "), 0, 0), resp.model,
                                                      choice.effort);
    resp.fallback_notice = fallback_notice;
    resp.billing_note = ModelRouter::billing_note(choice);
}

void LlmService::enter_cost(LlmResponse& resp, const ModelChoice& choice, const ConfigSnapshot& cfg) {
    // Fincept's models cost credits, a model on this computer nothing: no dollars to count.
    if (choice.is_fincept() || ModelPrices::is_local(cfg.provider))
        return;
    AnswerCost cost;
    if (choice.is_harness()) {
        cost.usd = resp.cost_usd;
        if (cost.usd < 0 && !resp.success && !resp.harness_output_started)
            return; // it never ran
    } else {
        if (resp.requests.isEmpty() && !resp.success)
            return; // refused before a model ran
        cost = answer_cost(model_prices(), cfg.provider, cfg.model, cfg.base_url, resp.requests,
                           QDateTime::currentDateTimeUtc());
        resp.cost_usd = cost.usd;
        resp.cost_partial = cost.partial;
    }
    // The ledger is the GUI thread's; this runs before the answer reaches its chat.
    QMetaObject::invokeMethod(
        qApp, [chat = detail::t_chat_session_id, cost]() { LlmCostLedger::instance().add(chat, cost); },
        Qt::QueuedConnection);
}

// ============================================================================
// Accessors
// ============================================================================

QString LlmService::active_provider() const {
    // What answers AI Chat now: the first choice of its route.
    return ModelRouter::instance().resolve(QString::fromLatin1(kFeatureAiChat)).provider_id();
}

QString LlmService::active_model() const {
    const ModelChoice c = ModelRouter::instance().resolve(QString::fromLatin1(kFeatureAiChat));
    if (!c.model.isEmpty() || c.is_harness())
        return c.model; // a harness without a model = the CLI's default
    QMutexLocker lock(&mutex_);
    ensure_config();
    return c.is_fincept() && provider_ != QLatin1String("fincept") ? QStringLiteral("MiniMax-M2.7") : model_;
}

QString LlmService::active_api_key() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return api_key_;
}

QString LlmService::active_base_url() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return base_url_;
}

double LlmService::active_temperature() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return temperature_;
}

int LlmService::active_max_tokens() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return max_tokens_;
}

int LlmService::reply_limit_for(const ModelChoice& choice) {
    if (choice.is_harness())
        return 0;
    const ConfigSnapshot s = snapshot_for(choice, QString::fromLatin1(kFeatureAiChat));
    const int sent = ModelCatalog::reply_limit(s.provider, s.model, s.max_tokens, /*streamed=*/true);
    return sent > 0 ? sent : ModelCatalog::output_cap(s.provider, s.model);
}

int LlmService::active_max_tool_rounds() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return max_tool_rounds_;
}

bool LlmService::tools_enabled() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return tools_enabled_;
}

bool LlmService::is_configured() const {
    // A route always ends with Fincept LLM, so something can answer; only a
    // blocked provider chosen explicitly is "not configured".
    const ModelChoice c = ModelRouter::instance().resolve(QString::fromLatin1(kFeatureAiChat));
    if (c.kind != ModelChoice::Kind::Api)
        return true;
    QMutexLocker lock(&mutex_);
    ensure_config();
    return !ProviderCatalog::is_blocked(c.provider, c.profile_id.isEmpty() ? base_url_ : QString());
}

ResolvedLlmProfile LlmService::resolve_profile(const QString& context_type, const QString& context_id) const {
    return LlmProfileRepository::instance().resolve_for_context(context_type, context_id);
}

ResolvedLlmProfile LlmService::agent_model() const {
    ResolvedLlmProfile p = resolve_profile(QStringLiteral("agent"));
    if (p.provider.isEmpty()) {
        // No profile and no active row: the row this service settled on (the first one, else Fincept).
        QMutexLocker lock(&mutex_);
        ensure_config();
        p.provider = provider_;
        p.model_id = model_;
        p.api_key = api_key_;
        p.base_url = base_url_;
        p.temperature = temperature_;
        p.max_tokens = max_tokens_;
    }
    if (p.provider.compare(QLatin1String("fincept"), Qt::CaseInsensitive) == 0) {
        // The signed-in account's key, as in ensure_config(): the stored one may be from an old login.
        if (const QString key = fincept_credentials().api_key; !key.isEmpty())
            p.api_key = key;
    }
    return p;
}

// static
QJsonObject LlmService::profile_to_json(const ResolvedLlmProfile& p) {
    // Only fields the Python model constructor accepts. profile_id / profile_name are internal metadata —
    // sending them lands in extra_model_kwargs and fails as unexpected kwargs.
    QJsonObject obj;
    obj["provider"] = p.provider;
    obj["model_id"] = p.model_id;
    obj["api_key"] = p.api_key;
    // An empty address means the provider's own. The agent side does not know every one of them,
    // and an OpenAI-compatible client without an address sends the request, key included, to OpenAI.
    obj["base_url"] = ProviderCatalog::sdk_base_url(p.provider, p.base_url);
    obj["temperature"] = p.temperature;
    // A profile may hold up to 128000; the Fincept API 422s anything above its
    // ceiling, so a Fincept-backed agent gets the clamped value. Other
    // providers keep the profile's own number.
    // A profile with max_tokens <= 0 has no limit set: omit the key (sending 0
    // made the provider reject or truncate the request) and let the agent side
    // apply its default.
    if (p.max_tokens > 0)
        obj["max_tokens"] = p.provider.compare(QLatin1String("fincept"), Qt::CaseInsensitive) == 0
                                ? std::min(p.max_tokens, ModelCatalog::kFinceptMaxOutputTokens)
                                : p.max_tokens;
    if (!p.system_prompt.isEmpty())
        obj["system_prompt"] = p.system_prompt;
    return obj;
}

int LlmService::resolved_max_tokens(bool streamed) const {
    // Called with mutex_ held.
    return ModelCatalog::reply_limit(provider_, model_, max_tokens_, streamed);
}

void LlmService::learn_output_cap() const {
    if (provider_ != QLatin1String("anthropic") || max_tokens_ > 0 || ModelCatalog::output_cap(provider_, model_) > 0)
        return;
    static QMutex asked_mutex;
    static QSet<QString> asked; // model ids, whatever the answer was
    {
        QMutexLocker lock(&asked_mutex);
        if (asked.contains(model_))
            return;
        asked.insert(model_);
    }
    // GET /v1/models/{id}: the list URL without its page size, plus the id.
    const QString list_url = ProviderCatalog::models_endpoint(provider_, base_url_).section(QLatin1Char('?'), 0, 0);
    if (list_url.isEmpty())
        return;
    const HttpResult r =
        blocking_get(list_url + QLatin1Char('/') + QString::fromLatin1(QUrl::toPercentEncoding(model_)),
                     get_models_headers(provider_, api_key_), 5000);
    if (r.success)
        ModelCatalog::learn(provider_, parse_model_facts(provider_, r.body));
}

QString LlmService::get_endpoint_url() const {
    // Called with mutex_ held.
    const QString& p = provider_;

    // Blocked provider (AtlasCloud, removed) — refuse to resolve any endpoint,
    // including a base_url that was hand-pointed at the host. do_request /
    // do_streaming_request already block earlier with a clear message; this is
    // the last-line backstop for any other caller.
    if (ProviderCatalog::is_blocked(p, base_url_))
        return {};

    // Fincept sync chat endpoint (async lives in fincept_async_request).
    // The only provider whose route is not derivable from a base_url, so it is
    // the only one ProviderCatalog::chat_endpoint leaves to the caller.
    if (p == "fincept")
        return fincept::AppConfig::instance().api_base_url() + "/research/chat";

    // Everything else — default hosts, custom/proxy base_urls, and Gemini's
    // native `:generateContent` path — is composed by ProviderCatalog.
    //
    // This used to be a hand-maintained copy of that function, kept in step by
    // a comment. It drifted: ProviderCatalog grew a `default_base_url` fallback
    // for providers whose host lives there rather than in the switch (AstraFlow,
    // AstraFlow CN), while this copy special-cased only AIHubMix and returned an
    // empty string for the other two. A user who cleared the prefilled base_url
    // then got "No endpoint URL for provider: astraflow" from chat while every
    // UI surface, reading ProviderCatalog, showed a working endpoint. Delegating
    // removes the mirror rather than re-synchronising it.
    return ProviderCatalog::chat_endpoint(p, base_url_, model_);
}

QMap<QString, QString> LlmService::get_headers() const {
    // Called with mutex_ held.
    QMap<QString, QString> h;
    const QString& p = provider_;

    if (const auto [name, value] = ProviderCatalog::auth_header(p, api_key_); !name.isEmpty())
        h[QString::fromLatin1(name)] = QString::fromUtf8(value);
    if (p == "anthropic") {
        h["anthropic-version"] = "2023-06-01";
    } else if (p == "fincept") {
        // session_token only lives in AuthManager. This runs on request threads,
        // so it is read through the copy made on AuthManager's thread (never
        // session() itself, which that thread may be clearing right now).
        const QString session_token = fincept_credentials().session_token;
        if (!session_token.isEmpty())
            h["X-Session-Token"] = session_token;
        h["User-Agent"] = brand::user_agent(); // Cloudflare requires it.
    } else if (p == "openrouter") {
        // Attribution for the openrouter.ai/rankings leaderboard.
        h["HTTP-Referer"] = "https://finceptterminal.ai";
        h["X-Title"] = "Fincept Terminal";
    }
    return h;
}

LlmResponse LlmService::do_request(const QString& user_message, const std::vector<ConversationMessage>& history) {
    // An agent harness (ModelRouter route "harness:<id>"): the same branch point
    // as the Fincept special case below.
    if (ProviderCatalog::is_harness(provider_))
        return do_harness_request(user_message, history, {});

    LlmResponse resp;

    if (ProviderCatalog::is_blocked(provider_, base_url_)) {
        resp.error = "AtlasCloud has been banned by Fincept and cannot be used.";
        return resp;
    }

    QString url = get_endpoint_url();
    if (url.isEmpty()) {
        resp.error = "No endpoint URL for provider: " + provider_;
        return resp;
    }

    auto hdr = get_headers();
    QJsonObject req_body;
    // What this request may run. Offering no tools is not enough: a reply can still name one.
    const ToolScope scope = detail::request_tool_scope(tools_enabled_, tool_filter_);
    bool written_by_model = true; // resp.content; raw tool output shown in its place is not

    if (provider_ == "anthropic") {
        learn_output_cap();
        req_body = build_anthropic_request(user_message, history, false);
    } else if (provider_ == "gemini" || provider_ == "google") {
        req_body = build_gemini_request(user_message, history);
        // Auth via x-goog-api-key header — do NOT append ?key= (would leak into access logs).
    } else if (provider_ == "fincept") {
        // Fincept uses two separate endpoints:
        // Primary response → async (submit + poll, returns richer model output)
        // Follow-ups (tool results) → sync /research/chat
        LOG_DEBUG(kLlmSvcTag, "do_request: routing to fincept_async_request");
        return fincept_async_request(user_message, history);
    } else {
        req_body = build_openai_request(user_message, history, false, true);
    }

    LOG_DEBUG(kLlmSvcTag, QString("POST %1 provider=%2 model=%3").arg(log_url(url), provider_, model_));

    auto http = blocking_post(url, req_body, hdr);

    if (!http.success) {
        resp.error = http.error;
        if (http.given_up)
            detail::note_given_up(resp);
        if (http.cancelled)
            LOG_DEBUG(kLlmSvcTag, logf("Chat request cancelled", {{"provider", provider_}, {"model", model_}}));
        else
            LOG_ERROR(kLlmSvcTag, logf("Chat request failed", {{"provider", provider_},
                                                               {"model", model_},
                                                               {"status", http.status},
                                                               {"error", http.error}}));
        return resp;
    }

    auto doc = QJsonDocument::fromJson(http.body);
    if (doc.isNull()) {
        resp.error = "Failed to parse response JSON";
        LOG_ERROR(kLlmSvcTag, logf("Chat response is not valid JSON",
                                   {{"provider", provider_}, {"model", model_}, {"bytes", http.body.size()}}));
        return resp;
    }
    QJsonObject rj = doc.object();
    // `resp` carries the tokens and the end of the turn from here on: each further round adds
    // its own, and a turn that fails later still reports what it used.
    parse_usage(resp, rj, provider_);
    detail::note_reply_end(resp, rj, req_body);

    if (provider_ == "anthropic") {
        QJsonArray content = rj["content"].toArray();
        QString stop_reason = rj["stop_reason"].toString();

        // Check for tool_use blocks
        if (stop_reason == "tool_use") {
            LOG_DEBUG(kLlmSvcTag, "Anthropic requested tool_use");

            // Build follow-up messages: original + assistant turn + tool results
            QJsonArray loop_msgs = req_body["messages"].toArray();
            loop_msgs.append(QJsonObject{{"role", "assistant"}, {"content", content}});

            QJsonArray tool_results;
            for (const auto& block_val : content) {
                QJsonObject block = block_val.toObject();
                if (block["type"].toString() != "tool_use")
                    continue;
                if (detail::cancel_requested()) {
                    resp.cancelled = true;
                    resp.error = "Request cancelled";
                    return resp;
                }
                QString tool_id = block["id"].toString();
                QString tool_name = block["name"].toString();
                QJsonObject input = block["input"].toObject();

                LOG_DEBUG(kLlmSvcTag, "Executing Anthropic tool: " + tool_name);
                const QString bare = detail::tool_display_name(tool_name);
                detail::emit_tool_progress(bare, input);
                QElapsedTimer tool_timer;
                tool_timer.start();
                auto tr = detail::execute_tool_call(tool_name, input, scope);
                emit_tool_done(bare, input, tr, tool_timer.elapsed());
                tool_results.append(
                    QJsonObject{{"type", "tool_result"},
                                {"tool_use_id", tool_id},
                                {"content", detail::encode_tool_result_for_llm(bare, tr)}});
            }

            loop_msgs.append(QJsonObject{{"role", "user"}, {"content", tool_results}});

            // ── Multi-round tool loop ──
            // Previously this was a SINGLE follow-up with NO tools attached, so
            // the model could execute exactly one tool and never chain a second
            // (multi-step flows like "create a portfolio then add assets" broke).
            // We now loop, re-advertising the tool set each round, until the
            // model returns a final text answer or we hit the round cap.
            const int kMaxRounds = active_max_tool_rounds();
            // Rounds cap the token spend; the deadline caps the wait. See ToolLoopBudget.
            detail::ToolLoopBudget ant_budget(kMaxRounds);
            for (int round = 0; !ant_budget.exhausted(); ++round) {
                if (detail::cancel_requested()) {
                    resp.cancelled = true;
                    resp.error = "Request cancelled";
                    return resp;
                }
                ant_budget.note_round();
                const QJsonArray ant_tools = build_anthropic_tools();
                QJsonObject fu;
                fu["model"] = model_;
                fu["messages"] = loop_msgs;
                fu["max_tokens"] = resolved_max_tokens();
                apply_temperature(fu);
                if (!system_prompt_.isEmpty())
                    fu["system"] = system_prompt_;
                if (!ant_tools.isEmpty())
                    fu["tools"] = ant_tools;

                auto fu_http = blocking_post(url, fu, hdr);
                if (!fu_http.success) {
                    resp.error = "Anthropic tool follow-up failed: " + fu_http.error;
                    if (fu_http.given_up)
                        detail::note_given_up(resp);
                    return resp;
                }
                auto fu_doc = QJsonDocument::fromJson(fu_http.body);
                if (fu_doc.isNull()) {
                    resp.error = "Anthropic tool follow-up parse error";
                    return resp;
                }
                const QJsonObject frj = fu_doc.object();
                {
                    LlmResponse round_usage;
                    parse_usage(round_usage, frj, provider_);
                    detail::add_usage(resp, round_usage);
                }
                detail::note_reply_end(resp, frj, fu);
                const QJsonArray fcontent = frj["content"].toArray();

                if (frj["stop_reason"].toString() != "tool_use") {
                    resp.content =
                        extract_anthropic_content_text(fcontent, !reply_is_partial(resp.ended)); // final answer
                    break;
                }

                // More tools requested — record the assistant turn, execute each
                // tool_use block, and feed the results back for the next round.
                loop_msgs.append(QJsonObject{{"role", "assistant"}, {"content", fcontent}});
                // Collect the round, then dispatch it together — read-only calls
                // concurrently, writes as barriers (detail::execute_tool_calls).
                std::vector<detail::PendingToolCall> calls;
                for (const auto& block_val : fcontent) {
                    const QJsonObject block = block_val.toObject();
                    if (block["type"].toString() != "tool_use")
                        continue;
                    detail::PendingToolCall c;
                    c.call_id = block["id"].toString();
                    c.wire_name = block["name"].toString();
                    c.args = block["input"].toObject();
                    c.display = detail::tool_display_name(c.wire_name);
                    LOG_DEBUG(kLlmSvcTag, QString("Anthropic tool loop r%1: %2").arg(round).arg(c.wire_name));
                    detail::emit_tool_progress(c.display, c.args);
                    calls.push_back(std::move(c));
                }
                QElapsedTimer batch_timer;
                batch_timer.start();
                const auto results = detail::execute_tool_calls(calls, scope);
                {
                    const qint64 ms = batch_timer.elapsed();
                    for (std::size_t k = 0; k < calls.size(); ++k)
                        emit_tool_done(calls[k].display, calls[k].args, results[k], ms, calls.size() > 1);
                }
                QJsonArray more_results;
                for (std::size_t k = 0; k < calls.size(); ++k) {
                    // tool_result blocks are appended in the model's order: an
                    // Anthropic content array is positional, so completion order
                    // must not leak into the transcript.
                    more_results.append(
                        QJsonObject{{"type", "tool_result"},
                                    {"tool_use_id", calls[k].call_id},
                                    {"content", detail::encode_tool_result_for_llm(calls[k].display, results[k])}});
                }
                loop_msgs.append(QJsonObject{{"role", "user"}, {"content", more_results}});
            }
            if (resp.content.isEmpty() && resp.error.isEmpty() && resp.ended == ReplyEnd::ToolCalls) {
                // Name the budget that ran out. "exceeded maximum rounds" was
                // wrong the moment a second budget existed, and it told the user
                // nothing actionable either way.
                resp.error = "Anthropic tool loop ended without an answer — " + ant_budget.exhaustion_note();
            }
        } else {
            resp.content = extract_anthropic_content_text(content, !reply_is_partial(resp.ended));
        }

    } else if (provider_ == "gemini" || provider_ == "google") {
        QJsonArray cands = rj["candidates"].toArray();
        if (!cands.isEmpty()) {
            QJsonArray parts = cands[0].toObject()["content"].toObject()["parts"].toArray();

            bool has_function_calls = false;
            for (const auto& part_val : parts) {
                if (part_val.toObject().contains("functionCall")) {
                    has_function_calls = true;
                    break;
                }
            }

            if (has_function_calls) {
                LOG_DEBUG(kLlmSvcTag, "Gemini requested function call(s)");
                // ── Multi-round tool loop ──
                // Gemini's multi-turn contract: user → model(functionCall parts)
                // → user(functionResponse parts) → … Previously this ran a SINGLE
                // follow-up with NO tools attached, so the model could execute one
                // tool and never chain a second. We now loop, re-attaching the tool
                // set each round, until a text answer or the round cap.
                const int kMaxRounds = active_max_tool_rounds();
                detail::ToolLoopBudget gem_budget(kMaxRounds);

                // Constant conversation prefix: prior history + the user turn.
                QJsonArray fu_contents = req_body["contents"].toArray();

                // model_parts = the model turn whose functionCalls we execute this
                // round; seeded with the initial response's parts.
                QJsonArray model_parts = parts;
                QJsonArray last_response_parts;
                for (int round = 0; !gem_budget.exhausted(); ++round) {
                    if (detail::cancel_requested()) {
                        resp.cancelled = true;
                        resp.error = "Request cancelled";
                        return resp;
                    }
                    gem_budget.note_round();
                    fu_contents.append(QJsonObject{{"role", "model"}, {"parts", model_parts}});

                    std::vector<detail::PendingToolCall> calls;
                    for (const auto& part_val : model_parts) {
                        const QJsonObject part = part_val.toObject();
                        if (!part.contains("functionCall"))
                            continue;
                        const QJsonObject fc = part["functionCall"].toObject();
                        detail::PendingToolCall c;
                        c.wire_name = fc["name"].toString();
                        c.call_id = c.wire_name; // Gemini correlates by name, not by id
                        // Gemini's declaration of this tool is a lossy translation
                        // of its real schema: a free-form object parameter goes out
                        // as a JSON-carrying STRING because Gemini's Schema cannot
                        // express "object with arbitrary keys" (mcp/GeminiSchema.h).
                        // Reconcile against the original schema so the handler gets
                        // the object it declared, not a string it will read as {}.
                        c.args = mcp::restore_gemini_call_args(
                            mcp::McpService::instance().input_schema_for_function(c.wire_name),
                            fc["args"].toObject());
                        c.display = detail::tool_display_name(c.wire_name);
                        LOG_DEBUG(kLlmSvcTag, QString("Gemini tool loop r%1: %2").arg(round).arg(c.wire_name));
                        detail::emit_tool_progress(c.display, c.args);
                        calls.push_back(std::move(c));
                    }
                    QElapsedTimer batch_timer;
                    batch_timer.start();
                    const auto results = detail::execute_tool_calls(calls, scope);
                    {
                        const qint64 ms = batch_timer.elapsed();
                        for (std::size_t k = 0; k < calls.size(); ++k)
                            emit_tool_done(calls[k].display, calls[k].args, results[k], ms, calls.size() > 1);
                    }
                    QJsonArray fn_response_parts;
                    for (std::size_t k = 0; k < calls.size(); ++k) {
                        const auto& c = calls[k];
                        const auto& tr = results[k];
                        // Gemini requires response to be an object — wrap strings under "result".
                        QJsonObject response_obj;
                        if (!tr.data.isNull() && !tr.data.isUndefined() && tr.data.isObject())
                            response_obj = tr.data.toObject();
                        else if (!tr.message.isEmpty())
                            response_obj["result"] = tr.message;
                        else
                            response_obj = tr.to_json();
                        // Same transcript budget as the other providers — this
                        // path re-posts `fu_contents` wholesale every round too.
                        detail::fit_llm_payload(c.display, response_obj);
                        // Parts are positional and must mirror the model's
                        // functionCall order, not completion order.
                        fn_response_parts.append(QJsonObject{
                            {"functionResponse", QJsonObject{{"name", c.wire_name}, {"response", response_obj}}}});
                    }
                    fu_contents.append(QJsonObject{{"role", "user"}, {"parts", fn_response_parts}});
                    last_response_parts = fn_response_parts;

                    QJsonObject fu_body;
                    fu_body["contents"] = fu_contents;
                    apply_gemini_token_limit(fu_body);
                    apply_temperature(fu_body);
                    if (!system_prompt_.isEmpty())
                        fu_body["systemInstruction"] =
                            QJsonObject{{"parts", QJsonArray{QJsonObject{{"text", system_prompt_}}}}};
                    const QJsonArray gem_tools = build_gemini_tools();
                    if (!gem_tools.isEmpty())
                        fu_body["tools"] = gem_tools;

                    auto fu = blocking_post(url, fu_body, hdr);
                    if (!fu.success) {
                        resp.error = "Gemini tool follow-up failed: " + fu.error;
                        if (fu.given_up)
                            detail::note_given_up(resp);
                        return resp;
                    }
                    auto fu_doc = QJsonDocument::fromJson(fu.body);
                    if (fu_doc.isNull()) {
                        resp.error = "Gemini tool follow-up parse error";
                        return resp;
                    }
                    const QJsonObject fu_rj = fu_doc.object();
                    {
                        LlmResponse round_usage;
                        parse_usage(round_usage, fu_rj, provider_);
                        detail::add_usage(resp, round_usage);
                    }
                    detail::note_reply_end(resp, fu_rj, fu_body);
                    const QJsonArray fu_cands = fu_rj["candidates"].toArray();
                    const QJsonArray resp_parts = fu_cands.isEmpty()
                                                      ? QJsonArray{}
                                                      : fu_cands[0].toObject()["content"].toObject()["parts"].toArray();

                    bool more_calls = false;
                    for (const auto& pv : resp_parts) {
                        if (pv.toObject().contains("functionCall")) {
                            more_calls = true;
                            break;
                        }
                    }
                    if (!more_calls) {
                        resp.content =
                            extract_gemini_parts_text(resp_parts, !reply_is_partial(resp.ended)); // final answer
                        break;
                    }
                    model_parts = resp_parts; // next round executes these
                }

                if (resp.content.isEmpty()) {
                    // No text turn (budget spent, or an empty last reply) — render the last
                    // round's function responses as readable text so the chat isn't blank.
                    // This is raw tool output, NOT an answer: label it as such, say
                    // why the loop stopped, and mark any payload that gets clipped.
                    // A silently-truncated JSON blob presented as a reply is the
                    // worst of both — neither the user nor a model reading the
                    // transcript later can tell it is partial (§M4).
                    constexpr int kFallbackPayloadChars = 4000;
                    const QString why = gem_budget.exhausted()
                                            ? gem_budget.exhaustion_note() + QLatin1Char('.')
                                            : empty_reply_error(resp.ended, resp.stop_reason, resp.output_limit);
                    QString fallback = "*(the tool loop ended before the model produced an answer — " + why +
                                       " Raw output from the last round below.)*\n";
                    for (const auto& pv : last_response_parts) {
                        const QJsonObject fr = pv.toObject()["functionResponse"].toObject();
                        const QString fn_name = fr["name"].toString();
                        const int sep = fn_name.indexOf("__");
                        const QString short_name = (sep >= 0) ? fn_name.mid(sep + 2) : fn_name;
                        QString payload = QString::fromUtf8(
                            QJsonDocument(fr["response"].toObject()).toJson(QJsonDocument::Compact));
                        if (payload.size() > kFallbackPayloadChars) {
                            payload = payload.left(kFallbackPayloadChars) +
                                      QStringLiteral("\n[... truncated %1 of %2 characters ...]")
                                          .arg(payload.size() - kFallbackPayloadChars)
                                          .arg(payload.size());
                        }
                        fallback += "\n**Tool: " + short_name + "**\n" + payload + "\n";
                    }
                    resp.content = fallback;
                    written_by_model = false;
                    resp.ended = ReplyEnd::Unknown; // this text is not a cut-off reply; it says why itself
                }
            } else {
                resp.content = extract_gemini_parts_text(parts, !reply_is_partial(resp.ended));
            }
        }

    } else if (provider_ == "fincept") {
        // {"success":..., "data":{"choices":[{"message":{"content":...}}]}} or top-level shape.
        QJsonObject data = rj.contains("data") ? rj["data"].toObject() : rj;
        QJsonArray choices = data["choices"].toArray();
        if (!choices.isEmpty())
            resp.content = extract_openai_message_text(choices[0].toObject()["message"].toObject());
        // success=true with empty content is a soft error.
        if (resp.content.isEmpty()) {
            resp.error = "Fincept LLM returned an empty response. Please try again.";
            LOG_WARN(kLlmSvcTag, "Fincept /research/chat returned empty choices or content");
            return resp;
        }

    } else {
        // OpenAI-compatible.
        QJsonArray choices = rj["choices"].toArray();
        if (!choices.isEmpty()) {
            QJsonObject msg = choices[0].toObject()["message"].toObject();
            QJsonArray tcs = msg["tool_calls"].toArray();

            if (!tcs.isEmpty()) {
                LOG_DEBUG(kLlmSvcTag, QString("LLM requested %1 tool calls").arg(tcs.size()));

                QJsonArray loop_msgs = req_body["messages"].toArray();
                loop_msgs.append(repaired_tool_call_turn(msg)); // assistant turn with tool_calls

                for (const auto& tc_val : tcs) {
                    if (detail::cancel_requested()) {
                        resp.cancelled = true;
                        resp.error = "Request cancelled";
                        return resp;
                    }
                    QJsonObject tc = tc_val.toObject();
                    QString call_id = tc["id"].toString();
                    QString fn_name = tc["function"].toObject()["name"].toString();
                    QJsonObject fn_args;
                    const bool args_ok = parse_tool_arguments(tc["function"].toObject()["arguments"], fn_args);

                    LOG_DEBUG(kLlmSvcTag,
                              logf("LLM tool call started",
                                   {{"tool", fn_name},
                                    {"round", 0},
                                    {"args_bytes", QJsonDocument(fn_args).toJson(QJsonDocument::Compact).size()}}));
                    const QString bare = detail::tool_display_name(fn_name);
                    // The Anthropic and Gemini first rounds and every later OpenAI round announce
                    // their tool calls on the progress channel; this one did not, so the chat's
                    // Tools card only started at round 2 and the opening step was invisible.
                    detail::emit_tool_progress(bare, fn_args);
                    QElapsedTimer tool_timer;
                    tool_timer.start();
                    auto tr = args_ok ? detail::execute_tool_call(fn_name, fn_args, scope)
                                      : mcp::ToolResult::fail(broken_arguments_refusal(fn_name));
                    emit_tool_done(bare, fn_args, tr, tool_timer.elapsed()); // logs "LLM tool call finished"
                    loop_msgs.append(QJsonObject{{"role", "tool"},
                                                 {"tool_call_id", call_id},
                                                 {"content", detail::encode_tool_result_for_llm(bare, tr)}});
                }

                // do_tool_loop sums the follow-up rounds; add round 1 to them.
                LlmResponse looped = do_tool_loop(loop_msgs, url, hdr);
                detail::add_usage(looped, resp);
                return looped;

            } else {
                // Helper handles reasoning models, content-as-parts arrays, and refusal messages.
                resp.content = strip_think_blocks(extract_openai_message_text(msg, !reply_is_partial(resp.ended)));
            }
        }
    }

    // ── Detect text-based tool calls ────────────────────────────────────
    // Some models (e.g. minimax, certain OpenRouter models) don't use the
    // structured tool_calls field. Instead they emit tool invocations as
    // XML or custom markup in the text response. Detect these patterns and
    // execute the tools, then ask the LLM to summarize the results.
    if (written_by_model && !resp.content.isEmpty()) {
        LOG_DEBUG(kLlmSvcTag, logf("Checking response for text-based tool calls", {{"chars", resp.content.size()}}));
        auto text_tool_result = try_extract_and_execute_text_tool_calls(resp.content, user_message, url, hdr);
        if (text_tool_result.has_value()) {
            detail::add_usage(*text_tool_result, resp);
            return text_tool_result.value();
        }
    }

    detail::close_reply(resp);
    return resp;
}

LlmResponse LlmService::do_streaming_request(const QString& user_message,
                                             const std::vector<ConversationMessage>& history, StreamCallback on_chunk) {
    // An agent harness streams through its own process (text, thinking, tool cards).
    if (ProviderCatalog::is_harness(provider_)) {
        LlmResponse resp = do_harness_request(user_message, history, on_chunk);
        on_chunk("", true);
        return resp;
    }
    // Gemini uses :streamGenerateContent, Fincept uses async submit/poll — neither
    // fits this OpenAI-compat SSE path. Fall back to do_request and emit as one chunk.
    if (provider_ == "gemini" || provider_ == "google" || provider_ == "fincept") {
        detail::ProgressEmitterGuard pg([on_chunk](const QString& s) { on_chunk(s, false); });
        auto resp = do_request(user_message, history);
        if (resp.success && !resp.content.isEmpty())
            on_chunk(resp.content, false);
        on_chunk("", true);
        return resp;
    }

    LlmResponse resp;
    if (ProviderCatalog::is_blocked(provider_, base_url_)) {
        resp.error = "AtlasCloud has been banned by Fincept and cannot be used.";
        on_chunk("", true);
        return resp;
    }

    QString url = get_endpoint_url();
    if (url.isEmpty()) {
        resp.error = "No endpoint URL for provider: " + provider_;
        on_chunk("", true);
        return resp;
    }

    auto hdr = get_headers();
    if (provider_ == "anthropic")
        learn_output_cap();
    // Anthropic streaming handles tools out-of-band so it goes through a different request shape.
    QJsonObject req_body = (provider_ == "anthropic") ? build_anthropic_request(user_message, history, true)
                                                      : build_openai_request(user_message, history, true, true);
    // With tools off, tool markup in the answer is just text (quoted from an article, say).
    const bool tools_on = detail::effective_tools_enabled(tools_enabled_);

    // The thread's long-lived QNAM (keep-alive TLS reuse across turns and tool
    // rounds); the reply is deleteLater'd and DeferredDelete is drained before
    // this function returns — a stack QNAM here used to leak socket-notifier
    // teardown work onto the main runloop and crash hours later inside
    // qt_mac_socket_callback. See eventloop_request() / thread_nam().
    QNetworkAccessManager* nam = thread_nam();
    QNetworkRequest req{QUrl(url)};
    prepare_thread_nam_request(req);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "text/event-stream");
    req.setRawHeader("Cache-Control", "no-cache");
    // Per Qt 6 network docs: HTTP/2 is enabled by default and batches frames,
    // which causes SSE chunks to arrive in bursts instead of as the server
    // flushes them. Force HTTP/1.1 so readyRead fires per TCP packet.
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    for (auto it = hdr.constBegin(); it != hdr.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

    QByteArray json_data = QJsonDocument(req_body).toJson(QJsonDocument::Compact);
    QNetworkReply* reply = nam->post(req, json_data);

    QByteArray partial_line;
    QByteArray non_sse_body; // lines outside the SSE framing — the JSON error body on a non-2xx reply
    QString accumulated;
    QJsonObject final_usage_obj;
    bool done = false;
    bool tool_call_detected = false;
    bool saw_finish = false;      // the model reported a terminal finish_reason / message_stop
    bool timed_out = false;       // idle watchdog fired
    QString stream_error;         // {"error": …} event delivered inside a 200 stream
    QString stop_reason;          // why the provider ended the reply (closing event)
    // Anthropic tells what the prompt used in message_start, and not again in the closing event.
    QJsonObject anthropic_start_usage;
    // What a stream that is given up is known to have used.
    const auto used_so_far = [&anthropic_start_usage, this]() {
        return read_token_use(QJsonObject{{"usage", anthropic_start_usage}}, provider_);
    };

    // <think>…</think> reasoning filter. Reasoning models (MiniMax M2.7,
    // DeepSeek-R1 derivatives, …) stream their chain-of-thought inline in
    // `delta.content` wrapped in <think> tags. The user shouldn't see that —
    // only the answer. State persists across SSE chunks because tags can
    // straddle the chunk boundary ("<thi" + "nk>...").
    // Returns the visible (answer) text; any reasoning found inside <think>…</think>
    // is appended to *think_out so the caller can route it to the Thinking channel
    // rather than dropping it.
    bool in_think = false;
    QString think_pending;
    auto filter_think = [&](const QString& chunk, QString* think_out) -> QString {
        QString out;
        QString work = think_pending + chunk;
        think_pending.clear();
        qsizetype pos = 0;
        const qsizetype n = work.length();
        while (pos < n) {
            if (in_think) {
                qsizetype end = work.indexOf(QStringLiteral("</think>"), pos, Qt::CaseInsensitive);
                if (end < 0) {
                    // Hold last 8 chars in case </think> straddles.
                    qsizetype safe = std::max<qsizetype>(pos, n - 8);
                    if (think_out)
                        *think_out += work.mid(pos, safe - pos);
                    think_pending = work.mid(safe);
                    return out;
                }
                if (think_out)
                    *think_out += work.mid(pos, end - pos);
                in_think = false;
                pos = end + 8;
            } else {
                qsizetype start = work.indexOf(QStringLiteral("<think>"), pos, Qt::CaseInsensitive);
                if (start < 0) {
                    // Emit everything except the last 7 chars (length of "<think>")
                    // which might be a partial open tag.
                    qsizetype safe = std::max<qsizetype>(pos, n - 7);
                    out += work.mid(pos, safe - pos);
                    think_pending = work.mid(safe);
                    return out;
                }
                out += work.mid(pos, start - pos);
                in_think = true;
                pos = start + 7;
            }
        }
        return out;
    };

    // IDLE watchdog, not a wall-clock cap: it is re-armed on every byte received
    // (readyRead below). The old fixed 120 s from request start cut off any
    // reasoning model that legitimately streams for longer — and because the
    // reply was still healthy at that point, the truncated text was returned as a
    // *successful* answer.
    constexpr int kStreamIdleTimeoutMs = 120000;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.start(kStreamIdleTimeoutMs);
    // Polls the cancel flag (cancel_active_request) so Stop lands within ~100 ms.
    QTimer cancel_poll;
    cancel_poll.setInterval(100);

    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        timed_out = true;
        loop.quit();
    });
    QObject::connect(&cancel_poll, &QTimer::timeout, &loop, [&]() {
        if (detail::cancel_requested())
            loop.quit();
    });
    cancel_poll.start();
    QObject::connect(reply, &QNetworkReply::finished, &loop, [&]() {
        done = true;
        loop.quit();
    });
    // A PDF can take minutes to send over a slow line: the wait for the reply starts after that.
    QObject::connect(reply, &QNetworkReply::uploadProgress, &loop, [&timeout](qint64 sent, qint64) {
        if (sent > 0)
            timeout.start(kStreamIdleTimeoutMs);
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
        timeout.start(kStreamIdleTimeoutMs);
        partial_line += reply->readAll();
        while (true) {
            int nl = partial_line.indexOf('\n');
            if (nl < 0)
                break;
            QByteArray raw_line = partial_line.left(nl);
            partial_line.remove(0, nl + 1);

            if (!raw_line.isEmpty() && raw_line.back() == '\r')
                raw_line.chop(1);

            QString line = QString::fromUtf8(raw_line).trimmed();
            // "data:" with or without the optional space — both are valid SSE.
            if (line.isEmpty() || !line.startsWith(QLatin1String("data:"))) {
                // Keep anything that isn't SSE framing: on a 4xx/5xx the body is a plain
                // (often pretty-printed, multi-line) JSON document, and only its last line
                // used to survive for parse_server_error_message().
                if (!line.isEmpty() && !line.startsWith(QLatin1String("event:")) &&
                    !line.startsWith(QLatin1Char(':')) && !line.startsWith(QLatin1String("id:")) &&
                    !line.startsWith(QLatin1String("retry:")) && non_sse_body.size() < 16384) {
                    non_sse_body += raw_line;
                    non_sse_body += '\n';
                }
                continue;
            }

            QString data = line.mid(5).trimmed(); // strip "data:"
            if (data == "[DONE]") {
                if (!tool_call_detected)
                    on_chunk("", true);
                done = true;
                loop.quit();
                return;
            }

            // OpenAI sends a trailing usage chunk (empty choices[]) when stream_options.include_usage=true.
            {
                auto usage_doc = QJsonDocument::fromJson(data.toUtf8());
                if (!usage_doc.isNull() && usage_doc.isObject()) {
                    QJsonObject uobj = usage_doc.object();
                    if (uobj.contains("usage") && uobj["usage"].isObject())
                        final_usage_obj = uobj["usage"].toObject();
                    else if (uobj["x_groq"].toObject()["usage"].isObject()) // Groq's own place for it
                        final_usage_obj = uobj["x_groq"].toObject()["usage"].toObject();
                    if (const QString reason = reply_stop_reason(uobj); !reason.isEmpty())
                        stop_reason = reason;
                    // A provider can fail AFTER the 200 has gone out (OpenRouter and
                    // Anthropic both do: {"error":{...}} / {"type":"error",...} as a
                    // data event). Nothing read it, so the turn "succeeded" with
                    // whatever had streamed — usually an empty reply.
                    // (Non-null only: some gateways put "error": null on every normal chunk.)
                    const QJsonValue err_val = uobj.value(QLatin1String("error"));
                    if (stream_error.isEmpty() &&
                        (err_val.isObject() || (err_val.isString() && !err_val.toString().trimmed().isEmpty()))) {
                        stream_error = parse_server_error_message(data.toUtf8());
                        if (stream_error.isEmpty())
                            stream_error = QStringLiteral("The provider reported an error mid-stream");
                    }
                    // Terminal markers — lets an idle timeout after a complete answer
                    // still count as success (some gateways never close the socket).
                    if (uobj["type"].toString() == QLatin1String("message_stop"))
                        saw_finish = true;
                    if (uobj["type"].toString() == QLatin1String("message_start"))
                        anthropic_start_usage = uobj["message"].toObject()["usage"].toObject();
                    const QJsonArray fin_choices = uobj["choices"].toArray();
                    if (!fin_choices.isEmpty()) {
                        const QString fr = fin_choices[0].toObject()["finish_reason"].toString();
                        if (!fr.isEmpty() && fr != QLatin1String("tool_calls"))
                            saw_finish = true;
                    }
                }
            }

            if (!tool_call_detected) {
                auto doc = QJsonDocument::fromJson(data.toUtf8());
                if (!doc.isNull() && doc.isObject()) {
                    QJsonObject obj = doc.object();

                    if (provider_ == "anthropic") {
                        const QString type = obj["type"].toString();
                        if (type == "content_block_start" &&
                            obj["content_block"].toObject()["type"].toString() == "tool_use") {
                            LOG_DEBUG(kLlmSvcTag, "STREAM: Anthropic tool_use content_block_start detected");
                            tool_call_detected = true;
                            loop.quit();
                            return;
                        }
                        if (type == "message_delta" &&
                            obj["delta"].toObject()["stop_reason"].toString() == "tool_use") {
                            LOG_DEBUG(kLlmSvcTag, "STREAM: Anthropic stop_reason=tool_use detected");
                            tool_call_detected = true;
                            loop.quit();
                            return;
                        }
                    }

                    QJsonArray choices = obj["choices"].toArray();
                    if (!choices.isEmpty()) {
                        const QString finish = choices[0].toObject()["finish_reason"].toString();
                        if (finish == "tool_calls") {
                            LOG_DEBUG(
                                kLlmSvcTag,
                                QString("STREAM: OpenAI-compat finish_reason=tool_calls detected (%1)").arg(provider_));
                            tool_call_detected = true;
                            loop.quit();
                            return;
                        }
                        QJsonObject delta = choices[0].toObject()["delta"].toObject();
                        if (!delta["tool_calls"].isUndefined() && !delta["tool_calls"].isNull()) {
                            LOG_DEBUG(kLlmSvcTag,
                                      QString("STREAM: OpenAI-compat delta.tool_calls detected (%1)").arg(provider_));
                            tool_call_detected = true;
                            loop.quit();
                            return;
                        }
                    }

                    // Fincept can also surface tool_calls at top level.
                    if (!obj["tool_calls"].isUndefined() && !obj["tool_calls"].isNull() &&
                        obj["tool_calls"].toArray().size() > 0) {
                        LOG_DEBUG(kLlmSvcTag, "STREAM: top-level tool_calls detected (fincept)");
                        tool_call_detected = true;
                        loop.quit();
                        return;
                    }
                }
            }

            const SseDelta delta = parse_sse_chunk(data, provider_);
            if (delta.is_reasoning) {
                // Chain-of-thought (reasoning_content / Anthropic thinking_delta).
                // Route to the UI's separate Thinking channel via the sentinel
                // prefix; never accumulate it into the answer or stored content.
                if (!delta.text.isEmpty())
                    on_chunk(think_stream_prefix() + delta.text, false);
            } else if (!delta.text.isEmpty()) {
                accumulated += delta.text;

                // Some providers stream tool calls as XML/text markup — detect, suppress output, fall back to
                // do_request. Patterns covered: <tool_call>, </tool_call>, <minimax:tool_call>, <invoke name=,
                // ```tool_call code fences, and bare `minimax:tool_call ... /minimax:tool_call`.
                if (tools_on && !tool_call_detected) {
                    static const QRegularExpression rx_text_tool(
                        QStringLiteral("<\\s*/?\\s*(?:\\w+\\s*:\\s*)?tool_call\\b"
                                       "|<\\s*invoke\\s+name="
                                       "|```\\s*tool_call\\b"
                                       "|\\b\\w+\\s*:\\s*tool_call\\b"),
                        QRegularExpression::CaseInsensitiveOption);
                    if (rx_text_tool.match(accumulated).hasMatch()) {
                        tool_call_detected = true;
                        LOG_DEBUG(kLlmSvcTag,
                                  "Tool call markup detected in streamed text — falling back to non-streaming");
                        loop.quit();
                        return;
                    }
                }

                // Inline <think>…</think> reasoning (MiniMax M2.7, DeepSeek-R1
                // derivatives) gets split out here: think_seg → Thinking channel,
                // visible → answer bubble.
                QString think_seg;
                const QString visible = filter_think(delta.text, &think_seg);
                if (!think_seg.isEmpty())
                    on_chunk(think_stream_prefix() + think_seg, false);
                if (!visible.isEmpty())
                    on_chunk(visible, false);
            }
        }
    });

    loop.exec();
    timeout.stop();
    cancel_poll.stop();

    if (!in_think && !think_pending.isEmpty())
        on_chunk(think_pending, false);
    think_pending.clear();

    auto drain_nam = [&]() {
        reply->deleteLater();
        // Pump DeferredDelete on this thread so the reply's teardown completes
        // while a dispatcher still exists — prevents the qt_mac_socket_callback
        // use-after-free on the main thread later.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };

    // The user pressed Stop. Hand back what streamed so far (flagged cancelled)
    // rather than a success or a generic error, and skip the tool-loop fallback
    // below — a cancelled turn must not go on to execute tools.
    // (A Stop that lands just after the stream finished on its own — terminal marker
    // seen, socket closed — is not a cancellation: the answer is complete.)
    const bool stream_completed = done && saw_finish && !tool_call_detected;
    if (detail::cancel_requested() && !stream_completed) {
        // DEBUG: the request's outcome line (LLM request finished result=cancelled) follows.
        LOG_DEBUG(kLlmSvcTag, QString("Stream cancelled by user after %1 chars").arg(accumulated.size()));
        reply->abort();
        drain_nam();
        resp.content = strip_think_blocks(accumulated);
        detail::note_given_up(resp, used_so_far()); // billed although stopped
        resp.prompt_tokens = resp.total_tokens = int(resp.requests.last().prompt);
        resp.cancelled = true;
        resp.error = QStringLiteral("Request cancelled");
        on_chunk("", true);
        return resp;
    }

    if (tool_call_detected) {
        LOG_DEBUG(kLlmSvcTag, "Tool call detected in stream — falling back to tool loop");
        reply->abort();
        drain_nam();

        // Sentinel tells the chat screen to reset the bubble before the real reply arrives.
        on_chunk("\x01__TOOL_CALL_CLEAR__", false);

        // Wire per-tool progress into the chat bubble so the user sees something
        // during the multi-second tool execution phase instead of a blank wait.
        detail::ProgressEmitterGuard pg([on_chunk](const QString& s) { on_chunk(s, false); });
        auto tool_resp = do_request(user_message, history);
        // The stream given up above was billed too. Anthropic has told what its prompt used by
        // then; the other providers only report a stream's tokens at its end.
        detail::note_given_up(tool_resp, used_so_far());
        tool_resp.prompt_tokens += int(tool_resp.requests.last().prompt);
        tool_resp.total_tokens += int(tool_resp.requests.last().prompt);
        if (tool_resp.success && !tool_resp.content.isEmpty())
            on_chunk(QStringLiteral("\n") + tool_resp.content, false);
        on_chunk("", true);
        return tool_resp;
    }

    int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // Only "the provider did not run this" failures that produced no output are
    // safe for the caller to resubmit (chat_streaming does so once).
    auto transient_status = [](int s) { return s == 429 || s == 500 || s == 502 || s == 503 || s == 504 || s == 529; };
    if (timed_out && !done && status == 0) {
        // The watchdog fired before any response headers arrived (hung connect / TLS).
        resp.error = QStringLiteral("No response from the provider (timed out after %1 s)").arg(kStreamIdleTimeoutMs / 1000);
        resp.retryable = true;
        LOG_WARN(kLlmSvcTag, resp.error);
    } else if (reply->error() != QNetworkReply::NoError) {
        // A non-2xx (e.g. 400 from AIHubMix routing to a model that rejects a
        // param) carries a JSON error body that explains why. The SSE reader
        // never parses it because it isn't a "data:" line, so pull it from the
        // lines kept aside + the unconsumed buffer + any remainder and surface
        // the real reason instead of Qt's opaque "server replied: Bad Request".
        // (OpenAI pretty-prints its error JSON across many lines; only the last
        // one used to survive, so its message was never found.)
        const QByteArray err_body = non_sse_body + partial_line + reply->readAll();
        const QString server_msg = parse_server_error_message(err_body);
        if (!server_msg.isEmpty())
            resp.error = status > 0 ? QString("HTTP %1: %2").arg(status).arg(server_msg) : server_msg;
        else
            resp.error = reply->errorString();
        resp.content = strip_think_blocks(accumulated);
        resp.retryable = accumulated.isEmpty() &&
                         (transient_status(status) || reply->error() == QNetworkReply::RemoteHostClosedError);
        LOG_ERROR(kLlmSvcTag, "Stream request failed: " + resp.error);
    } else if (status >= 200 && status < 300) {
        if (!stream_error.isEmpty()) {
            // The 200 was followed by an error event: report it, keep any partial text.
            resp.error = stream_error;
            resp.content = strip_think_blocks(accumulated);
            resp.retryable = accumulated.isEmpty();
            LOG_ERROR(kLlmSvcTag, "Stream failed mid-flight: " + resp.error);
        } else if (timed_out && !done && !saw_finish) {
            // No bytes for the whole idle window and no terminal marker: the stream
            // died. Say so instead of presenting the partial text as a finished reply.
            resp.error = QStringLiteral("The response stalled — no data received for %1 s").arg(kStreamIdleTimeoutMs / 1000);
            resp.content = strip_think_blocks(accumulated);
            resp.retryable = accumulated.isEmpty();
            LOG_WARN(kLlmSvcTag, resp.error);
        } else {
            // `accumulated` holds only answer deltas (reasoning_content was routed to
            // the Thinking channel and never added here). Strip any inline <think>…
            // </think> blocks so the persisted/replayed content is the answer alone.
            resp.content = strip_think_blocks(accumulated);
            resp.stop_reason = stop_reason;
            resp.ended = classify_stop_reason(stop_reason);
            resp.output_limit = detail::sent_output_limit(req_body);
            detail::close_reply(resp);
            // The closing Anthropic usage event carries output_tokens only; the prompt side
            // arrived in message_start. Without it the token counter showed output alone.
            if (provider_ == "anthropic" && !final_usage_obj.contains("input_tokens"))
                for (const char* key : {"input_tokens", "cache_read_input_tokens", "cache_creation_input_tokens"})
                    final_usage_obj[QLatin1String(key)] = anthropic_start_usage[QLatin1String(key)];
            parse_usage(resp, QJsonObject{{"usage", final_usage_obj}}, provider_);
        }
    } else {
        const QString server_msg = parse_server_error_message(non_sse_body + partial_line + reply->readAll());
        resp.error = server_msg.isEmpty() ? QString("HTTP %1").arg(status) : QString("HTTP %1: %2").arg(status).arg(server_msg);
    }

    // A reply that broke off after it had begun was billed as far as it came.
    if (!resp.error.isEmpty() && resp.requests.isEmpty() &&
        (!accumulated.isEmpty() || !anthropic_start_usage.isEmpty()))
        detail::note_given_up(resp, used_so_far());

    // On the timeout path we fall straight out of `loop.exec()` with the reply
    // still streaming, and drain_nam() makes the delete synchronous — tearing
    // the reply down from under Qt's HTTP machinery. Abort first, as the
    // sibling helper does (LlmHttpHelpers.cpp:120). No-op when already finished.
    if (!reply->isFinished())
        reply->abort();
    drain_nam();

    if (!done)
        on_chunk("", true);

    return resp;
}
// ============================================================================
// Public API
// ============================================================================

LlmResponse LlmService::chat(const QString& user_message, const std::vector<ConversationMessage>& history,
                             bool use_tools, const ChatRoute& route) {
    return chat(user_message, history, use_tools ? ToolPolicy::All : ToolPolicy::None, route);
}

LlmResponse LlmService::chat(const QString& user_message, const std::vector<ConversationMessage>& history,
                             ToolPolicy policy, const ChatRoute& route) {
    // The feature's route (ModelRouter). Each attempt runs on a private
    // instance holding its own config snapshot (see "Request concurrency" in
    // the header), so it runs concurrently with every other request and a
    // reload_config() mid-request can't hand it another provider's key or URL.
    const QString feature = route.feature.isEmpty() ? QString::fromLatin1(kFeatureAiChat) : route.feature;
    const QVector<ModelChoice> chain = route_chain(route);
    QElapsedTimer request_clock;
    request_clock.start();

    // No session id → not cancellable via cancel_active_request(), so no
    // CancelScope is armed here (arming one would let an AI Chat Stop abort this
    // request too). A chat() nested inside an armed request on the same thread
    // still observes that request's cancellation.
    LlmSvcChatSlot slot;
    if (!slot.acquire())
        return LlmResponse{.content = {}, .error = QStringLiteral("Request cancelled"), .cancelled = true};

    // thread_local guard avoids racing with concurrent chat_streaming calls from the floating bubble.
    detail::ToolPolicyGuard guard(policy);
    QString notice;
    int idx = 0;
    LlmResponse resp;
    ConfigSnapshot cfg;
    detail::ReasoningEffortGuard effort_guard(route.effort);
    for (;;) {
        cfg = snapshot_for(chain[idx], feature);
        LlmService request;
        request.adopt_config_snapshot(cfg);
        const PreparedChat chat = request.prepare_media(user_message, history, chain[idx].label);
        const detail::GivenMarkupGuard given(chat.user_message, chat.history);
        const HistoryToSend sent = request.history_to_send(chat.user_message, chat.history);
        resp = request.answer(chat.user_message, sent.turns, {});
        note_history(resp, sent, chat.notice);
        if (!resp.success && chain[idx].is_harness() && notice.isEmpty() && !detail::cancel_requested()) {
            const FallbackDecision d = ModelRouter::decide_fallback(
                chain, idx, resp.harness_failure, resp.harness_output_started, resp.cancelled,
                resp.harness_subscription, ModelRouter::instance().unavailable_behaviour());
            if (d.fall_back) {
                LOG_WARN(kLlmSvcTag, QStringLiteral("%1 unavailable for %2 — next model of the route answers")
                                         .arg(chain[idx].harness_id, feature));
                notice = d.notice;
                idx = d.next_index;
                continue; // once: `notice` is set now
            }
            resp.unavailable_notice = d.notice;
            if (d.ask && d.next_index >= 0) {
                resp.fallback_offer = chain[d.next_index].label;
                resp.unavailable_harness = chain[idx].harness_id;
            }
        }
        break;
    }
    if (!resp.success && detail::cancel_requested()) {
        resp.cancelled = true;
        resp.error = QStringLiteral("Request cancelled");
    }
    stamp_route(resp, chain[idx], cfg, notice);
    enter_cost(resp, chain[idx], cfg);
    llm_svc_log_request_finished(resp, feature, false, request_clock.elapsed());
    return resp;
}

LlmResponse LlmService::answer(const QString& user_message, const std::vector<ConversationMessage>& history,
                               const StreamCallback& on_chunk) {
    const auto ask = [&]() {
        return on_chunk ? do_streaming_request(user_message, history, on_chunk) : do_request(user_message, history);
    };
    // Claude, Gemini and Fincept models all take tools; a harness brings its own.
    if (!detail::effective_tools_enabled(tools_enabled_) || !ProviderCatalog::is_openai_compatible(provider_))
        return ask();

    // Models that refused, until the terminal is closed: they are not asked with tools every time.
    static QMutex refused_mutex;
    static QSet<QString> refused;
    const QString model_here = QStringList{provider_, base_url_, model_}.join(QLatin1Char('\n'));
    const auto is_known = [&]() {
        QMutexLocker lock(&refused_mutex);
        return refused.contains(model_here);
    };
    if (!is_known()) {
        LlmResponse resp = ask();
        if (resp.success || resp.cancelled || !says_no_tools(resp.error))
            return resp;
        LOG_WARN(kLlmSvcTag, logf("The model takes no tools, asking again without them",
                                  {{"provider", provider_}, {"model", model_}, {"error", resp.error}}));
        QMutexLocker lock(&refused_mutex);
        refused.insert(model_here);
    }
    const QString note =
        QStringLiteral("\n\nIn this conversation you have no tools. Answer from what you know and from "
                       "what the user gives you, and say so when a question needs live data.");
    if (!system_prompt_.endsWith(note))
        system_prompt_ += note;
    const detail::ToolPolicyGuard no_tools(ToolPolicy::None);
    LlmResponse resp = ask();
    resp.without_tools = true;
    return resp;
}

void LlmService::test_connection(const QString& provider, const QString& api_key, const QString& base_url,
                                 const QString& model) {
    ConfigSnapshot cfg;
    cfg.provider = provider.toLower();
    cfg.api_key = api_key;
    cfg.base_url = base_url;
    cfg.model = model;
    cfg.max_tokens = 2000; // room for a model that thinks first; it also ends the wait after two minutes
    cfg.tools_enabled = false;
    QPointer<LlmService> self = this;
    (void)QtConcurrent::run(&llm_svc_request_pool(), [self, cfg]() {
        LlmService request;
        request.adopt_config_snapshot(cfg);
        const LlmResponse r = request.do_request(QStringLiteral("Reply with the word OK."), {});
        // A reply that was cut off proves as much as a whole one.
        const QString error = r.success || !r.stop_reason.isEmpty() ? QString() : r.error;
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, cfg, error]() {
                if (self)
                    emit self->connection_tested(cfg.provider, cfg.model, error);
            },
            Qt::QueuedConnection);
    });
}

void detail::notify_ui_operating() {
    const QString session = t_chat_session_id;
    if (session.isEmpty())
        return;
    LlmService* svc = &LlmService::instance();
    QMetaObject::invokeMethod(svc, [svc, session]() { emit svc->ui_operating(session); }, Qt::QueuedConnection);
}

void LlmService::note_activity(int delta, const QString& what) {
    QPointer<LlmService> self = this;
    QMetaObject::invokeMethod(
        this,
        [self, delta, what]() {
            if (!self)
                return;
            self->activity_running_ = std::max(0, self->activity_running_ + delta);
            self->activity_text_ = self->activity_running_ > 0 ? what : QString();
            emit self->activity_changed(self->activity_running_, self->activity_text_);
        },
        Qt::QueuedConnection);
}

void LlmService::cancel_active_request(const QString& chat_session_id) {
    QMutexLocker lock(&mutex_);
    if (session_lane_busy_ && (chat_session_id.isEmpty() || chat_session_id == active_chat_session_)) {
        LOG_INFO(kLlmSvcTag, "Cancelling the active LLM request");
        // Bumped with mutex_ held: the lane cannot change hands in between, so
        // the bump reaches the request that holds it and no later one (a new
        // holder captures its CancelScope baseline under mutex_, after this).
        detail::g_llm_cancel_generation.fetch_add(1, std::memory_order_acq_rel);
        return;
    }
    // Still queued behind another session's request: it finishes cancelled
    // without being sent once it is woken.
    if (!chat_session_id.isEmpty() && session_lane_waiters_.value(chat_session_id) > 0) {
        LOG_INFO(kLlmSvcTag, "Cancelling a queued LLM request before it is sent");
        session_lane_cancelled_.insert(chat_session_id);
        session_lane_cv_.wakeAll();
    }
}

void LlmService::chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                                StreamCallback on_chunk, bool use_tools) {
    chat_streaming(user_message, history, std::move(on_chunk), use_tools ? ToolPolicy::All : ToolPolicy::None);
}

void LlmService::chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                                StreamCallback on_chunk, ToolPolicy policy, const QString& chat_session_id) {
    chat_streaming(user_message, history, std::move(on_chunk), policy, chat_session_id, ChatRoute{});
}

void LlmService::chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                                StreamCallback on_chunk, ToolPolicy policy, const QString& chat_session_id,
                                const ChatRoute& route) {
    // The feature's route as of this call (ModelRouter: explicit choice →
    // connected harness → API provider → Fincept LLM). Each attempt runs on a
    // private instance with its own config snapshot (see "Request concurrency").
    const QString feature = route.feature.isEmpty() ? QString::fromLatin1(kFeatureAiChat) : route.feature;
    const QVector<ModelChoice> chain = route_chain(route);
    const UnavailableBehaviour behaviour = ModelRouter::instance().unavailable_behaviour();

    std::vector<ConversationMessage> history_copy = history;

    QPointer<LlmService> self = this;
    // Shadow-publish every chunk to DataHub under a per-stream session id so observer panels
    // can tail `llm:session:*:stream` without being wired in. Push-only, coalesced.
    const QString stream_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString stream_topic = QStringLiteral("llm:session:") + stream_id + QStringLiteral(":stream");
    [[maybe_unused]] static bool policy_once = []() {
        auto& hub = fincept::datahub::DataHub::instance();
        fincept::datahub::TopicPolicy policy;
        policy.push_only = true;
        policy.coalesce_within_ms = 50;
        policy.ttl_ms = 5 * 60 * 1000;
        hub.set_policy_pattern(QStringLiteral("llm:session:*"), policy);
        LOG_DEBUG("LlmService", "Registered DataHub policy for llm:session:*");
        return true;
    }();
    // Skip on_chunk if LlmService dies before the chunk arrives.
    if (!chat_session_id.isEmpty())
        emit request_started(chat_session_id, user_message);
    StreamCallback guarded_chunk = [self, on_chunk, stream_id, stream_topic, chat_session_id](const QString& chunk,
                                                                                               bool done) {
        if (!self)
            return;
        if (!chat_session_id.isEmpty() && !chunk.isEmpty())
            emit self->request_chunk(chat_session_id, chunk);
        // A tool call starting ("Opening equity_research AAPL"): the header names the step.
        // Completion records on the same channel carry a 0x1F field separator and are skipped.
        if (chunk.startsWith(tool_stream_prefix()) && !chunk.contains(QChar(0x1F))) {
            const QString step = chunk.mid(tool_stream_prefix().size()).trimmed();
            if (!step.isEmpty())
                self->note_activity(0, step);
        }
        on_chunk(chunk, done);
        QJsonObject payload{
            {"session_id", stream_id},
            {"chunk", chunk},
            {"done", done},
        };
        auto& hub = fincept::datahub::DataHub::instance();
        hub.publish(stream_topic, QVariant(payload));
        if (done) {
            // Subscribers stay attached but cached state is discarded.
            hub.retire_topic(stream_topic);
        }
    };
    (void)QtConcurrent::run(
        &llm_svc_request_pool(), [self, chain, feature, behaviour, user_message, history_copy, guarded_chunk, policy,
                                  chat_session_id, effort = route.effort]() {
            if (!self)
                return;
            detail::ReasoningEffortGuard effort_guard(effort);
            // In flight from here until this worker returns, whichever way it leaves.
            struct ActivityMark {
                QPointer<LlmService> svc;
                ~ActivityMark() {
                    if (svc)
                        svc->note_activity(-1, {});
                }
            } activity_mark{self};
            self->note_activity(+1, {});
            QElapsedTimer request_clock;
            request_clock.start();
            const auto finish = [self, &chat_session_id](LlmResponse resp) {
                resp.origin_session_id = chat_session_id;
                if (!self)
                    return;
                QMetaObject::invokeMethod(
                    self,
                    [self, resp]() {
                        if (self)
                            emit self->finished_streaming(resp);
                    },
                    Qt::QueuedConnection);
            };

            // Session lane — only requests carrying a chat_session_id (the AI Chat
            // tab) are cancellable, and they run one at a time so the process-wide
            // cancel generation can only ever reach the caller's own request. The
            // CancelScope baseline is captured under mutex_, in the same critical
            // section that hands over the lane, so a Stop aimed at the previous
            // holder can never leak into this request.
            const bool session_lane = !chat_session_id.isEmpty();
            std::optional<detail::CancelScope> cancel_scope;
            if (session_lane) {
                QMutexLocker lock(&self->mutex_);
                ++self->session_lane_waiters_[chat_session_id];
                while (self->session_lane_busy_ && !self->session_lane_cancelled_.contains(chat_session_id))
                    self->session_lane_cv_.wait(&self->mutex_);
                if (--self->session_lane_waiters_[chat_session_id] <= 0)
                    self->session_lane_waiters_.remove(chat_session_id);
                if (self->session_lane_cancelled_.remove(chat_session_id)) {
                    lock.unlock();
                    LOG_INFO(kLlmSvcTag, "Queued LLM request cancelled before it was sent");
                    guarded_chunk("", true);
                    LlmResponse cancelled;
                    cancelled.cancelled = true;
                    cancelled.error = QStringLiteral("Request cancelled");
                    finish(cancelled);
                    return;
                }
                self->session_lane_busy_ = true;
                self->active_chat_session_ = chat_session_id;
                cancel_scope.emplace();
            }
            [[maybe_unused]] const auto lane_done = qScopeGuard([self, session_lane]() {
                if (!session_lane || !self)
                    return;
                QMutexLocker lock(&self->mutex_);
                self->session_lane_busy_ = false;
                self->active_chat_session_.clear();
                self->session_lane_cv_.wakeAll();
            });

            detail::ToolPolicyGuard guard(policy);
            detail::ChatSessionGuard session_guard(chat_session_id);

            // Retry ONCE when the provider rejected the request as transient (429 / 5xx /
            // connection dropped) before a single chunk reached the UI. Anything that
            // already produced output — including tool-progress chunks — is never
            // replayed: a retry there would show duplicate text or, worse, re-run tools.
            // The same rule decides a harness fallback (ModelRouter::decide_fallback).
            // An attempt's own "done" is held back: a fallback attempt may follow, and
            // the consumer gets exactly one at the end.
            auto emitted_output = std::make_shared<bool>(false);
            const StreamCallback tracked_chunk = [guarded_chunk, emitted_output](const QString& chunk, bool done) {
                if (done)
                    return;
                if (!chunk.isEmpty())
                    *emitted_output = true;
                guarded_chunk(chunk, false);
            };
            QString notice;
            int idx = 0;
            LlmResponse resp;
            ConfigSnapshot cfg;
            for (;;) {
                cfg = self->snapshot_for(chain[idx], feature);
                LlmService request;
                request.adopt_config_snapshot(cfg);
                const PreparedChat chat = request.prepare_media(user_message, history_copy, chain[idx].label);
                const detail::GivenMarkupGuard given(chat.user_message, chat.history);
                const HistoryToSend sent = request.history_to_send(chat.user_message, chat.history);
                resp = request.answer(chat.user_message, sent.turns, tracked_chunk);
                // (Fincept already resubmits once inside fincept_async_request; a harness falls back instead.)
                if (!resp.success && resp.retryable && !*emitted_output && cfg.provider != QLatin1String("fincept") &&
                    !chain[idx].is_harness() && !detail::cancel_requested()) {
                    LOG_WARN(kLlmSvcTag, logf("LLM stream failed before any output, retrying once",
                                              {{"provider", cfg.provider}, {"model", cfg.model}, {"error", resp.error}}));
                    if (detail::cancellable_sleep(2000)) {
                        const QList<TokenUse> first = resp.requests;
                        resp = request.answer(chat.user_message, sent.turns, tracked_chunk);
                        resp.requests = first + resp.requests;
                    }
                }
                note_history(resp, sent, chat.notice);
                if (!resp.success && chain[idx].is_harness() && notice.isEmpty() && !detail::cancel_requested()) {
                    const FallbackDecision d = ModelRouter::decide_fallback(
                        chain, idx, resp.harness_failure, resp.harness_output_started || *emitted_output,
                        resp.cancelled, resp.harness_subscription, behaviour);
                    if (d.fall_back) {
                        LOG_WARN(kLlmSvcTag, QStringLiteral("%1 unavailable for %2 before any output — the next model "
                                                            "of the route answers")
                                                 .arg(chain[idx].harness_id, feature));
                        notice = d.notice;
                        QMetaObject::invokeMethod(
                            self,
                            [self, chat_session_id, feature, notice]() {
                                if (self)
                                    emit self->route_notice(chat_session_id, feature, notice);
                            },
                            Qt::QueuedConnection);
                        idx = d.next_index;
                        continue; // once: `notice` is set now
                    }
                    resp.unavailable_notice = d.notice;
                    if (d.ask && d.next_index >= 0) {
                        resp.fallback_offer = chain[d.next_index].label;
                        resp.unavailable_harness = chain[idx].harness_id;
                    }
                }
                break;
            }
            guarded_chunk(QString(), true);
            if (!resp.success && detail::cancel_requested()) {
                resp.cancelled = true;
                resp.error = QStringLiteral("Request cancelled");
            }
            stamp_route(resp, chain[idx], cfg, notice);
            enter_cost(resp, chain[idx], cfg);
            llm_svc_log_request_finished(resp, feature, true, request_clock.elapsed());
            finish(resp);
        });
}

} // namespace fincept::ai_chat
