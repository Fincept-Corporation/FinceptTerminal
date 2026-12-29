#pragma once
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentResolve.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace fincept::trading {

/// InstrumentService — downloads, parses, caches, and looks up broker instruments.
///
/// Usage:
///   // While an account is connected (async, non-blocking):
///   InstrumentService::instance().keep_current("zerodha", creds);
///
///   // Anywhere else (instant, in-memory):
///   auto token = InstrumentService::instance().instrument_token("RELIANCE", "NSE", "zerodha");
///   auto sym   = InstrumentService::instance().to_brsymbol("NIFTY28MAR24FUT", "NFO", "zerodha");
///
/// Thread safety: refresh() runs on a QtConcurrent worker thread and posts results
/// back to the UI thread via QMetaObject::invokeMethod. Each broker's cache is an
/// immutable snapshot (maps + search index) built OFF the UI thread and swapped
/// in under mutex_ in O(1); mutex_ guards only the broker → snapshot map and
/// refreshing_. Lookups and searches copy the snapshot pointer and read it with
/// no lock held, so a 100k-row rebuild never blocks a lookup.
class InstrumentService : public QObject {
    Q_OBJECT
  public:
    static InstrumentService& instance();

    // ── Loading (async) ───────────────────────────────────────────────────────

    /// Make this broker's current list available: loads the stored one, and downloads a new
    /// one when that is missing or older than this morning's (InstrumentListAge.h). The
    /// stored list keeps answering until the new one replaces it. A broker without a list of
    /// its own is left alone. GUI thread, non-blocking.
    void refresh(const QString& broker_id, const BrokerCredentials& creds);

    /// The same for a caller that repeats it, such as a running account stream: does nothing
    /// within a quarter of an hour of the last download, successful or not.
    void keep_current(const QString& broker_id, const BrokerCredentials& creds);

    /// Load instruments from DB on a worker thread. Non-blocking.
    /// On completion, invokes callback(count) on the UI thread.
    /// If broker already loaded, callback fires immediately with cached count.
    void load_from_db_async(const QString& broker_id, std::function<void(int)> callback = nullptr);

    /// Synchronous DB load safe to call from a QtConcurrent worker thread.
    /// Opens a private named QSqlDatabase connection (does NOT touch the shared
    /// main-thread connection). Blocks until the cache is built. No-op if loaded.
    void load_from_db_worker(const QString& broker_id);

    // ── Lookups (synchronous, in-memory) ─────────────────────────────────────

    /// symbol + exchange → numeric instrument_token  (for get_history)
    std::optional<qint64> instrument_token(const QString& symbol, const QString& exchange,
                                           const QString& broker_id) const;

    /// symbol + exchange → brsymbol  (for order placement)
    std::optional<QString> to_brsymbol(const QString& symbol, const QString& exchange, const QString& broker_id) const;

    /// brsymbol + brexchange → normalised symbol  (for parsing order responses)
    std::optional<QString> from_brsymbol(const QString& brsymbol, const QString& brexchange,
                                         const QString& broker_id) const;

    /// The same in any broker's list that is loaded, first of all in one that says how much an
    /// order may hold (Instrument::freeze_quantity): the exchange's limit is the same for every broker.
    std::optional<Instrument> find_in_any_list(const QString& symbol, const QString& exchange) const;

    /// Full instrument lookup by symbol + exchange
    std::optional<Instrument> find(const QString& symbol, const QString& exchange, const QString& broker_id) const;

    /// The listing a caller means by `symbol`, in any spelling the app uses: the
    /// normalised symbol or the broker's own, with or without an exchange prefix
    /// ("NFO:NIFTY24MAR22000CE", "RELIANCE-EQ", "NSE:RELIANCE:2885"). A prefix wins over
    /// `exchange_hint`; without either, NSE comes before BSE and derivatives / commodities
    /// are found on their own segments. Rules: InstrumentResolve.h.
    std::optional<Instrument> resolve(const QString& symbol, const QString& broker_id,
                                      const QString& exchange_hint = {}) const;

    /// The listing with this numeric token on `exchange`. A token alone is not enough:
    /// exchanges number their contracts independently of each other.
    std::optional<Instrument> find_by_token(qint64 instrument_token, const QString& exchange,
                                            const QString& broker_id) const;

    // ── Search (for symbol picker UI) ────────────────────────────────────────
    QVector<Instrument> search(const QString& query, const QString& exchange, const QString& broker_id,
                               int limit = 50) const;

    /// Unified cross-broker search. Returns one row per (broker, instrument)
    /// across all `broker_ids` (empty = every broker in the catalog), with the
    /// first broker in the list sorted first. Used by the watchlist when more
    /// than one broker is connected. Each row carries its own broker_id +
    /// brsymbol + token, so selection routes to that broker.
    QVector<Instrument> search_all(const QString& query, const QString& exchange, const QStringList& broker_ids,
                                   int limit = 50) const;

    // ── F&O / Options chain helpers ──────────────────────────────────────────
    //
    // All three read the in-memory cache; empty results when it is not loaded —
    // callers should check is_loaded(broker_id).

    /// All option-bearing underlyings on a given exchange (default NFO).
    /// Distinct `name` field across CE/PE/FUT entries — typically yields
    /// {"NIFTY", "BANKNIFTY", "FINNIFTY", "MIDCPNIFTY", ...stock symbols...}.
    QStringList list_underlyings(const QString& broker_id, const QString& exchange = "NFO") const;

    /// Distinct expiries (display format "DD-MMM-YY") for a given underlying,
    /// sorted ascending by date.
    QStringList list_expiries(const QString& broker_id, const QString& underlying,
                              const QString& exchange = "NFO") const;

    /// All CE+PE+FUT instruments matching (underlying, expiry). Strikes
    /// returned in ascending order. FUT entries (strike==0) are included
    /// last; chain assembly callers should filter by `instrument_type`.
    QVector<Instrument> find_options_for_underlying(const QString& broker_id, const QString& underlying,
                                                    const QString& expiry, const QString& exchange = "NFO") const;

    /// How many instruments are cached for this broker.
    int cached_count(const QString& broker_id) const;

    /// Whether instruments are loaded for this broker.
    bool is_loaded(const QString& broker_id) const;

    /// Whether this broker has an instrument list at all (the Indian ones do; Alpaca, IBKR, …
    /// name their instruments by ticker and never load one).
    bool has_list(const QString& broker_id) const;

  signals:
    /// This broker's instruments are in memory (first load or a newer list): symbols
    /// that could not be resolved before may resolve now. Emitted on whichever thread
    /// installed the list.
    void cache_ready(const QString& broker_id);
    /// A downloaded list is stored and in memory.
    void refresh_done(const QString& broker_id, int count);
    /// The download failed and there is no older list to go on with.
    void refresh_failed(const QString& broker_id, const QString& error);

  private:
    explicit InstrumentService(QObject* parent = nullptr) : QObject(parent) {}

    // One broker's instruments. Immutable once built (shared as
    // shared_ptr<const Cache>), never copied: everything else points into `rows`.
    struct Cache {
        Cache() = default;
        Cache(const Cache&) = delete;
        Cache& operator=(const Cache&) = delete;

        std::vector<Instrument> rows;  // by (instrument_token, exchange), each pair once
        InstrumentsByName by_symbol;   // (symbol, exchange)
        InstrumentsByName by_brsymbol; // (BRSYMBOL, BREXCHANGE)

        // ── Search index over `rows` (see search_all) ──
        // Per result type rank (EQ, INDEX, FUT, other): row indices sorted by
        // (symbol, index) — search_all's result order within a rank, so a symbol
        // prefix is one binary-searched range.
        std::array<std::vector<int>, 4> search_buckets;
        // Rows whose symbol is not plain upper-case ASCII. A case-insensitive
        // prefix match can sit outside the binary-searched range for these, so
        // they are checked one by one (normally none — parsers upper-case symbols).
        std::array<std::vector<int>, 4> search_irregular;
        // Per row: bit set of case-folded ASCII characters present in symbol,
        // brsymbol and name — rejects most rows before any substring scan.
        std::vector<quint64> search_masks;
    };
    using CachePtr = std::shared_ptr<const Cache>;
    using LoadCallbacks = std::vector<std::function<void(int)>>;

    QMap<QString, CachePtr> caches_;        // keyed by broker_id; present = loaded
    QSet<QString> refreshing_;              // brokers whose list is being downloaded
    QHash<QString, QDateTime> tried_at_;    // when a download was last started, UTC
    QHash<QString, LoadCallbacks> loading_; // brokers being read from the DB, and who waits
    mutable QMutex mutex_;                  // guards the four above

    /// Download a new list, swap it in and store it, off the GUI thread.
    void start_download(const QString& broker_id, const BrokerCredentials& creds);
    /// Fetch and parse it, on a worker. Returns why there is no `snapshot`, or an empty string.
    QString download_list(const QString& broker_id, const BrokerCredentials& creds, CachePtr& snapshot);
    /// Build a broker snapshot (maps + search index). Pure — call it OFF the UI
    /// thread; ~100k+ rows take a noticeable fraction of a second.
    static CachePtr build_cache_snapshot(QVector<Instrument> instruments);
    /// Swap a prebuilt snapshot in. O(1) under mutex_. A stored list never replaces one that
    /// is already loaded: a download may have finished first.
    void install_cache(const QString& broker_id, CachePtr cache, bool downloaded);
    /// The broker's current snapshot, or null when it is not loaded.
    CachePtr cache_for(const QString& broker_id) const;
    /// Append up to `k` of this snapshot's search hits, in search_all's order.
    static void search_cache(const Cache& cache, const QString& q, const QString& exch, int k,
                             QVector<Instrument>& out);
};

} // namespace fincept::trading
