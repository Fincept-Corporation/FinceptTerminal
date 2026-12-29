#pragma once
// TEST STUB for tst_screen_watch_service: remembers what it is asked to run; the test answers.

#include "core/result/Result.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

struct ScreenerQuery {
    QString predefined_id;
    QJsonObject criteria;
    QString sort_field;
    bool sort_asc = false;
    int count = 100;
    int offset = 0;

    QString cache_key() const {
        return QStringLiteral("%1|%2|%3|%4|%5")
            .arg(predefined_id, QString::fromUtf8(QJsonDocument(criteria).toJson(QJsonDocument::Compact)), sort_field)
            .arg(count)
            .arg(offset);
    }
};

struct ScreenerRow {
    QString symbol;
    QString name;
};

struct ScreenerResult {
    QString key;
    int total = 0;
    QVector<ScreenerRow> rows;
    bool complete = true;
    bool stale = false;
    QStringList warnings;
};

struct SavedScreen {
    QString name;
    ScreenerQuery query;
};

class ScreenerService : public QObject {
    Q_OBJECT
  public:
    static ScreenerService& instance() {
        static ScreenerService s;
        return s;
    }
    QString run(const ScreenerQuery& q, bool force = false, const QDateTime& since = {}) {
        asked.append(q);
        asked_since.append(since);
        all_forced = all_forced && force;
        return q.cache_key();
    }
    Result<QVector<SavedScreen>> saved_screens() const { return Result<QVector<SavedScreen>>::ok(saved); }

    void answer(ScreenerResult r) {
        r.key = asked.last().cache_key();
        emit results_ready(r);
    }
    void fail(const QString& error) { emit run_failed(asked.last().cache_key(), error); }
    void set_saved(const QVector<SavedScreen>& screens) {
        saved = screens;
        emit saved_screens_changed();
    }

    QVector<ScreenerQuery> asked;
    QVector<QDateTime> asked_since;
    bool all_forced = true;
    QVector<SavedScreen> saved;

  signals:
    void results_ready(const fincept::services::ScreenerResult& result);
    void run_failed(const QString& key, const QString& error);
    void saved_screens_changed();
};

} // namespace fincept::services
