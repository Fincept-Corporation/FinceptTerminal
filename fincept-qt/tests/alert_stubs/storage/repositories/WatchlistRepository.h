#pragma once
// TEST STUB for tst_watchlist_alert_service: the alerts table in memory. Every write that
// matters is appended to test_log(), which the notification stubs share, so a test sees the order.

#include "core/result/Result.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept {

inline QStringList& test_log() {
    static QStringList log;
    return log;
}

struct WatchlistAlert {
    qint64 id = 0;
    QString symbol;
    QString watchlist_id;
    QString kind;
    double threshold = 0;
    int ma_period = 0;
    bool enabled = true;
    bool repeat = false;
    QString note;
    QString last_triggered_at;
    int trigger_count = 0;
    QString created_at;
};

class WatchlistRepository {
  public:
    static WatchlistRepository& instance() {
        static WatchlistRepository r;
        return r;
    }

    QVector<WatchlistAlert> rows;

    bool has_alerts_table() { return true; }
    Result<QVector<WatchlistAlert>> list_alerts() { return Result<QVector<WatchlistAlert>>::ok(rows); }
    Result<qint64> save_alert(const WatchlistAlert& a) {
        for (auto& row : rows) {
            if (row.id == a.id && a.id != 0) {
                row = a;
                return Result<qint64>::ok(a.id);
            }
        }
        rows.append(a);
        rows.last().id = ++last_id_;
        return Result<qint64>::ok(last_id_);
    }
    Result<void> remove_alert(qint64 id) {
        rows.removeIf([id](const WatchlistAlert& a) { return a.id == id; });
        return Result<void>::ok();
    }
    Result<void> mark_alert_triggered(qint64 id, const QString& when, bool disable) {
        test_log() << QStringLiteral("mark %1%2").arg(id).arg(disable ? QStringLiteral(" off") : QString());
        for (auto& row : rows) {
            if (row.id != id)
                continue;
            row.last_triggered_at = when;
            ++row.trigger_count;
            row.enabled = row.enabled && !disable;
        }
        return Result<void>::ok();
    }

  private:
    qint64 last_id_ = 100;
};

} // namespace fincept
