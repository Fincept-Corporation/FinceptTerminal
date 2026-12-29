#include "services/options/OptionChainService.h"

#include "core/logging/Logger.h"
#include "core/market/MarketHours.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "datahub/TopicPolicy.h"
#include "python/PythonRunner.h"
#include "services/databento/DatabentoService.h"
#include "services/options/ChainMath.h"
#include "storage/repositories/IvHistoryRepository.h"
#include "storage/repositories/OISnapshotsRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "trading/AccountDataStream.h"
#include "trading/AccountManager.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"
#include "trading/DataStreamManager.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/fyers/FyersBroker.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/formatting/DateFormat.h"

#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace fincept::services::options {

using fincept::trading::BrokerCredentials;
using fincept::trading::BrokerQuote;
using fincept::trading::BrokerRegistry;
using fincept::trading::IBroker;
using fincept::trading::Instrument;
using fincept::trading::InstrumentService;
using fincept::trading::InstrumentType;

namespace {

constexpr int kMaxRequestsPerSec = 5;        // chain refresh cap (REST batch heavy)
constexpr int kOcsPollMs = 10'000;           // a chain on screen in trading hours is fetched this often
constexpr int kOcsMinIntervalMs = 5'000;     // floor between two fetches of one chain
constexpr int kOcsTimeoutMs = 90'000;        // a broker asked contract by contract honestly needs this long
constexpr int kOcsClosedPollMs = 1'800'000;  // at most, while the market is closed
constexpr int kOcsDatabentoPollMs = 300'000; // daily closes, billed per request
constexpr int kChainCoalesceMs = 250;        // collapse rapid republishes

constexpr int kOcsTermPollMs = 60'000; // volatility by expiry
constexpr int kOcsTermExpiries = 10;

constexpr int kAtmIvTtlMs = 5'000;
constexpr int kAtmIvMinIntervalMs = 3'000;

// Live feed: ATM ± kOcsLiveStrikes strikes per side (≈31 strikes ≈ 62 option legs).
constexpr int kOcsLiveStrikes = 15;
constexpr int kOcsLivePublishMs = 2'000; // the chain is recomputed from its ticks this often
constexpr int kOcsLiveGapMs = 12'000;    // no tick for this long: fetch again
constexpr int kOcsLiveResyncMs = 60'000; // the strikes that are not streamed

const QString kChainPrefix = QStringLiteral("option:chain:");
const QString kTickPrefix = QStringLiteral("option:tick:");
const QString kAtmIvPrefix = QStringLiteral("option:atm_iv:");
const QString kOcsTermPrefix = QStringLiteral("option:term:");
const QString kPcrPrefix = QStringLiteral("fno:pcr:");
const QString kMaxPainPrefix = QStringLiteral("fno:max_pain:");

constexpr int kIvPersistMinGapMs = 60'000;     // IV history upsert floor, per chain
constexpr int kPerLegTickCoalesceMs = 100;     // option:tick coalesce window
constexpr double kDefaultRiskFreeRate = 0.067; // RBI 91-day T-bill ballpark
constexpr double kUSRiskFreeRate = 0.043;      // US 3-month T-bill ballpark

const QString kDatabentoBrokerId = QStringLiteral("databento");
const QString kDatabentoScript = QStringLiteral("databento_fno_chain.py");

/// The broker account whose keys fetch the chain: the active one, else the first.
/// Via AccountManager (keys are account.{uuid}.*), not IBroker::load_credentials
/// (which looks for broker.{id}.*).
BrokerCredentials ocs_credentials(const QString& broker_id) {
    auto& manager = fincept::trading::AccountManager::instance();
    const auto accounts = manager.list_accounts(broker_id);
    BrokerCredentials creds;
    for (const auto& acct : accounts) {
        if (acct.is_active) {
            creds = manager.load_credentials(acct.account_id);
            break;
        }
    }
    if (creds.access_token.isEmpty() && !accounts.isEmpty())
        creds = manager.load_credentials(accounts.first().account_id);
    return creds;
}

UnderlyingKind ocs_underlying_kind(const QString& broker_id, const QString& underlying) {
    return OptionChainService::underlying_symbol(broker_id, underlying).contains(QLatin1String("_INDEX:"))
               ? UnderlyingKind::Index
               : UnderlyingKind::Stock;
}

/// The segment whose `underlying` options are shown: NSE's, or BSE's for what only BSE lists.
QString ocs_exchange(const QString& broker_id, const QString& underlying) {
    const QString nse = QStringLiteral("NFO"), bse = QStringLiteral("BFO");
    const auto& lists = InstrumentService::instance();
    return lists.list_expiries(broker_id, underlying, nse).isEmpty() &&
                   !lists.list_expiries(broker_id, underlying, bse).isEmpty()
               ? bse
               : nse;
}

const core::market::Venue* ocs_nse() {
    return core::market::venue_by_code(QStringLiteral("NSE"));
}

/// The time quotes an Indian broker sent at `now_ms` are from: that moment while NSE
/// trades, else the end of its last session.
qint64 ocs_india_quote_time(qint64 now_ms) {
    const auto* nse = ocs_nse();
    if (!nse || core::market::nse_fo_market_open())
        return now_ms;
    const QDateTime now = QDateTime::fromMSecsSinceEpoch(now_ms, QTimeZone::UTC);
    QDate day = now.toTimeZone(india_time_zone()).date();
    for (int i = 0; i < 21; ++i, day = day.addDays(-1)) {
        const QDateTime close = core::market::session_close_utc(*nse, day);
        if (close.isValid() && close <= now)
            return close.toMSecsSinceEpoch();
    }
    return now_ms;
}

/// Milliseconds until NSE opens; 0 when the calendar does not say.
qint64 ocs_ms_to_open() {
    const auto* nse = ocs_nse();
    if (!nse)
        return 0;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QDateTime at = now;
    for (int i = 0; i < 8; ++i) { // closed -> pre-open -> open, over a weekend
        const auto st = core::market::session_status(*nse, at);
        if (!st.next_change_utc.isValid() || st.next_change_utc <= at)
            return 0;
        if (st.next_state == core::market::SessionState::Open)
            return std::max<qint64>(0, now.msecsTo(st.next_change_utc));
        at = st.next_change_utc;
    }
    return 0;
}

// A script payload reports failure with `error: true` or a non-empty `error` string
// (databento_fno_chain.py emits the message string; older builds emitted `true` plus
// `message`). `msg` receives the best human-readable text. A missing / false / empty
// `error` is success.
bool opt_chain_json_error(const QJsonObject& j, QString& msg) {
    const QJsonValue e = j.value(QStringLiteral("error"));
    bool failed = false;
    if (e.isBool())
        failed = e.toBool();
    else if (e.isString())
        failed = !e.toString().trimmed().isEmpty();
    if (!failed)
        return false;
    msg = j.value(QStringLiteral("message")).toString();
    if (msg.isEmpty() && e.isString())
        msg = e.toString();
    if (msg.isEmpty())
        msg = QStringLiteral("Unknown error");
    return true;
}

} // namespace

OptionChainService& OptionChainService::instance() {
    static OptionChainService s;
    return s;
}

OptionChainService::OptionChainService() {
    live_timer_.setInterval(kOcsLivePublishMs);
    connect(&live_timer_, &QTimer::timeout, this, &OptionChainService::publish_live_feeds);
}

