#pragma once
// ScreenerService — equity screens over the Yahoo Finance screener (scripts/screener_data.py).
//
// One-shot runs (RUN / pick a screen), so this is a plain service rather than a DataHub producer
// (CLAUDE.md D2 exception): each run has its own inputs, a single consumer and no cadence of its own.
// ScreenWatchService runs the saved screens the user watches on a schedule, through this service.
// What it adds over calling the script directly:
//   * identical queries within kCacheTtlMs are answered from memory, and identical in-flight
//     runs are shared (one Python process, many listeners);
//   * the last result per query is kept after it expires, so a failed refresh can fall back to
//     last-known-good data (P11);
//   * the field catalogue (`fields`) is loaded once per session;
//   * saved screens (SettingsRepository JSON) and watchlist hand-off live here, not in the screen.

#include "core/result/Result.h"
#include "services/screener/ScreenerTypes.h"
#include "storage/repositories/WatchlistRepository.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMetaType>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

class ScreenerService : public QObject {
    Q_OBJECT
  public:
    /// Identical queries inside this window are served from memory.
    static constexpr int kCacheTtlMs = 60'000;

    static ScreenerService& instance();

    /// Run `q`. A result for the identical query younger than kCacheTtlMs is re-emitted (queued,
    /// so callers always see the same asynchronous shape) unless `force`. An identical run already
    /// in flight is shared. Returns the query's cache key, which results_ready / run_failed carry.
    ///
    /// `force` asks the source again: neither this service nor the script answers from what it kept
    /// before `since` (default: now), also when a run under way ends with such an answer. The pages
    /// of one run pass the moment it began, so that none is cut from an older answer.
    QString run(const ScreenerQuery& q, bool force = false, const QDateTime& since = {});

    /// Most recent result for `key` — fresh or expired (last-known-good) — or nullptr.
    const ScreenerResult* last_result(const QString& key) const;

    /// Load the field catalogue (`screener_data.py fields`). No-op when loaded or loading.
    void load_catalog();
    bool has_catalog() const { return !catalog_.isEmpty(); }
    bool catalog_loading() const { return catalog_loading_; }
    const QJsonObject& catalog() const { return catalog_; }

    // ── Saved screens (SettingsRepository key "screener.saved_screens") ────────────────────
    Result<QVector<SavedScreen>> saved_screens() const;
    /// Insert or overwrite (case-insensitive name match). Refuses to write when the existing list
    /// cannot be read, so a transient DB error never wipes the user's saved screens.
    Result<void> save_screen(const QString& name, const ScreenerQuery& q);
    Result<void> delete_screen(const QString& name);

    // ── Watchlist hand-off ──────────────────────────────────────────────────────────────────
    struct WatchlistAddReport {
        int added = 0;
        int already_present = 0;
        int failed = 0;
    };
    Result<QVector<Watchlist>> watchlists() const;
    Result<Watchlist> create_watchlist(const QString& name);
    /// Add (symbol, name) pairs, skipping symbols already on the list. Publishes one
    /// `watchlist.updated` event when anything was added.
    Result<WatchlistAddReport> add_to_watchlist(const QString& watchlist_id,
                                                const QVector<QPair<QString, QString>>& symbols_and_names);

  signals:
    void results_ready(const fincept::services::ScreenerResult& result);
    void run_failed(const QString& key, const QString& error);
    void catalog_ready();
    void catalog_failed(const QString& error);
    void saved_screens_changed();

  private:
    ScreenerService() = default;
    Q_DISABLE_COPY(ScreenerService)

    void store(const ScreenerResult& r);
    static Result<QVector<SavedScreen>> parse_saved(const QString& json);
    Result<void> write_saved(const QVector<SavedScreen>& screens);

    QHash<QString, ScreenerResult> cache_;
    QStringList cache_order_; ///< LRU, most recent last
    /// Runs under way -> the latest moment a listener wants the answer to be from (epoch seconds),
    /// 0 = what is kept will do.
    QHash<QString, qint64> inflight_;
    QJsonObject catalog_;
    bool catalog_loading_ = false;
};

} // namespace fincept::services

Q_DECLARE_METATYPE(fincept::services::ScreenerResult)
