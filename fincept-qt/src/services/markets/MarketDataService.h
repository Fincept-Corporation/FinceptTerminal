#pragma once
#include "core/result/Result.h"
#include "datahub/Producer.h"
#include "services/markets/BarsFetchQueue.h"
#include "services/markets/MarketDataTypes.h" // QuoteData, InfoData, HistoryPoint, TickerDef, ...

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVector>

#include <functional>

namespace fincept::core::market {
struct MarketProfile;
}

namespace fincept::services {

class MarketFallback;

/// Fetches market data via Python/yfinance and produces the `market:*` DataHub
/// topics:
///
///   market:quote:<SYM>                       QuoteData                 TTL 30 s *
///   market:sparkline:<SYM>                   QVector<double> (5d, 1h)  TTL 10 min *
///   market:history:<SYM>:<period>:<interval> QVector<HistoryPoint>     TTL 30 min * (intraday: ~1 bar)
///   market:info:<SYM>                        InfoData                  TTL 4 h
///
/// * while the symbol's venue trades. Each value is published with a TTL from
///   the venue's session (core/market/MarketSessions): a quote is fresh for 60 s
///   in pre / post market and, once the session and a delayed feed's catch-up
///   are over, until the venue's next session change (at most 12 h); daily bars
///   and sparklines of a closed venue until it reopens. So nothing is polled
///   for a closed market. Yahoo reporting the session as REGULAR always wins.
///   Saved data served because Yahoo could not be asked is the exception: a
///   quote (QuoteData::stale) is asked for again after 60 s, bars after 5 min,
///   whatever the venue's clock says.
///
/// Also publishes its request counters on the push-only topic
/// "diag:market_data" (QVariantMap) and logs a traffic summary every 10 min.
///
/// Everything but fundamentals runs on the persistent yfinance daemon, which
/// answers one request at a time. The quotes of a refresh are one `batch_all`
/// request of their own; sparklines (20 symbols) and histories (one each) follow
/// in small ones, one after the other (BarsFetchQueue), so a slow chart holds
/// back neither the prices nor the other charts, and every answer is published
/// as it arrives. Info topics are fetched by a separate `batch_info` subprocess
/// (up to kInfoBatchMax symbols each), away from the daemon.
///
/// Threads: everything here runs on the GUI thread, the hub's; Python replies
/// are decoded elsewhere but delivered on it. Only the quote cache is written on
/// the thread pool.
///
/// Also: fetch_quotes() batching (100 ms window) + quote cache for one-shot reads.
///
/// Where Yahoo has no price, or only a saved one, a connected broker or a data provider
/// the user has a key for stands in (MarketFallback.h): quotes then name it in
/// QuoteData::source, price histories through series_source().
class MarketDataService : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    using QuoteCallback = std::function<void(bool, QVector<QuoteData>)>;

    static MarketDataService& instance();

    /// DataHub topic of `symbol`'s quote: "market:quote:<SYM>" (value: QuoteData).
    static QString quote_topic(const QString& symbol);
    /// DataHub topic of `symbol`'s 5-day hourly close series:
    /// "market:sparkline:<SYM>" (value: QVector<double>).
    static QString sparkline_topic(const QString& symbol);
    /// DataHub topic of a price history: "market:history:<SYM>:<period>:<interval>"
    /// (value: QVector<HistoryPoint>), e.g. ("AAPL", "1mo", "1d"). Use these
    /// rather than assembling the strings by hand.
    static QString history_topic(const QString& symbol, const QString& period, const QString& interval);
    /// The daily history compute_performance() (MarketPerformance.h) is built
    /// for: "market:history:<SYM>:1y:1d". Every screen deriving performance
    /// should use this one so they share a single fetch per symbol.
    static QString performance_history_topic(const QString& symbol);
    /// DataHub topic of `symbol`'s fundamentals: "market:info:<SYM>" (value:
    /// InfoData; every numeric field NaN when Yahoo did not report it — see
    /// InfoData). Refreshed at most every few hours; fetched in batches.
    static QString info_topic(const QString& symbol);