ExpiryVenue OptionChainService::expiry_venue(const QString& broker_id) {
    return broker_id == kDatabentoBrokerId ? ExpiryVenue::US : ExpiryVenue::India;
}

void OptionChainService::ensure_registered_with_hub() {
    if (hub_registered_)
        return;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);

    fincept::datahub::TopicPolicy chain_pol;
    chain_pol.ttl_ms = kOcsPollMs; // each publish says how long it really stays good
    chain_pol.min_interval_ms = kOcsMinIntervalMs;
    chain_pol.coalesce_within_ms = kChainCoalesceMs;
    chain_pol.refresh_timeout_ms = kOcsTimeoutMs;
    chain_pol.pause_when_inactive = true; // chain ticks are heavy; pause when window inactive
    hub.set_policy_pattern(QStringLiteral("option:chain:*"), chain_pol);

    fincept::datahub::TopicPolicy term_pol;
    term_pol.ttl_ms = kOcsTermPollMs;
    term_pol.min_interval_ms = kOcsTermPollMs / 2;
    term_pol.refresh_timeout_ms = kOcsTimeoutMs;
    term_pol.pause_when_inactive = true;
    hub.set_policy_pattern(kOcsTermPrefix + QLatin1Char('*'), term_pol);

    // ATM IV is push-only — it's republished as a side effect of every chain
    // Greeks enrichment. The TTL/min_interval are advisory for stale-warn UI.
    fincept::datahub::TopicPolicy iv_pol;
    iv_pol.ttl_ms = kAtmIvTtlMs;
    iv_pol.min_interval_ms = kAtmIvMinIntervalMs;
    iv_pol.push_only = true;
    hub.set_policy_pattern(QStringLiteral("option:atm_iv:*"), iv_pol);

    // PCR + max_pain are derived from chain — push-only republishes during chain refresh
    fincept::datahub::TopicPolicy derived_pol;
    derived_pol.push_only = true;
    derived_pol.coalesce_within_ms = kChainCoalesceMs;
    hub.set_policy_pattern(QStringLiteral("fno:pcr:*"), derived_pol);
    hub.set_policy_pattern(QStringLiteral("fno:max_pain:*"), derived_pol);

    // Per-leg ticks — push-only: with every snapshot, and with every live tick.
    fincept::datahub::TopicPolicy tick_pol;
    tick_pol.push_only = true;
    tick_pol.coalesce_within_ms = kPerLegTickCoalesceMs;
    hub.set_policy_pattern(QStringLiteral("option:tick:*"), tick_pol);

    // The last panel showing a chain went away: stop streaming it.
    connect(&hub, &fincept::datahub::DataHub::topic_idle, this, &OptionChainService::stop_live_feed);

    hub_registered_ = true;
    LOG_DEBUG("OptionChain",
              "Registered with DataHub (option:chain:*, option:term:*, option:tick:*, option:atm_iv:*, fno:pcr:*, "
              "fno:max_pain:*)");
}

QStringList OptionChainService::topic_patterns() const {
    return {
        QStringLiteral("option:chain:*"),
        QStringLiteral("option:term:*"),
        QStringLiteral("option:atm_iv:*"),
    };
}

int OptionChainService::max_requests_per_sec() const {
    return kMaxRequestsPerSec;
}

void OptionChainService::refresh(const QStringList& topics) {
    for (const auto& topic : topics) {
        if (in_flight_.value(topic, false))
            continue;
        QString broker, underlying, expiry;
        if (topic.startsWith(kChainPrefix)) {
            if (!parse_chain_topic(topic, broker, underlying, expiry)) {
                LOG_WARN("OptionChain", QString("malformed chain topic: %1").arg(topic));
                fincept::datahub::DataHub::instance().publish_error(topic, "malformed topic");
                continue;
            }
            in_flight_[topic] = true;
            refresh_chain(broker, underlying, expiry);
        } else if (topic.startsWith(kOcsTermPrefix)) {
            in_flight_[topic] = true;
            const QString series = topic.mid(kOcsTermPrefix.size());
            refresh_term(topic, series.section(QLatin1Char(':'), 0, 0), series.section(QLatin1Char(':'), 1));
        } else if (topic.startsWith(kAtmIvPrefix)) {
            // ATM IV is push-only — derived from the chain's ATM CE/PE IV when
            // Greeks enrichment runs on a refresh. The hub policy marks it
            // push_only so refresh() shouldn't normally be called for it; this
            // branch exists only to log if a consumer requests force=true.
            LOG_DEBUG("OptionChain", QString("ATM IV refresh requested (push-only — drive via chain): %1").arg(topic));
        }
    }
}

QString OptionChainService::chain_topic(const QString& broker_id, const QString& underlying,
                                        const QString& expiry) const {
    return kChainPrefix + broker_id + ":" + underlying + ":" + expiry;
}

QString OptionChainService::term_topic(const QString& broker_id, const QString& underlying) {
    return kOcsTermPrefix + broker_id + QLatin1Char(':') + underlying;
}

QStringList OptionChainService::list_underlyings(const QString& broker_id, bool with_bse) const {
    if (broker_id == kDatabentoBrokerId)
        return databento_underlyings();
    QStringList names = InstrumentService::instance().list_underlyings(broker_id, QStringLiteral("NFO"));
    if (with_bse) {
        names += InstrumentService::instance().list_underlyings(broker_id, QStringLiteral("BFO"));
        names.removeDuplicates();
        names.sort();
    }
    return names;
}

QString OptionChainService::underlying_symbol(const QString& broker_id, const QString& underlying) {
    static const QSet<QString> kNseIndices = {"NIFTY", "BANKNIFTY", "FINNIFTY", "MIDCPNIFTY", "NIFTYNXT50"};
    static const QSet<QString> kBseIndices = {"SENSEX", "BANKEX", "SENSEX50"};
    if (kBseIndices.contains(underlying))
        return QStringLiteral("BSE_INDEX:") + underlying;
    const bool is_index = kNseIndices.contains(underlying) ||
                          InstrumentService::instance().find(underlying, QStringLiteral("NSE_INDEX"), broker_id);
    return (is_index ? QStringLiteral("NSE_INDEX:") : QStringLiteral("NSE:")) + underlying;
}

QStringList OptionChainService::list_expiries(const QString& broker_id, const QString& underlying) const {
    if (broker_id == kDatabentoBrokerId)
        return databento_expiry_day_ == QDate::currentDate() ? databento_expiry_cache_.value(underlying)
                                                             : QStringList{};
    return InstrumentService::instance().list_expiries(broker_id, underlying, ocs_exchange(broker_id, underlying));
}

QStringList OptionChainService::databento_underlyings() {
    return {
        QStringLiteral("SPY"),  QStringLiteral("QQQ"),  QStringLiteral("IWM"),  QStringLiteral("DIA"),
        QStringLiteral("AAPL"), QStringLiteral("MSFT"), QStringLiteral("AMZN"), QStringLiteral("GOOGL"),
        QStringLiteral("TSLA"), QStringLiteral("NVDA"), QStringLiteral("META"), QStringLiteral("AMD"),
        QStringLiteral("JPM"),  QStringLiteral("BAC"),  QStringLiteral("GS"),   QStringLiteral("XLF"),
        QStringLiteral("XLE"),  QStringLiteral("XLK"),  QStringLiteral("GLD"),  QStringLiteral("SLV"),
    };
}

