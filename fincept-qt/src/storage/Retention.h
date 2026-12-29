#pragma once
// Retention — how long the records stay that the terminal writes by itself. Never touched: what the user
// made, and what is still shown and cannot be had again (an arena's decisions, orders and results, the
// history of a portfolio, a strategy's equity).
//
// Works in small steps: nobody waits long for the write lock. StorageManager calls it from a worker thread.

#include <QString>
#include <QVector>

#include <functional>

namespace fincept {

class Database;

class Retention {
  public:
    static constexpr int kWorkflowLogDays = 90; ///< workflow_audit_log: one row per node that ran
    static constexpr int kArenaTextDays = 30;   ///< what the arena's models were asked and answered, word for word
    static constexpr int kArenaEventDays = 90;  ///< its activity log
    static constexpr int kSecurityDays = 365;   ///< locks and PIN entries, except the newest kSecurityRows
    static constexpr int kSecurityRows = 1000;
    static constexpr int kOrderTimingDays = 365;   ///< order_latency (LatencyTracker drops its data rows earlier)
    static constexpr int kIvHistoryDays = 3 * 365; ///< iv_history_expiry; the F&O tab compares with one year

    struct Removed {
        QString what;
        int rows = 0;
    };
    /// Removes what is over its time at `now_ms`. Uses the calling thread's connection. `stop` is asked
    /// between the steps; what is left comes next time.
    QVector<Removed> sweep(Database& db, qint64 now_ms, const std::function<bool()>& stop);

  private:
    int arena_texts(Database& db, qint64 before_ms, const std::function<bool()>& stop);

    /// Rows are stored in the order of time: up to this one the arena's texts are gone.
    qint64 arena_row_ = 0;
};

} // namespace fincept