    /// When `q` was actually fetched from Yahoo, epoch ms: its fetched_at, never
    /// later than `published_ms` (the hub's publish time, DataHub::last_publish_ms).
    /// A quote without a fetch time (older script) is as old as its publish. Use
    /// it — not the publish time alone — wherever a quote's age is shown or acted
    /// on: the Python layer serves cached quotes with their original fetch time.
    static qint64 quote_fetched_ms(const QuoteData& q, qint64 published_ms);
    /// True while the hub holds `symbol`'s quote inside its freshness window. The
    /// window follows the venue's session, so a closed market's quote stays
    /// current until the venue reopens however long ago it was published. A saved
    /// quote (QuoteData::stale) never is.
    static bool quote_is_current(const QString& symbol);
    /// The last quote there is of `symbol`, however old; price 0 when there is none.
    static QuoteData last_quote(const QString& symbol);

    /// Who the bars on a `market:history` topic are from, by name.
    QString series_source(const QString& topic) const;
    /// The sources that stand in for Yahoo, and how it stands with them.
    MarketFallback& fallback();
    /// Names of the signed-in brokers that can stand in for it now.
    static QStringList stand_in_brokers();

    /// Why no price could be refreshed the last time, for the user; empty while Yahoo answers.
    struct YahooState {
        QString problem;
        bool rate_limited = false;
        qint64 since_ms = 0;
    };
    const YahooState& yahoo_state() const { return yahoo_; }
    /// The prices somebody subscribes to now.
    struct PricesInUse {
        int count = 0;
        int old = 0;          ///< that could not be refreshed
        int elsewhere = 0;    ///< from a stand-in
        qint64 oldest_ms = 0; ///< when the oldest of the old ones was fetched
    };
    static PricesInUse prices_in_use();

    /// Register this service as a DataHub producer + install the default
    /// `market:*` policies. Idempotent — safe if called more than once.
    /// Called from main.cpp after `datahub::register_metatypes()`.
    void ensure_registered_with_hub();

    // ── fincept::datahub::Producer ────────────────────────────────────────
    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override;

    /// Fetch quotes — batched and cached. Callback receives filtered results for requested symbols.
    /// Phase 3+: prefer `DataHub::subscribe(this, "market:quote:<sym>", ...)` for streaming widgets.
    /// This callback API remains for one-shot reads (e.g. report builder snapshots).
    ///
    /// Symbols whose hub quote is still inside its freshness window or whose
    /// quote-cache row is are answered from there; only the rest are fetched,
    /// with every request made inside the same 100 ms sharing one call. When
    /// nothing has to be fetched the callback runs synchronously. A row may be a
    /// saved quote: check QuoteData::stale before acting on its price.
    ///
    /// A request that gets no quote at all (Python failed, Yahoo returned
    /// nothing, every symbol unknown) is a failure: the callback receives
    /// whatever is still fresh in the quote cache with ok = !empty, so
    /// "nothing" is reported as `cb(false, {})`, never as an empty success.
    void fetch_quotes(const QStringList& symbols, QuoteCallback cb);

    /// Why the fetch for the fetch_quotes() request whose callback is running
    /// returned no quote for any of its symbols (user-readable, e.g. "Yahoo
    /// Finance is rate limiting requests ..."). Also set when that callback
    /// is then served from the quote cache; empty when the fetch returned
    /// quotes for it. Only meaningful inside a QuoteCallback — the value
    /// changes as the next callback is invoked.
    const QString& last_fetch_error() const { return last_fetch_error_; }

    /// Fetch full company info (P/E, 52W range, market cap, ratios, etc.) for one
    /// symbol — two Python calls per use, original InfoData fields 0 when
    /// unknown. For lists (and anything new) subscribe to info_topic() instead.
    using InfoCallback = std::function<void(bool, InfoData)>;
    void fetch_info(const QString& symbol, InfoCallback cb);

    /// Resolve human-readable display names (e.g. "^GSPC" → "S&P 500",
    /// "GC=F" → "Gold") for cryptic tickers so market tables can show names
    /// instead of raw symbols. Names come from yfinance (longName/shortName).
    ///
    /// Names are static, so they are cached to disk: the callback fires once
    /// immediately with whatever is already cached for `symbols`, and — if any
    /// were missing — again after a single `quote_names` Python call resolves
    /// and persists them. The network hit is paid once per symbol, never on
    /// the quote-refresh path.
    using NamesCallback = std::function<void(const QHash<QString, QString>&)>;
    void resolve_names(const QStringList& symbols, NamesCallback cb);