void OptionChainService::list_databento_expiries(const QString& underlying, std::function<void(QStringList)> callback) {
    if (databento_expiry_day_ != QDate::currentDate()) {
        databento_expiry_cache_.clear();
        databento_expiry_day_ = QDate::currentDate();
    }
    if (databento_expiry_cache_.contains(underlying)) {
        callback(databento_expiry_cache_.value(underlying));
        return;
    }
    auto& db_svc = fincept::DatabentoService::instance();
    if (!db_svc.has_api_key()) {
        callback({});
        return;
    }
    QJsonObject json_args;
    json_args[QStringLiteral("api_key")] = db_svc.api_key();
    json_args[QStringLiteral("symbol")] = underlying;
    // The args (with the API key) travel on stdin, never argv: any same-user process can
    // read a command line (Win32_Process.CommandLine, /proc/<pid>/cmdline).
    fincept::python::PythonRunner::RunOptions opts;
    opts.stdin_data = QJsonDocument(json_args).toJson(QJsonDocument::Compact);
    QPointer<OptionChainService> self = this;
    fincept::python::PythonRunner::instance().run_with_options(
        kDatabentoScript, {QStringLiteral("list_expiries"), QStringLiteral("--stdin")}, opts,
        [self, underlying, callback](fincept::python::PythonResult result) {
            if (!self)
                return;
            QStringList expiries;
            if (result.success) {
                QJsonParseError err;
                auto doc = QJsonDocument::fromJson(result.output.toUtf8(), &err);
                if (err.error == QJsonParseError::NoError && doc.isObject()) {
                    auto j = doc.object();
                    QString script_err;
                    if (!opt_chain_json_error(j, script_err)) {
                        for (const auto& v : j[QStringLiteral("expiries")].toArray())
                            expiries.append(v.toString());
                    } else {
                        LOG_WARN("OptionChain", QString("Databento expiries failed: %1").arg(script_err));
                    }
                }
            }
            if (!expiries.isEmpty())
                self->databento_expiry_cache_[underlying] = expiries;
            callback(expiries);
        });
}

bool OptionChainService::parse_chain_topic(const QString& topic, QString& broker, QString& underlying,
                                           QString& expiry) {
    // Format: option:chain:<broker>:<underlying>:<expiry>
    if (!topic.startsWith(kChainPrefix))
        return false;
    const QString tail = topic.mid(kChainPrefix.size());
    const QStringList parts = tail.split(QLatin1Char(':'));
    if (parts.size() != 3)
        return false;
    broker = parts.at(0);
    underlying = parts.at(1);
    expiry = parts.at(2);
    return !broker.isEmpty() && !underlying.isEmpty() && !expiry.isEmpty();
}

void OptionChainService::fail_chain(const QString& topic, const QString& reason) {
    LOG_TRANSITION("OptionChain", topic, 1, LogLevel::Warn,
                   logf("Option chain not available", {{"topic", topic}, {"error", reason}}));
    fincept::datahub::DataHub::instance().publish_error(topic, reason);
    emit chain_failed(topic, reason);
}

void OptionChainService::refresh_chain(const QString& broker_id, const QString& underlying, const QString& expiry) {
    if (broker_id == kDatabentoBrokerId) {
        refresh_chain_databento(underlying, expiry);
        return;
    }
    if (broker_id == QLatin1String("fyers")) {
        refresh_chain_fyers(broker_id, underlying, expiry);
        return;
    }

    const QString topic = chain_topic(broker_id, underlying, expiry);
    LOG_DEBUG("OptionChain", QString("refresh_chain: broker='%1' underlying='%2' expiry='%3' topic='%4'")
                                 .arg(broker_id, underlying, expiry, topic));

    IBroker* broker = BrokerRegistry::instance().get(broker_id);
    if (!broker) {
        in_flight_.remove(topic);
        fail_chain(topic, tr("%1 is not a broker this terminal knows.").arg(broker_id));
        return;
    }

    const QString exchange = ocs_exchange(broker_id, underlying);
    const QVector<Instrument> instruments =
        InstrumentService::instance().find_options_for_underlying(broker_id, underlying, expiry, exchange);
    if (instruments.isEmpty()) {
        in_flight_.remove(topic);
        fail_chain(topic,
                   tr("The contract list of %1 has no %2 options expiring %3.").arg(broker_id, underlying, expiry));
        return;
    }

    // One batched request: every option of the expiry, its future (a stand-in for the
    // underlying) and the underlying itself. Each quote comes back under the string it was
    // asked by, so that string is the key.
    const auto quote_key = [](const Instrument& i) { return i.brexchange + QLatin1Char(':') + i.brsymbol; };
    QStringList quote_syms;
    QString fut_sym;
    int contracts = 0;
    for (const auto& inst : instruments) {
        if (inst.instrument_type == InstrumentType::CE || inst.instrument_type == InstrumentType::PE) {
            quote_syms.append(quote_key(inst));
            ++contracts;
        } else if (inst.instrument_type == InstrumentType::FUT && fut_sym.isEmpty()) {
            fut_sym = quote_key(inst);
            quote_syms.append(fut_sym);
        }
    }
    const QString underlying_sym = underlying_symbol(broker_id, underlying);
    quote_syms.append(underlying_sym);

    const BrokerCredentials creds = ocs_credentials(broker_id);
    QPointer<OptionChainService> self = this;
    (void)QtConcurrent::run([self, broker, creds, quote_syms, quote_key, instruments, contracts, broker_id, underlying,
                             expiry, exchange, topic, underlying_sym, fut_sym]() {
        // Worker thread — broker REST calls block (BrokerHttp uses a QEventLoop internally).
        QElapsedTimer took;
        took.start();
        auto resp = broker->get_quotes(creds, QVector<QString>(quote_syms.begin(), quote_syms.end()));
        const qint64 fetch_ms = took.elapsed();
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, resp, fetch_ms, quote_key, instruments, contracts, broker_id, underlying, expiry, exchange, topic,
             underlying_sym, fut_sym]() {
                if (!self)
                    return;
                self->in_flight_.remove(topic);
                if (!resp.success || !resp.data.has_value()) {
                    self->fail_chain(topic,
                                     resp.error.isEmpty() ? tr("%1 sent no quotes.").arg(broker_id) : resp.error);
                    return;
                }

                QHash<QString, BrokerQuote> by_sym;
                by_sym.reserve(resp.data->size());
                for (const auto& q : *resp.data)
                    by_sym.insert(q.symbol, q);

                OptionChain chain;
                chain.broker_id = broker_id;
                chain.underlying = underlying;
                chain.expiry = expiry;
                chain.exchange = exchange;
                chain.kind = ocs_underlying_kind(broker_id, underlying);
                chain.timestamp_ms = ocs_india_quote_time(QDateTime::currentMSecsSinceEpoch());

                const BrokerQuote spot = by_sym.value(underlying_sym);
                const BrokerQuote future = fut_sym.isEmpty() ? BrokerQuote{} : by_sym.value(fut_sym);
                if (spot.ltp > 0) {
                    chain.spot = spot.ltp;
                    chain.spot_change = spot.change;
                    chain.spot_change_pct = spot.change_pct;
                } else if (const auto years =
                               option_years_left(expiry, ExpiryVenue::India,
                                                 QDateTime::fromMSecsSinceEpoch(chain.timestamp_ms, QTimeZone::UTC));
                           future.ltp > 0 && years) {
                    // The future of the same expiry is above the spot by the financing cost.
                    chain.spot = future.ltp * std::exp(-self->risk_free_rate() * *years);
                    chain.note = tr("%1 gave no price for %2 itself. The level shown is implied by its %3 future.")
                                     .arg(broker_id, underlying, expiry);
                } else {
                    chain.note = tr("%1 gave no price for %2 itself, so the at-the-money strike, implied volatility "
                                    "and Greeks cannot be computed.")
                                     .arg(broker_id, underlying);
                }

                QMap<double, OptionChainRow> by_strike;
                for (const auto& inst : instruments) {
                    const bool is_call = inst.instrument_type == InstrumentType::CE;
                    if (!is_call && inst.instrument_type != InstrumentType::PE)
                        continue;
                    OptionChainRow& row = by_strike[inst.strike];
                    row.strike = inst.strike;
                    if (row.lot_size == 0)
                        row.lot_size = inst.lot_size;
                    (is_call ? row.ce_token : row.pe_token) = inst.instrument_token;
                    (is_call ? row.ce_symbol : row.pe_symbol) = inst.symbol;
                    (is_call ? row.ce_quote : row.pe_quote) = by_sym.value(quote_key(inst));
                }
                chain.rows = QVector<OptionChainRow>(by_strike.cbegin(), by_strike.cend());

                if (chain_math::quoted_legs(chain) == 0) {
                    self->fail_chain(topic, tr("%1 returned no price for any of the %2 contracts of %3 %4.")
                                                .arg(broker_id)
                                                .arg(contracts)
                                                .arg(underlying, expiry));
                    return;
                }
                self->adopt_snapshot(chain, topic, fetch_ms);
            },
            Qt::QueuedConnection);
    });
}

