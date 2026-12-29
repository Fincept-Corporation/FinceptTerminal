#include "storage/repositories/OISnapshotsRepository.h"

#include "core/logging/Logger.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>

#include <utility>

namespace fincept {

using fincept::services::options::OISample;

OISnapshotsRepository& OISnapshotsRepository::instance() {
    static OISnapshotsRepository s;
    return s;
}

OISample OISnapshotsRepository::map_row(QSqlQuery& q) {
    OISample s;
    s.ts_minute = q.value(0).toLongLong();
    s.oi = q.value(1).toLongLong();
    s.ltp = q.value(2).toDouble();
    s.vol = q.value(3).toLongLong();
    s.iv = q.value(4).toDouble();
    return s;
}

Result<void> OISnapshotsRepository::upsert_batch(const QVector<QPair<qint64, OISample>>& samples) {
    if (samples.isEmpty())
        return Result<void>::ok();

    auto begin = db().begin_transaction();
    const bool in_tx = begin.is_ok();
    if (!in_tx) {
        LOG_WARN("OISnapshotsRepo",
                 logf("Batch transaction could not be started, writing snapshots one by one",
                      {{"samples", samples.size()}, {"error", QString::fromStdString(begin.error())}}));
    }

    const QString sql = QStringLiteral("INSERT OR REPLACE INTO oi_snapshots (token, ts_minute, oi, ltp, vol, iv) "
                                       "VALUES (?, ?, ?, ?, ?, ?)");

    for (const auto& entry : samples) {
        const OISample& s = entry.second;
        auto r = db().execute(sql, {entry.first, s.ts_minute, s.oi, s.ltp, s.vol, s.iv});
        if (r.is_err()) {
            if (in_tx)
                db().rollback();
            return Result<void>::err(r.error());
        }
    }
    if (in_tx) {
        auto c = db().commit();
        if (c.is_err())
            return c;
    }
    return Result<void>::ok();
}

Result<QVector<OISample>> OISnapshotsRepository::get_recent(qint64 token, int limit) {
    return query_list("SELECT ts_minute, oi, ltp, vol, iv FROM oi_snapshots "
                      "WHERE token = ? ORDER BY ts_minute DESC LIMIT ?",
                      {token, limit}, &OISnapshotsRepository::map_row);
}

Result<QVector<OISample>> OISnapshotsRepository::get_window(qint64 token, qint64 since_minute, qint64 until_minute) {
    if (until_minute <= 0) {
        return query_list("SELECT ts_minute, oi, ltp, vol, iv FROM oi_snapshots "
                          "WHERE token = ? AND ts_minute >= ? ORDER BY ts_minute ASC",
                          {token, since_minute}, &OISnapshotsRepository::map_row);
    }
    return query_list("SELECT ts_minute, oi, ltp, vol, iv FROM oi_snapshots "
                      "WHERE token = ? AND ts_minute >= ? AND ts_minute <= ? ORDER BY ts_minute ASC",
                      {token, since_minute, until_minute}, &OISnapshotsRepository::map_row);
}

Result<QHash<qint64, qint64>> OISnapshotsRepository::last_oi(const QVector<qint64>& tokens, qint64 from, qint64 to) {
    QHash<qint64, qint64> out;
    constexpr qsizetype kTokensPerQuery = 400;
    for (qsizetype at = 0; at < tokens.size(); at += kTokensPerQuery) {
        QStringList list; // integers: nothing to escape
        for (const qint64 token : tokens.mid(at, kTokensPerQuery))
            list << QString::number(token);
        // SQLite takes the other columns of a MAX() group from the row that holds the maximum.
        auto r = db().execute(QStringLiteral("SELECT token, oi, MAX(ts_minute) FROM oi_snapshots "
                                             "WHERE token IN (%1) AND ts_minute BETWEEN ? AND ? GROUP BY token")
                                  .arg(list.join(QLatin1Char(','))),
                              {from, to});
        if (r.is_err())
            return Result<QHash<qint64, qint64>>::err(r.error());
        auto& q = r.value();
        while (q.next())
            out.insert(q.value(0).toLongLong(), q.value(1).toLongLong());
    }
    return Result<QHash<qint64, qint64>>::ok(std::move(out));
}

Result<int> OISnapshotsRepository::delete_older_than(qint64 minute_floor) {
    auto r = db().execute("DELETE FROM oi_snapshots WHERE ts_minute < ?", {minute_floor});
    if (r.is_err())
        return Result<int>::err(r.error());
    return Result<int>::ok(r.value().numRowsAffected());
}

} // namespace fincept