    /// Currency-symbol prefix for a symbol's price (e.g. "AAPL" → "$",
    /// "RELIANCE.NS" → "₹"), or an empty string when unknown or not meaningful
    /// (forex pairs, index levels/yields). Minor-unit listings get their code,
    /// not the major symbol ("VOD.L" → "GBp ", "NPN.JO" → "ZAc "). Resolved
    /// alongside display names by `resolve_names` (and from published quotes
    /// that carry a currency) and read from the same disk-backed cache, so this
    /// is a cheap synchronous lookup.
    QString currency_prefix(const QString& symbol);

    /// The built-in Markets panels of a region; without one, of the user's.
    static QVector<MarketCategory> default_global_markets(const core::market::MarketProfile* region = nullptr);
    static QVector<RegionalMarket> default_regional_markets(const core::market::MarketProfile* region = nullptr);

    /// Default symbol lists for dashboard widgets
    static QStringList indices_symbols();
    static QStringList forex_symbols();
    static QStringList crypto_symbols();
    static QStringList commodity_symbols();
    static QStringList mover_symbols();
    static QStringList global_snapshot_symbols();

  signals:
    void yahoo_state_changed();

  private:
    MarketDataService();
    void flush_batch();

    /// Internal: publish the per-symbol result to the hub and clear
    /// in_flight for the matching topic. Called from inside `flush_batch`.
    /// Also teaches currency_prefix() the symbol's currency (see remember_quote_currency).
    void publish_quote_to_hub(const QuoteData& q);
    /// A quote that says its currency (and is not FX / an index, matching what
    /// quote_names records) fills the in-memory currency cache, so
    /// currency_prefix() knows it before / without a quote_names call.
    void remember_quote_currency(const QuoteData& q);
    /// `market:info:*` refresh: one `batch_info` subprocess per kInfoBatchMax
    /// symbols, chunks run one after another (a rate-limited chunk fails the
    /// rest without fetching); every topic ends in publish() or publish_error().
    void refresh_info(const QStringList& symbols);
    /// `market:quote:*` refresh: one daemon request for all of them.
    void refresh_quotes(const QStringList& symbols);
    /// Send the next waiting chart request, unless one is out: its reply calls
    /// this again.
    void fetch_next_bars();
    /// Read one reply; every topic the request was for ends in publish() or
    /// publish_error().
    void on_sparklines_reply(const QStringList& symbols, const QJsonObject& root);
    void on_history_reply(const BarsHistory& request, const QJsonObject& root);
    /// Log a daemon request's outcome as state changes. `what` ("quotes",
    /// "sparklines", "history") keeps the three apart; `failure` is what the
    /// subscribers are told, empty when it was answered.
    void note_daemon_request(const QString& what, const QString& failure, const QString& raw_error, bool rate_limited,
                             qint64 elapsed_ms);
    void note_yahoo(const QString& problem, bool rate_limited);
    YahooState yahoo_;
    /// Daily and longer bars keep the `market:history:*` policy TTL; an intraday
    /// series is published with a TTL of about one bar (60 s – 15 min). `saved`:
    /// old bars Yahoo could not refresh, tried again within 5 min.
    void publish_history_to_hub(const QString& symbol, const QString& period, const QString& interval,
                                const QVector<HistoryPoint>& points, bool saved);
    void publish_sparkline_to_hub(const QString& symbol, const QVector<double>& points, bool saved);

    // ── Where Yahoo has nothing better (MarketDataService_Fallback.cpp) ──
    /// Publish Yahoo's quote, unless a stand-in's price on screen is the better one. False when `q`
    /// is a saved quote: a newer price is worth looking for.
    bool publish_yahoo_quote(const QuoteData& q);
    /// Ask the other sources for a price of each symbol and publish what they have. `nobody` is
    /// called for the symbols nobody has a better price of, unless a stand-in's earlier price is
    /// there to be kept; `settled` once for every symbol, whatever came of it.
    using NobodyHas = std::function<void(const QString& symbol)>;
    void look_elsewhere(const QStringList& symbols, const NobodyHas& nobody, const std::function<void()>& settled = {});
    /// The same for a chart, and for the small chart of a table row. Bars that end before `after`
    /// (epoch seconds) are no better than the saved ones on screen.
    void look_elsewhere_for_bars(const BarsHistory& request, qint64 after, const std::function<void()>& nobody);
    void look_elsewhere_for_sparkline(const QString& symbol, const std::function<void()>& nobody);
    static void cache_quote(const QuoteData& q);
    MarketFallback* fallback_ = nullptr;
    QTimer* yahoo_again_timer_ = nullptr;   ///< asks Yahoo for the symbols a broker feeds meanwhile
    QHash<QString, QString> series_source_; ///< by topic; none = Yahoo Finance