void OptionChainService::refresh_term(const QString& topic, const QString& broker_id, const QString& underlying) {
    IBroker* broker = BrokerRegistry::instance().get(broker_id);
    const QDateTime at =
        QDateTime::fromMSecsSinceEpoch(ocs_india_quote_time(QDateTime::currentMSecsSinceEpoch()), QTimeZone::UTC);
    const QString exchange = ocs_exchange(broker_id, underlying);
    QMap<QDate, QVector<Instrument>> series; // by expiry
    for (const QString& expiry : list_expiries(broker_id, underlying)) {
        if (option_years_left(expiry, ExpiryVenue::India, at).value_or(0) > 0)
            series.insert(parse_option_expiry(expiry), InstrumentService::instance().find_options_for_underlying(
                                                           broker_id, underlying, expiry, exchange));
    }
    if (!broker || series.isEmpty()) {
        in_flight_.remove(topic);
        fincept::datahub::DataHub::instance().publish_error(
            topic, tr("%1 has no volatility by expiry for %2.").arg(broker_id, underlying));
        return;
    }

    const BrokerCredentials creds = ocs_credentials(broker_id);
    const QString own = underlying_symbol(broker_id, underlying);
    QPointer<OptionChainService> self = this;
    (void)QtConcurrent::run([self, topic, broker, creds, own, series, at, broker_id, underlying]() {
        struct Pair {
            VolatilityTerm::Point point;
            QString call, put;
        };
        QElapsedTimer took;
        took.start();
        const auto level = broker->get_quotes(creds, {own});
        QString problem = level.error;
        VolatilityTerm term;
        term.timestamp_ms = at.toMSecsSinceEpoch();
        if (level.success && level.data && !level.data->isEmpty())
            term.spot = level.data->first().ltp;
        QVector<Pair> pairs;
        QVector<QString> asked;
        QHash<QString, BrokerQuote> quotes;
        if (term.spot > 0) {
            for (auto it = series.cbegin(); it != series.cend() && pairs.size() < kOcsTermExpiries; ++it) {
                QMap<double, Pair> strikes;
                for (const Instrument& i : it.value()) {
                    const QString key = i.brexchange + QLatin1Char(':') + i.brsymbol;
                    if (i.instrument_type == InstrumentType::CE)
                        strikes[i.strike].call = key;
                    else if (i.instrument_type == InstrumentType::PE)
                        strikes[i.strike].put = key;
                }
                Pair nearest;
                for (auto s = strikes.cbegin(); s != strikes.cend(); ++s) {
                    if (!s->call.isEmpty() && !s->put.isEmpty() &&
                        (nearest.call.isEmpty() ||
                         std::abs(s.key() - term.spot) < std::abs(nearest.point.strike - term.spot))) {
                        nearest = *s;
                        nearest.point.strike = s.key();
                    }
                }
                if (nearest.call.isEmpty())
                    continue;
                nearest.point.expiry = it.key();
                nearest.point.days = at.msecsTo(option_expiry_moment(it.key(), ExpiryVenue::India)) / 86'400'000.0;
                asked << nearest.call << nearest.put;
                pairs.append(nearest);
            }
            const auto r = broker->get_quotes(creds, asked);
            problem = r.error;
            for (const BrokerQuote& q : r.data.value_or(QVector<BrokerQuote>{}))
                quotes.insert(q.symbol, q);
        }
        const qint64 fetch_ms = took.elapsed();
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, topic, term, pairs, quotes, problem, fetch_ms, broker_id, underlying]() mutable {
                if (!self)
                    return;
                self->in_flight_.remove(topic);
                const double rate = self->risk_free_rate_for(broker_id);
                for (const Pair& p : std::as_const(pairs)) {
                    const auto iv = [&](const QString& key, bool is_call) {
                        return chain_math::value_leg(term.spot, p.point.strike, p.point.days / 365.0, rate, 0, is_call,
                                                     chain_math::leg_price(quotes.value(key)))
                            .iv;
                    };
                    const double call = iv(p.call, true), put = iv(p.put, false);
                    if (call > 0 && put > 0) { // one alone carries the whole error of the forward price
                        term.points.append(p.point);
                        term.points.last().atm_iv = (call + put) / 2;
                    }
                }
                auto& hub = fincept::datahub::DataHub::instance();
                if (term.points.isEmpty()) {
                    hub.publish_error(
                        topic, problem.isEmpty()
                                   ? tr("%1 sent no prices of %2 options at the money.").arg(broker_id, underlying)
                                   : problem);
                    return;
                }
                hub.publish(topic, QVariant::fromValue(term),
                            std::max(self->good_for(broker_id, fetch_ms), std::chrono::milliseconds(kOcsTermPollMs)));
            },
            Qt::QueuedConnection);
    });
}

