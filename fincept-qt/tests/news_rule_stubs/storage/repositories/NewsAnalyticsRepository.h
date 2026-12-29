#pragma once
// TEST STUB for tst_news_rule_service: the saved searches table in memory. The service writes
// from workers, the test reads once they are done.

#include "core/result/Result.h"

#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QVector>

namespace fincept {

struct NewsSavedSearchRow {
    QString id;
    QString name;
    QString state_json;
    QString alert_json;
    qint64 created_at = 0;
    qint64 updated_at = 0;
};

class NewsAnalyticsRepository {
  public:
    static NewsAnalyticsRepository& instance() {
        static NewsAnalyticsRepository r;
        return r;
    }

    Result<QVector<NewsSavedSearchRow>> list_saved_searches() const {
        QMutexLocker lock(&mutex_);
        return Result<QVector<NewsSavedSearchRow>>::ok(rows);
    }
    Result<void> save_saved_search(const NewsSavedSearchRow& row) {
        QMutexLocker lock(&mutex_);
        rows.removeIf([&row](const NewsSavedSearchRow& r) { return r.id == row.id; });
        rows.append(row);
        return Result<void>::ok();
    }
    Result<void> remove_saved_search(const QString& id) {
        QMutexLocker lock(&mutex_);
        rows.removeIf([&id](const NewsSavedSearchRow& r) { return r.id == id; });
        return Result<void>::ok();
    }

    QVector<NewsSavedSearchRow> rows;

  private:
    mutable QMutex mutex_;
};

} // namespace fincept