    // ── Display-name cache (symbol → human-readable name) ──
    // Persisted to SettingsRepository so resolution survives restarts and the
    // per-symbol yfinance .info cost is paid at most once.
    void load_name_cache();
    void persist_name_cache();
    QHash<QString, QString> name_cache_;
    QHash<QString, QString> currency_cache_; // symbol → ISO currency code (e.g. "USD")
    bool name_cache_loaded_ = false;

    // Name resolution is coalesced: every resolve_names() call inside a short
    // window shares ONE quote_names subprocess. Without this the Markets screen
    // (one call per panel) spawned ~17 processes at once, filled every
    // PythonRunner slot for half a minute and starved other Python work.
    void flush_name_requests();
    struct NameWaiter {
        QStringList symbols;
        NamesCallback cb;
    };
    QVector<NameWaiter> name_waiters_;
    QSet<QString> names_queued_;    // waiting for the next flush
    QSet<QString> names_inflight_;  // inside a running quote_names call
    QSet<QString> names_attempted_; // asked once this session — unresolvable ones are not retried
    bool names_flush_scheduled_ = false;

    // ── Batching ──
    struct PendingRequest {
        QStringList fetch;         ///< symbols not answered from the hub / quote cache
        QVector<QuoteData> served; ///< answered before the batch, handed back with the fetched ones
        QuoteCallback cb;
    };
    QVector<PendingRequest> pending_;
    bool batch_scheduled_ = false;
    QString last_fetch_error_; ///< see last_fetch_error()

    bool hub_registered_ = false;
    BarsFetchQueue bars_queue_; ///< sparklines and histories waiting for the daemon
    /// Last failure per kind of request (see note_daemon_request) — logged at
    /// WARN only when it changes, so a persistent outage doesn't log on every retry.
    QHash<QString, QString> last_refresh_failure_;

    // ── Caching — delegated to CacheManager ──
    static constexpr int kQuoteCacheTtlSec = 30;

    /// Symbols per batch_info subprocess. Each symbol is ~3 Yahoo requests
    /// (Ticker.info), run 6 at a time inside the script: ~0.15 s per symbol.
    static constexpr int kInfoBatchMax = 50;

    // ── Yahoo traffic accounting (GUI thread, like every reply callback) ──
    // What this service asked Python for, and what it answered without asking.
    // report_traffic() publishes the totals on "diag:market_data" and, every
    // 10 minutes in which something happened, logs one INFO line with the
    // window's figures plus the daemon's own yahoo_stats.
    struct Traffic {
        quint64 batch_all_calls = 0;    ///< batch_all calls (quote / sparkline / history refresh)
        quint64 quote_symbols = 0;      ///< quote symbols requested (batch_all + batch_quotes)
        quint64 batch_quotes_calls = 0; ///< fetch_quotes() batches
        quint64 info_chunks = 0;        ///< batch_info subprocesses
        quint64 quote_names_calls = 0;  ///< quote_names subprocesses
        quint64 served_memory = 0;      ///< fetch_quotes() symbols answered from the hub / quote cache
        quint64 merged = 0;             ///< fetch_quotes() requests that rode on another's batch
        quint64 rate_limited = 0;       ///< replies that reported Yahoo rate limiting
        quint64 hidden_skips = 0;       ///< DataHub::hidden_skip_count(), as of the last report
    };
    Traffic traffic_;          ///< since start
    Traffic traffic_reported_; ///< traffic_ as of the last report
    QTimer* traffic_timer_ = nullptr;
    void report_traffic();
    /// The summary line: the window's counters plus, when the daemon answered,
    /// its yahoo_stats (`py`; nullptr = not asked / no answer).
    static QString traffic_line(const Traffic& window, const QJsonObject* py);
};

} // namespace fincept::services