void OptionChainService::refresh_chain_databento(const QString& underlying, const QString& expiry) {
    const QString topic = chain_topic(kDatabentoBrokerId, underlying, expiry);
    // refresh() has already claimed in_flight_[topic] before dispatching here (it is
    // the only caller), so re-checking it would make every Databento refresh return
    // before any work was done — and leave the flag stuck, blocking all later
    // refreshes too. The guard lives in refresh(); this function only releases it.
    auto& db_svc = fincept::DatabentoService::instance();
    if (!db_svc.has_api_key()) {
        in_flight_.remove(topic);
        fail_chain(topic, tr("No Databento API key configured"));
        return;
    }

    in_flight_[topic] = true;

    QJsonObject json_args;
    json_args[QStringLiteral("api_key")] = db_svc.api_key();
    json_args[QStringLiteral("symbol")] = underlying;
    json_args[QStringLiteral("expiry")] = expiry;
    // API key on stdin, never argv — see list_databento_expiries().
    fincept::python::PythonRunner::RunOptions opts;
    opts.stdin_data = QJsonDocument(json_args).toJson(QJsonDocument::Compact);

    QPointer<OptionChainService> self = this;
    fincept::python::PythonRunner::instance().run_with_options(
        kDatabentoScript, {QStringLiteral("get_chain"), QStringLiteral("--stdin")}, opts,
        [self, topic, underlying, expiry](fincept::python::PythonResult result) {
            if (!self)
                return;
            self->in_flight_.remove(topic);

            if (!result.success) {
                self->fail_chain(topic, result.error);
                return;
            }

            QJsonParseError err;
            auto doc = QJsonDocument::fromJson(result.output.toUtf8(), &err);
            if (err.error != QJsonParseError::NoError || !doc.isObject()) {
                self->fail_chain(topic, tr("The Databento reply could not be read: %1").arg(err.errorString()));
                return;
            }
            auto j = doc.object();
            if (QString msg; opt_chain_json_error(j, msg)) {
                self->fail_chain(topic, msg);
                return;
            }

            double spot = j[QStringLiteral("spot")].toDouble(0);
            QJsonArray rows_arr = j[QStringLiteral("rows")].toArray();

            OptionChain chain;
            chain.broker_id = kDatabentoBrokerId;
            chain.underlying = underlying;
            chain.expiry = expiry;
            chain.spot = spot;
            chain.kind = UnderlyingKind::Stock;
            // Daily closing prices: from the close of the day the script names.
            const QDate session = QDate::fromString(j[QStringLiteral("session_date")].toString(), Qt::ISODate);
            if (!session.isValid()) {
                self->fail_chain(topic, tr("The Databento reply does not say which session its prices are from."));
                return;
            }
            chain.timestamp_ms = option_expiry_moment(session, ExpiryVenue::US).toMSecsSinceEpoch();
            chain.note =
                tr("Closing prices of %1, not live quotes.").arg(fincept::ui::formatting::calendar_date(session));
            const int listed = j[QStringLiteral("contracts_listed")].toInt();
            const int loaded = j[QStringLiteral("contracts_loaded")].toInt();
            if (loaded < listed)
                chain.note += QLatin1Char(' ') + tr("Only the %1 of %2 contracts closest to the underlying's price are "
                                                    "loaded.")
                                                     .arg(loaded)
                                                     .arg(listed);
            if (spot <= 0)
                chain.note +=
                    QLatin1Char(' ') + tr("Databento gave no price for %1 itself, so the at-the-money strike, "
                                          "implied volatility and Greeks cannot be computed.")
                                           .arg(underlying);
            chain.rows.reserve(rows_arr.size());

            for (const auto& rv : rows_arr) {
                auto ro = rv.toObject();
                OptionChainRow row;
                row.strike = ro[QStringLiteral("strike")].toDouble();
                row.lot_size = ro[QStringLiteral("lot_size")].toInt(100);
                row.ce_token = static_cast<qint64>(ro[QStringLiteral("ce_token")].toDouble());
                row.pe_token = static_cast<qint64>(ro[QStringLiteral("pe_token")].toDouble());
                row.ce_symbol = ro[QStringLiteral("ce_symbol")].toString();
                row.pe_symbol = ro[QStringLiteral("pe_symbol")].toString();

                row.ce_quote.symbol = row.ce_symbol;
                row.ce_quote.ltp = ro[QStringLiteral("ce_ltp")].toDouble();
                row.ce_quote.bid = ro[QStringLiteral("ce_bid")].toDouble();
                row.ce_quote.ask = ro[QStringLiteral("ce_ask")].toDouble();
                row.ce_quote.volume = static_cast<qint64>(ro[QStringLiteral("ce_volume")].toDouble());
                row.ce_quote.oi = static_cast<qint64>(ro[QStringLiteral("ce_oi")].toDouble());

                row.pe_quote.symbol = row.pe_symbol;
                row.pe_quote.ltp = ro[QStringLiteral("pe_ltp")].toDouble();
                row.pe_quote.bid = ro[QStringLiteral("pe_bid")].toDouble();
                row.pe_quote.ask = ro[QStringLiteral("pe_ask")].toDouble();
                row.pe_quote.volume = static_cast<qint64>(ro[QStringLiteral("pe_volume")].toDouble());
                row.pe_quote.oi = static_cast<qint64>(ro[QStringLiteral("pe_oi")].toDouble());

                chain.rows.append(row);
            }

            // Without open interest (statistics schema not licensed) PCR and max pain stay
            // unavailable: there is none to compute them from.
            if (!j.value(QStringLiteral("oi_available")).toBool(true))
                chain.note += QLatin1Char(' ') + tr("No open interest is available for this session.");
            self->adopt_snapshot(chain, topic, 0);
        });
}

// ── Fyers option chain via /data/options-chain-v3 ─────────────────────────────
// The whole chain with its open interest and the underlying in a single REST call. Its own
// IV and Greeks are not used: ticks move the prices between two calls, and one chain must
// not mix two sources (or two moments) of them.

