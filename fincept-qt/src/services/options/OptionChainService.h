#pragma once
// OptionChainService — DataHub Producer for `option:chain:*` and friends.
//
// How a chain is kept current:
//   - A snapshot of the whole chain is fetched (the broker's get_quotes for every
//     contract of the expiry and the underlying itself), completed (open-interest
//     change, ATM, PCR, max pain, IV and Greeks: services/options/ChainMath) and
//     published on `option:chain:<broker>:<underlying>:<expiry>`.
//   - While the market is open and a panel shows the chain it is fetched every 10 s,
//     less often from a broker that takes long to answer. The hub schedules that: each
//     publish says how long the snapshot stays good.
//   - When the account has a live feed, the strikes around the money and the
//     underlying are streamed as well (LiveFeed): ticks patch the snapshot, and every
//     2 s everything derived from it is computed again from the patched quotes and
//     spot. Snapshots then only follow once a minute.
//   - OptionChain::timestamp_ms is the time the quotes are from, never the time they
//     were published: outside trading hours that is the end of the last session.
//
// The service is a singleton so it can be registered from main.cpp and
// looked up from any consumer screen. It DOES NOT spawn Python directly
// (D1) — IV and Greeks are computed in-process (services/options/OptionPricing).
// It is the sole hub producer for the option:* topic family (D2).
//
// Not thread-safe in the API surface; all entry points must be called
// from the UI thread. Internal QtConcurrent work is marshalled back via
// QMetaObject::invokeMethod / QPointer guards.

#include "datahub/Producer.h"
#include "services/options/OptionChainTypes.h"
#include "services/options/OptionExpiry.h"

#include <QDate>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <chrono>
#include <functional>

namespace fincept::services::options {

class OptionChainService : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    static OptionChainService& instance();

    /// Idempotent — registers as Producer for the option:* topic families and
    /// installs default policies. Called from main.cpp after datahub
    /// metatype registration.
    void ensure_registered_with_hub();

    // ── fincept::datahub::Producer ──────────────────────────────────────────
    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override;

    // ── Consumer-facing helpers ─────────────────────────────────────────────

    /// Risk-free rate (decimal) the chain's Greeks are priced with for `broker_id`: the
    /// `fno.risk_free_rate` setting for Indian brokers, a US T-bill level for Databento.
    /// The Builder's target-day curve and POP reuse it so they price on the same curve as
    /// the ribbon Greeks instead of a separate hard-coded default.
    double risk_free_rate_for(const QString& broker_id);

    /// One-shot read of the current cached chain, or std::nullopt when no
    /// snapshot exists. Triggers no fetch — wrapper around DataHub::peek.
    /// Streaming consumers should subscribe to the topic instead.
    QString chain_topic(const QString& broker_id, const QString& underlying, const QString& expiry) const;

    /// The topic of the at-the-money volatility by expiry (VolatilityTerm). Indian brokers only.
    static QString term_topic(const QString& broker_id, const QString& underlying);

    /// Last published chain snapshot — available immediately for sub-tabs
    /// that are lazily constructed after the initial chain publish.
    const fincept::services::options::OptionChain& last_chain() const { return last_chain_; }

    /// The chain topic the F&O screen's Chain tab is showing (set by ChainSubTab).
    /// The Builder / OI / Screener / Multi-Straddle tabs receive EVERY published
    /// chain (other expiries, algo deployments' chains); they drop the ones that
    /// are not this series. Empty = no filter. UI thread only.
    void set_focus_topic(const QString& topic) { focus_topic_ = topic; }
    QString focus_topic() const { return focus_topic_; }
    /// True when `chain` is the focused series (or nothing is focused yet).
    bool is_focus_chain(const fincept::services::options::OptionChain& chain) const {
        return focus_topic_.isEmpty() || chain_topic(chain.broker_id, chain.underlying, chain.expiry) == focus_topic_;
    }

