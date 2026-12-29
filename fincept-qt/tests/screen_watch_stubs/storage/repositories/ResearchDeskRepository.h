#pragma once
// TEST STUB for tst_screen_watch_service: the watched screens' table in memory.

#include "core/result/Result.h"

#include <QHash>
#include <QString>
#include <QVector>

namespace fincept {

struct ScreenWatchRow {
    QString name;
    QString mode = QStringLiteral("off");
    int every_hours = 0;
    QString query_key;
    QString matches_json = QStringLiteral("[]");
    qint64 matches_at = 0;
    QString seen_json = QStringLiteral("[]");
    qint64 seen_at = 0;
    qint64 last_run_at = 0;
    QString last_error;
};

class ResearchDeskRepository {
  public:
    static ResearchDeskRepository& instance() {
        static ResearchDeskRepository r;
        return r;
    }
    Result<QVector<ScreenWatchRow>> screen_watches() const {
        return Result<QVector<ScreenWatchRow>>::ok(QVector<ScreenWatchRow>(table.cbegin(), table.cend()));
    }
    Result<void> save_screen_watch(const ScreenWatchRow& row) {
        table.insert(row.name, row);
        return Result<void>::ok();
    }
    Result<void> remove_screen_watch(const QString& name) {
        table.remove(name);
        return Result<void>::ok();
    }

    QHash<QString, ScreenWatchRow> table;
};

} // namespace fincept