void OptionChainService::refresh_chain_fyers(const QString& broker_id, const QString& underlying,
                                             const QString& expiry) {
    const QString topic = chain_topic(broker_id, underlying, expiry);
    LOG_DEBUG("OptionChain", QString("refresh_chain_fyers: %1/%2/%3").arg(broker_id, underlying, expiry));

    // Map underlying to Fyers API symbol
    static const QHash<QString, QString> kIndexMap = {
        {"NIFTY", "NSE:NIFTY50-INDEX"},         {"BANKNIFTY", "NSE:NIFTYBANK-INDEX"},
        {"FINNIFTY", "NSE:FINNIFTY-INDEX"},     {"MIDCPNIFTY", "NSE:MIDCPNIFTY-INDEX"},
        {"NIFTYNXT50", "NSE:NIFTYNXT50-INDEX"}, {"SENSEX", "BSE:SENSEX-INDEX"},
        {"BANKEX", "BSE:BANKEX-INDEX"},
    };
    QString api_sym = kIndexMap.value(underlying);
    if (api_sym.isEmpty()) {
        const auto own = InstrumentService::instance().resolve(underlying_symbol(broker_id, underlying), broker_id);
        api_sym = own ? own->brexchange + ":" + own->brsymbol : "NSE:" + underlying + "-EQ";
    }

    const BrokerCredentials creds = ocs_credentials(broker_id);
    QString url = QString("https://api-t1.fyers.in/data/options-chain-v3?symbol=%1&strikecount=50")
                      .arg(QString::fromLatin1(QUrl::toPercentEncoding(api_sym))); // "NSE:M&M-EQ"
    // The API names an expiry by the unix time trading in it ends.
    if (const QDateTime end = option_expiry_moment(parse_option_expiry(expiry), ExpiryVenue::India); end.isValid())
        url += QString("&timestamp=%1").arg(end.toSecsSinceEpoch());

    QPointer<OptionChainService> self = this;
    (void)QtConcurrent::run([self, creds, url, broker_id, underlying, expiry, topic]() {
        QMap<QString, QString> headers = {
            {"Authorization", creds.api_key + ":" + creds.access_token},
            {"Content-Type", "application/json"},
            {"Accept", "application/json"},
            {"version", "3"},
        };
        QElapsedTimer took;
        fincept::trading::BrokerHttpResponse resp;
        resp.error = QStringLiteral("Fyers answers only so many questions about prices. Try again in a minute.");
        if (fincept::trading::FyersBroker().wait_for_prices(creds)) { // it blocks an account that asks too fast
            took.start();
            resp = fincept::trading::BrokerHttp::instance().get(url, headers);
        }
        const qint64 fetch_ms = took.elapsed();
        if (!self)
            return;

        QMetaObject::invokeMethod(
            self.data(),
            [self, resp, fetch_ms, broker_id, underlying, expiry, topic]() {
                if (!self)
                    return;
                self->in_flight_.remove(topic);

                if (!resp.success || resp.json.value("s").toString() != "ok") {
                    self->fail_chain(topic,
                                     resp.success ? resp.json.value("message").toString(tr("API error")) : resp.error);
                    return;
                }

                auto data = resp.json.value("data").toObject();
                auto arr = data.value("optionsChain").toArray();
                LOG_DEBUG("OptionChain", QString("Fyers option chain: %1 entries").arg(arr.size()));

                double spot = 0, spot_chg = 0, spot_chg_pct = 0;
                QMap<double, OptionChainRow> by_strike;

                for (const auto& v : arr) {
                    auto o = v.toObject();
                    double strike = o.value("strike_price").toDouble();
                    QString opt_type = o.value("option_type").toString();

                    if (strike < 0 || opt_type.isEmpty()) {
                        spot = o.value("ltp").toDouble();
                        spot_chg = o.value("ltpch").toDouble();
                        spot_chg_pct = o.value("ltpchp").toDouble();
                        continue;
                    }

                    BrokerQuote q;
                    q.symbol = o.value("symbol").toString();
                    q.ltp = o.value("ltp").toDouble();
                    q.bid = o.value("bid").toDouble();
                    q.ask = o.value("ask").toDouble();
                    q.volume = o.value("volume").toDouble();
                    q.change = o.value("ltpch").toDouble();
                    q.change_pct = o.value("ltpchp").toDouble();
                    q.oi = qint64(o.value("oi").toDouble());
                    q.oi_change_pct = o.value("oichp").toDouble();

                    const bool is_call = opt_type == QLatin1String("CE");
                    if (!is_call && opt_type != QLatin1String("PE"))
                        continue;
                    OptionChainRow& row = by_strike[strike];
                    row.strike = strike;
                    (is_call ? row.ce_quote : row.pe_quote) = q;
                    (is_call ? row.ce_token : row.pe_token) = o.value("fyToken").toString().toLongLong();
                    (is_call ? row.ce_symbol : row.pe_symbol) = q.symbol;
                }

                OptionChain chain;
                chain.broker_id = broker_id;
                chain.underlying = underlying;
                chain.expiry = expiry;
                chain.spot = spot;
                chain.spot_change = spot_chg;
                chain.spot_change_pct = spot_chg_pct;
                chain.exchange = ocs_exchange(broker_id, underlying);
                chain.kind = ocs_underlying_kind(broker_id, underlying);
                chain.timestamp_ms = ocs_india_quote_time(QDateTime::currentMSecsSinceEpoch());
                chain.rows = QVector<OptionChainRow>(by_strike.cbegin(), by_strike.cend());
                if (chain_math::quoted_legs(chain) == 0) {
                    self->fail_chain(
                        topic,
                        tr("%1 returned no price for any contract of %2 %3.").arg(broker_id, underlying, expiry));
                    return;
                }
                if (spot <= 0)
                    chain.note = tr("%1 gave no price for %2 itself, so the at-the-money strike, implied volatility "
                                    "and Greeks cannot be computed.")
                                     .arg(broker_id, underlying);

                // options-chain-v3 omits lot size — backfill from the instrument
                // master (all legs of an underlying and expiry share one lot) so the chain,
                // strategy builder, and right-click order path all have it.
                int lot_size = 0;
                for (const auto& in : InstrumentService::instance().find_options_for_underlying(
                         broker_id, underlying, expiry, chain.exchange)) {
                    if (in.lot_size > 0) {
                        lot_size = in.lot_size;
                        break;
                    }
                }
                if (lot_size > 0)
                    for (auto& row : chain.rows)
                        row.lot_size = lot_size;

                self->adopt_snapshot(chain, topic, fetch_ms);
            },
            Qt::QueuedConnection);
    });
}

// ── Completing and publishing a chain ─────────────────────────────────────────

void OptionChainService::price_chain(OptionChain& chain) {
    // Time to expiry from the moment the quotes are from, not from now: a chain looked at
    // in the evening still holds the closing prices of 15:30.
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(chain.timestamp_ms, QTimeZone::UTC);
    const auto years = option_years_left(chain.expiry, expiry_venue(chain.broker_id), at);
    // q = 0: no dividend forecasts for indices and stocks here.
    chain_math::price(chain, years.value_or(0.0), risk_free_rate_for(chain.broker_id));
}

void OptionChainService::adopt_snapshot(OptionChain chain, const QString& topic, qint64 fetch_ms) {
    LOG_TRANSITION("OptionChain", topic, 0, LogLevel::Info, logf("Option chain available again", {{"topic", topic}}));
    const QHash<qint64, double> oi_bases = chain_math::oi_bases(chain, previous_close_oi(chain));
    chain_math::apply_oi_bases(chain, oi_bases);
    chain.oi_change_known = !oi_bases.isEmpty();
    price_chain(chain);
    LOG_DEBUG("OptionChain", QString("Snapshot %1: %2 strikes, spot=%3, ATM=%4, PCR=%5 (%6 ms)")
                                 .arg(topic)
                                 .arg(chain.rows.size())
                                 .arg(chain.spot, 0, 'f', 2)
                                 .arg(chain.atm_strike, 0, 'f', 2)
                                 .arg(chain.pcr, 0, 'f', 3)
                                 .arg(fetch_ms));
    publish_chain(chain, topic, good_for(chain.broker_id, fetch_ms));
    publish_per_leg_ticks(chain);
    start_live_feed(chain, topic, oi_bases);
}

void OptionChainService::publish_chain(const OptionChain& chain, const QString& topic, std::chrono::milliseconds ttl) {
    last_chain_ = chain;
    auto& hub = fincept::datahub::DataHub::instance();
    const QString series = chain.broker_id + ":" + chain.underlying + ":" + chain.expiry;
    hub.publish(topic, QVariant::fromValue(chain), ttl);
    hub.publish(kPcrPrefix + series, QVariant::fromValue(chain.pcr));
    hub.publish(kMaxPainPrefix + series, QVariant::fromValue(chain.max_pain));
    publish_atm_iv(chain);
    emit chain_published(chain);
}