    /// List underlyings + expiries from InstrumentService for picker UIs. `with_bse`: also
    /// what only BSE lists (SENSEX, BANKEX). Not for the algo engine, which sends the legs
    /// of its option strategies to NFO.
    /// For broker_id == "databento", returns hardcoded US equity list / cached expiries.
    QStringList list_underlyings(const QString& broker_id, bool with_bse = false) const;
    QStringList list_expiries(const QString& broker_id, const QString& underlying) const;

    /// The market whose hours the options of a chain source trade and expire by.
    static ExpiryVenue expiry_venue(const QString& broker_id);

    /// What an Indian broker is asked for the underlying itself: "NSE_INDEX:NIFTY",
    /// "BSE_INDEX:SENSEX", "NSE:RELIANCE".
    static QString underlying_symbol(const QString& broker_id, const QString& underlying);

    /// Async expiry fetch for Databento — calls Python script, caches result.
    void list_databento_expiries(const QString& underlying, std::function<void(QStringList)> callback);

    /// Pin extra contract symbols into the live WS subscription window for a chain
    /// topic. Replaces any prior pin set for that topic; an empty list clears pins.
    /// Call from the main thread only.
    void pin_contracts(const QString& topic, const QStringList& symbols);
    /// Returns the currently-pinned symbols for `topic` (empty when no pins set).
    QStringList pinned_contracts_for(const QString& topic) const { return pinned_contracts_.value(topic); }

  signals:
    /// Emitted alongside the hub publish so callers can connect via Qt
    /// signals if they prefer that to subscribing on the hub.
    void chain_published(const fincept::services::options::OptionChain& chain);
    void chain_failed(const QString& topic, const QString& error);

  private:
    OptionChainService();
    OptionChainService(const OptionChainService&) = delete;
    OptionChainService& operator=(const OptionChainService&) = delete;

    /// Decompose a topic of form `option:chain:<broker>:<underlying>:<expiry>`
    /// into its three keys. Returns false when the topic doesn't parse.
    static bool parse_chain_topic(const QString& topic, QString& broker, QString& underlying, QString& expiry);

    /// Drive a single chain refresh — runs broker->get_quotes() on a worker
    /// thread, assembles rows, computes derived stats (PCR, max pain, ATM),
    /// then publishes the result on the hub from the UI thread.
    void refresh_chain(const QString& broker_id, const QString& underlying, const QString& expiry);

    /// Databento-specific chain refresh via databento_fno_chain.py.
    void refresh_chain_databento(const QString& underlying, const QString& expiry);

    /// Fyers-specific chain refresh via /data/options-chain-v3 endpoint: the whole
    /// chain with its open interest in a single REST call.
    void refresh_chain_fyers(const QString& broker_id, const QString& underlying, const QString& expiry);

    /// The at-the-money call and put of the next expiries in one request, for `option:term:*`.
    void refresh_term(const QString& topic, const QString& broker_id, const QString& underlying);

    /// Hardcoded list of popular US equity option underlyings.
    static QStringList databento_underlyings();

    /// Ends a refresh that got no chain: the reason goes to the topic and to signal
    /// consumers.
    void fail_chain(const QString& topic, const QString& reason);

    /// Completes a fetched snapshot (see the file header) and publishes it; starts or
    /// updates its live feed. `fetch_ms` = how long the source took to answer.
    void adopt_snapshot(OptionChain chain, const QString& topic, qint64 fetch_ms);

    /// ATM, PCR, max pain, IV and Greeks from the chain's own quotes, spot and time.
    void price_chain(OptionChain& chain);

    /// Publishes a completed chain with everything derived from it, keeps it as
    /// last_chain() and tells signal consumers. The hub asks for the next snapshot
    /// after `ttl`.
    void publish_chain(const OptionChain& chain, const QString& topic, std::chrono::milliseconds ttl);