std::chrono::milliseconds OptionChainService::good_for(const QString& broker_id, qint64 fetch_ms) const {
    using std::chrono::milliseconds;
    if (broker_id == kDatabentoBrokerId)
        return milliseconds(kOcsDatabentoPollMs);
    // A broker that is asked contract by contract is busy with it for a while: chains take
    // at most a third of its time.
    if (core::market::nse_fo_market_open())
        return milliseconds(std::max<qint64>(kOcsPollMs, 3 * fetch_ms));
    const qint64 to_open = ocs_ms_to_open();
    return milliseconds(to_open > 0 ? std::clamp<qint64>(to_open, kOcsPollMs, kOcsClosedPollMs) : kOcsClosedPollMs);
}

QHash<qint64, qint64> OptionChainService::previous_close_oi(const OptionChain& chain) {
    const auto* nse = ocs_nse();
    if (!nse || expiry_venue(chain.broker_id) != ExpiryVenue::India)
        return {};
    const auto is_trading_day = [nse](QDate d) { return core::market::is_trading_day(*nse, d); };
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(chain.timestamp_ms, QTimeZone::UTC);
    const QDate session = india_session_date(at, is_trading_day);
    const auto span = previous_close_span(at, is_trading_day);
    if (!span)
        return {};
    if (session != oi_close_session_) {
        oi_close_.clear();
        oi_close_session_ = session;
    }
    QVector<qint64> unknown;
    const auto need = [&](qint64 token, const BrokerQuote& q) {
        if (token != 0 && q.oi_change_pct == 0 && !oi_close_.contains(token))
            unknown.append(token);
    };
    for (const auto& row : chain.rows) {
        need(row.ce_token, row.ce_quote);
        need(row.pe_token, row.pe_quote);
    }
    if (!unknown.isEmpty()) {
        auto stored = fincept::OISnapshotsRepository::instance().last_oi(unknown, span->from, span->to);
        if (stored.is_err()) {
            LOG_DEBUG("OptionChain",
                      QString("Previous open interest not readable: %1").arg(QString::fromStdString(stored.error())));
            return oi_close_;
        }
        for (const qint64 token : std::as_const(unknown))
            oi_close_.insert(token, stored.value().value(token, 0));
    }
    return oi_close_;
}

double OptionChainService::risk_free_rate() {
    if (risk_free_rate_loaded_)
        return risk_free_rate_;
    risk_free_rate_loaded_ = true;
    auto r = fincept::SettingsRepository::instance().get(QStringLiteral("fno.risk_free_rate"),
                                                         QString::number(kDefaultRiskFreeRate, 'f', 4));
    if (r.is_err()) {
        risk_free_rate_ = kDefaultRiskFreeRate;
        return risk_free_rate_;
    }
    bool ok = false;
    const double v = r.value().toDouble(&ok);
    risk_free_rate_ = (ok && v > 0 && v < 0.5) ? v : kDefaultRiskFreeRate;
    LOG_DEBUG("OptionChain", QString("Risk-free rate r=%1").arg(risk_free_rate_, 0, 'f', 4));
    return risk_free_rate_;
}

double OptionChainService::risk_free_rate_for(const QString& broker_id) {
    return broker_id == kDatabentoBrokerId ? kUSRiskFreeRate : risk_free_rate();
}

void OptionChainService::publish_per_leg_ticks(const OptionChain& chain) {
    auto& hub = fincept::datahub::DataHub::instance();
    int published = 0;
    for (const auto& row : chain.rows) {
        if (row.ce_token != 0) {
            const QString t = kTickPrefix + chain.broker_id + ":" + QString::number(row.ce_token);
            hub.publish(t, QVariant::fromValue(row.ce_quote));
            ++published;
        }
        if (row.pe_token != 0) {
            const QString t = kTickPrefix + chain.broker_id + ":" + QString::number(row.pe_token);
            hub.publish(t, QVariant::fromValue(row.pe_quote));
            ++published;
        }
    }
    LOG_DEBUG("OptionChain", QString("Per-leg tick fan-out: %1 publishes").arg(published));
}

// ── Pin contracts ──────────────────────────────────────────────────────────

void OptionChainService::pin_contracts(const QString& topic, const QStringList& symbols) {
    if (symbols.isEmpty())
        pinned_contracts_.remove(topic);
    else
        pinned_contracts_[topic] = symbols;

    // A chain that is being streamed takes the new pins at once.
    if (const auto it = feeds_.constFind(topic); it != feeds_.constEnd()) {
        const OptionChain current = it->chain;
        const QHash<qint64, double> oi_bases = it->oi_bases;
        start_live_feed(current, topic, oi_bases);
    }
}

// ── Live feed ───────────────────────────────────────────────────────────────

void OptionChainService::start_live_feed(const OptionChain& chain, const QString& topic,
                                         const QHash<qint64, double>& oi_bases) {
    using fincept::trading::AccountDataStream;
    using fincept::trading::AccountManager;
    using fincept::trading::ConnectionState;
    using fincept::trading::DataStreamManager;

    // Snapshots only: US closing prices, a closed market, no connected account, or a broker
    // without a live feed (or one whose socket is down right now — the next snapshot asks again).
    if (expiry_venue(chain.broker_id) != ExpiryVenue::India || !core::market::nse_fo_market_open()) {
        stop_live_feed(topic);
        return;
    }
    QString account_id;
    for (const auto& acct : AccountManager::instance().list_accounts(chain.broker_id)) {
        if (AccountManager::instance().connection_state(acct.account_id) == ConnectionState::Connected) {
            account_id = acct.account_id;
            break;
        }
    }
    auto& streams = DataStreamManager::instance();
    AccountDataStream* stream = nullptr;
    if (!account_id.isEmpty()) {
        streams.start_stream(account_id); // idempotent: creates + starts, or resumes
        stream = streams.stream_for(account_id);
    }
    if (!stream || !stream->live_feed_connected()) {
        stop_live_feed(topic);
        return;
    }

    LiveFeed feed;
    const auto previous = feeds_.constFind(topic);
    if (previous != feeds_.constEnd() && previous->account_id == account_id) {
        feed.last_tick_ms = previous->last_tick_ms;
        feed.last_spot_ms = previous->last_spot_ms;
    } else if (previous != feeds_.constEnd()) {
        stop_live_feed(topic); // another account now: release the old one's symbols
    }
    feed.account_id = account_id;
    feed.chain = chain;
    feed.oi_bases = oi_bases;
    feed.fetched_ms = QDateTime::currentMSecsSinceEpoch();
    if (chain.spot > 0 && chain.spot_change != 0)
        feed.spot_previous_close = chain.spot - chain.spot_change;

    // Ticks come back under exactly the string that was subscribed.
    QStringList symbols;
    const auto add_leg = [&](int row, bool is_call, const QString& name) {
        const OptionChainRow& r = chain.rows.at(row);
        const QString& symbol = is_call ? r.ce_symbol : r.pe_symbol;
        if (symbol.isEmpty() || (is_call ? r.ce_token : r.pe_token) == 0)
            return;
        const QString key = !name.isEmpty()                     ? name
                            : symbol.contains(QLatin1Char(':')) ? symbol
                                                                : chain.exchange + QLatin1Char(':') + symbol;
        if (!feed.legs.contains(key)) {
            feed.legs.insert(key, {row, is_call});
            symbols.append(key);
        }
    };
    int atm = 0;
    for (int i = 1; i < chain.rows.size(); ++i) {
        if (std::abs(chain.rows[i].strike - chain.atm_strike) < std::abs(chain.rows[atm].strike - chain.atm_strike))
            atm = i;
    }
    if (chain.atm_strike <= 0)
        atm = int(chain.rows.size()) / 2; // no spot: the middle of the ladder
    const int last = std::min(int(chain.rows.size()) - 1, atm + kOcsLiveStrikes);
    for (int i = std::max(0, atm - kOcsLiveStrikes); i <= last; ++i) {
        add_leg(i, true, {});
        add_leg(i, false, {});
    }
    for (const QString& pin : pinned_contracts_.value(topic)) {
        if (pin.isEmpty() || symbols.contains(pin))
            continue;
        const QString bare = pin.section(QLatin1Char(':'), -1);
        bool in_chain = false;
        for (int i = 0; i < chain.rows.size() && !in_chain; ++i) {
            const bool ce = chain.rows[i].ce_symbol.section(QLatin1Char(':'), -1) == bare;
            const bool pe = chain.rows[i].pe_symbol.section(QLatin1Char(':'), -1) == bare;
            if (ce || pe) {
                add_leg(i, ce, pin);
                in_chain = true;
            }
        }
        if (!in_chain)
            symbols.append(pin); // still streamed for whoever pinned it
    }
    feed.spot_symbol = underlying_symbol(chain.broker_id, chain.underlying);
    symbols.append(feed.spot_symbol);

    const bool is_new = !feeds_.contains(topic);
    feeds_.insert(topic, feed);
    connect(stream, &AccountDataStream::quote_updated, this, &OptionChainService::on_live_quote, Qt::UniqueConnection);
    stream->subscribe_symbols(topic, symbols); // replaces this chain's earlier set
    if (!live_timer_.isActive())
        live_timer_.start();
    if (is_new)
        LOG_INFO("OptionChain",
                 logf("Live option chain started",
                      {{"topic", topic}, {"account", log_mask(account_id)}, {"symbols", symbols.size()}}));
}