    /// How long a snapshot stays good: 10 s in trading hours (longer after a slow fetch),
    /// until the next session outside them.
    std::chrono::milliseconds good_for(const QString& broker_id, qint64 fetch_ms) const;

    /// Closing open interest of the previous session per leg token, for the legs whose
    /// change the broker does not report. From the snapshots this terminal has stored;
    /// read once per session.
    QHash<qint64, qint64> previous_close_oi(const OptionChain& chain);

    /// Push per-leg `option:tick:<broker>:<token>` BrokerQuote snapshots
    /// for every CE/PE row with a non-zero token.
    void publish_per_leg_ticks(const OptionChain& chain);

    /// `option:atm_iv:<broker>:<underlying>` (decimal), and the day's value of this
    /// expiry for the IV percentile.
    void publish_atm_iv(const OptionChain& chain);

    // ── Live feed ──────────────────────────────────────────────────────────
    /// One chain with its streamed strikes and underlying.
    struct LiveFeed {
        struct Leg {
            int row = 0;
            bool is_call = false;
        };
        QString account_id;
        OptionChain chain;              ///< the last snapshot, patched by ticks
        QHash<QString, Leg> legs;       ///< streamed symbol, exactly as subscribed
        QHash<qint64, double> oi_bases; ///< per leg token (chain::oi_bases)
        QString spot_symbol;            ///< streamed symbol of the underlying
        double spot_previous_close = 0; ///< 0 = not known
        qint64 fetched_ms = 0;          ///< when the last snapshot arrived
        qint64 last_tick_ms = 0;
        qint64 last_spot_ms = 0;
        bool changed = false; ///< ticks since the last publish
    };

    /// Streams `chain` when its broker account has a live feed and the market is open;
    /// ends its feed otherwise. Called with every snapshot, and when pins change.
    void start_live_feed(const OptionChain& chain, const QString& topic, const QHash<qint64, double>& oi_bases);
    void stop_live_feed(const QString& topic);
    /// A tick of one of the streamed symbols (any account, any consumer's symbol).
    void on_live_quote(const QString& account_id, const QString& symbol, const fincept::trading::BrokerQuote& quote);
    /// Publishes the feeds that changed, recomputed from their current quotes and spot.
    void publish_live_feeds();

    /// Risk-free rate from settings (`fno.risk_free_rate`), default 0.067
    /// (RBI 91-day T-bill ballpark). Cached after first read.
    double risk_free_rate();

    fincept::services::options::OptionChain last_chain_;
    QString focus_topic_; ///< see set_focus_topic()
    bool hub_registered_ = false;
    /// Extra symbols pinned per topic (e.g. by FnoDataBridge for algo legs): streamed
    /// with the strikes around the money.
    QHash<QString, QStringList> pinned_contracts_;
    /// In-flight guard per topic to avoid duplicate refresh fan-out when the
    /// hub scheduler races with a manual request.
    QHash<QString, bool> in_flight_;
    /// Last time (epoch ms) the ATM IV was written to the history, per chain topic: the
    /// write is a synchronous SQLite upsert on the UI thread, the value is a daily one.
    QHash<QString, qint64> iv_persist_ms_;
    /// Closing open interest of the session before `oi_close_session_`, per leg token;
    /// 0 = looked up, none stored.
    QHash<qint64, qint64> oi_close_;
    QDate oi_close_session_;
    /// Cached risk-free rate; populated on first refresh.
    double risk_free_rate_ = 0.0;
    bool risk_free_rate_loaded_ = false;
    /// Databento expiries per underlying, as listed on `databento_expiry_day_`: one expires
    /// and others are added every day.
    QHash<QString, QStringList> databento_expiry_cache_;
    QDate databento_expiry_day_;

    QHash<QString, LiveFeed> feeds_; ///< by chain topic
    QTimer live_timer_;              ///< publish_live_feeds(); runs while there are feeds
};

} // namespace fincept::services::options