void OptionChainService::stop_live_feed(const QString& topic) {
    const auto it = feeds_.constFind(topic);
    if (it == feeds_.constEnd())
        return;
    const QString account_id = it->account_id;
    feeds_.erase(it);
    if (feeds_.isEmpty())
        live_timer_.stop();
    if (auto* stream = fincept::trading::DataStreamManager::instance().stream_for(account_id))
        stream->unsubscribe_consumer(topic);
    LOG_INFO("OptionChain", logf("Live option chain stopped", {{"topic", topic}}));
}

void OptionChainService::on_live_quote(const QString& account_id, const QString& symbol, const BrokerQuote& quote) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = feeds_.begin(); it != feeds_.end(); ++it) {
        LiveFeed& feed = it.value();
        if (feed.account_id != account_id)
            continue;
        if (symbol == feed.spot_symbol) {
            if (quote.ltp <= 0)
                continue;
            feed.chain.spot = quote.ltp;
            feed.chain.note.clear(); // it said the underlying had no price
            if (quote.change != 0 || quote.change_pct != 0) {
                feed.chain.spot_change = quote.change;
                feed.chain.spot_change_pct = quote.change_pct;
            } else if (feed.spot_previous_close > 0) {
                feed.chain.spot_change = quote.ltp - feed.spot_previous_close;
                feed.chain.spot_change_pct = 100.0 * feed.chain.spot_change / feed.spot_previous_close;
            }
            feed.last_spot_ms = now;
        } else if (const auto leg = feed.legs.constFind(symbol); leg != feed.legs.constEnd()) {
            if (quote.ltp <= 0 && quote.bid <= 0 && quote.ask <= 0 && quote.oi <= 0)
                continue;
            OptionChainRow& row = feed.chain.rows[leg->row];
            const qint64 token = leg->is_call ? row.ce_token : row.pe_token;
            BrokerQuote& held = leg->is_call ? row.ce_quote : row.pe_quote;
            held = chain_math::merge_tick(held, quote);
            held.oi_change_pct = chain_math::oi_change_pct(held.oi, feed.oi_bases.value(token, 0));
            // Straight to the table cell: OptionChainModel::update_leg_quote.
            fincept::datahub::DataHub::instance().publish(
                kTickPrefix + feed.chain.broker_id + ":" + QString::number(token), QVariant::fromValue(held));
        } else {
            continue;
        }
        feed.last_tick_ms = now;
        feed.changed = true;
    }
}

void OptionChainService::publish_live_feeds() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool open = core::market::nse_fo_market_open();
    const QStringList topics = feeds_.keys(); // a subscriber may end a feed while it is told
    for (const QString& topic : topics) {
        if (!open) {
            stop_live_feed(topic); // the hub's next fetch brings the closing prices
            continue;
        }
        const auto it = feeds_.find(topic);
        if (it == feeds_.end() || !it->changed)
            continue;
        it->changed = false;
        it->chain.timestamp_ms = it->last_tick_ms;
        price_chain(it->chain);
        // The hub fetches when this publish runs out: when the ticks stop, and once a minute
        // for the strikes that are not streamed. Without a live price of the underlying its
        // level is only as good as the last snapshot, so those keep their usual pace.
        const bool spot_live = now - it->last_spot_ms < kOcsLiveGapMs;
        const qint64 due = it->fetched_ms + (spot_live ? kOcsLiveResyncMs : kOcsPollMs) - now;
        const OptionChain current = it->chain;
        publish_chain(current, topic, std::chrono::milliseconds(std::clamp<qint64>(due, 500, kOcsLiveGapMs)));
    }
}

void OptionChainService::publish_atm_iv(const OptionChain& chain) {
    const double atm_iv = chain_math::atm_iv(chain);
    if (!(atm_iv > 0))
        return;
    fincept::datahub::DataHub::instance().publish(kAtmIvPrefix + chain.broker_id + ":" + chain.underlying,
                                                  QVariant::fromValue(atm_iv));

    // The day's value of this expiry, for the IV percentile. A synchronous SQLite write on
    // the UI thread for a daily series: once a minute per chain is plenty, the last one stays.
    const QString topic = chain_topic(chain.broker_id, chain.underlying, chain.expiry);
    const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
    if (now_ms - iv_persist_ms_.value(topic, 0) < kIvPersistMinGapMs)
        return;
    const ExpiryVenue venue = expiry_venue(chain.broker_id);
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(chain.timestamp_ms, QTimeZone::UTC);
    const double days_left = option_years_left(chain.expiry, venue, at).value_or(0.0) * 365.0;
    if (days_left < 1.0 / 24.0)
        return; // in the last hour the figure is mostly the bid / ask spread
    iv_persist_ms_[topic] = now_ms;
    const auto r = fincept::IvHistoryRepository::instance().upsert(
        {chain.underlying, parse_option_expiry(chain.expiry).toString(Qt::ISODate),
         at.toTimeZone(expiry_time_zone(venue)).date().toString(Qt::ISODate), days_left, atm_iv});
    if (r.is_err())
        LOG_DEBUG("OptionChain", QString("IV history not written: %1").arg(QString::fromStdString(r.error())));
}

} // namespace fincept::services::options
