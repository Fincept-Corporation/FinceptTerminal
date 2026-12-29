#include "storage/Retention.h"

#include "core/logging/Logger.h"
#include "storage/sqlite/Database.h"

#include <QDateTime>
#include <QSqlQuery>
#include <QThread>
#include <QTimeZone>
#include <QVariant>

namespace fincept {

namespace {

constexpr qint64 rtn_kDayMs = 24LL * 3600 * 1000;
constexpr int rtn_kStep = 500;
constexpr int rtn_kTextStep = 100; ///< some 10 KB each
constexpr int rtn_kPauseMs = 15;   ///< between two steps, for whoever wants to write

/// A part of the terminal that was never used has no table; that is no error.
bool rtn_has_table(Database& db, const char* table) {
    auto r = db.execute(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?"),
                        {QString::fromLatin1(table)});
    return r.is_ok() && r.value().next();
}

/// Rows changed; -1 after an error, which is logged.
int rtn_run(Database& db, const char* table, const QString& sql, const QVariantList& params) {
    auto r = db.execute(sql, params);
    if (r.is_ok())
        return r.value().numRowsAffected();
    LOG_WARN("Retention", logf(QStringLiteral("Old records could not be removed"),
                               {{"table", table}, {"error", QString::fromStdString(r.error())}}));
    return -1;
}

/// Repeats a statement that removes up to rtn_kStep rows until it finds no more.
int rtn_in_steps(Database& db, const char* table, const QString& sql, const QVariantList& params,
                 const std::function<bool()>& stop) {
    if (!rtn_has_table(db, table))
        return 0;
    int total = 0;
    while (!stop()) {
        const int n = rtn_run(db, table, sql, params);
        total += qMax(0, n);
        if (n < rtn_kStep)
            break;
        QThread::msleep(rtn_kPauseMs);
    }
    return total;
}

} // namespace

QVector<Retention::Removed> Retention::sweep(Database& db, qint64 now_ms, const std::function<bool()>& stop) {
    QVector<Removed> out;
    const auto note = [&out](const char* what, int rows) {
        if (rows > 0)
            out.append({QString::fromLatin1(what), rows});
    };
    const auto before = [now_ms](int days) { return now_ms - days * rtn_kDayMs; };
    const QString step = QString::number(rtn_kStep);

    note("workflow steps",
         rtn_in_steps(db, "workflow_audit_log",
                      QStringLiteral("DELETE FROM workflow_audit_log WHERE rowid IN (SELECT rowid FROM "
                                     "workflow_audit_log WHERE timestamp < ? LIMIT %1)")
                          .arg(step),
                      // Stored by datetime('now'): UTC, and in an order that is the order of time.
                      {QDateTime::fromMSecsSinceEpoch(before(kWorkflowLogDays), QTimeZone::UTC)
                           .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
                      stop));
    note("arena prompts and answers", arena_texts(db, before(kArenaTextDays), stop));
    // Oldest first, by the key: there is no index on the time.
    note("arena events",
         rtn_in_steps(db, "arena_events",
                      QStringLiteral("DELETE FROM arena_events WHERE ts < ? AND seq IN (SELECT seq FROM "
                                     "arena_events ORDER BY seq LIMIT %1)")
                          .arg(step),
                      {before(kArenaEventDays)}, stop));
    note("security events",
         rtn_in_steps(db, "security_audit_log",
                      QStringLiteral("DELETE FROM security_audit_log WHERE id IN (SELECT id FROM security_audit_log "
                                     "WHERE ts < ? AND id <= (SELECT MAX(id) FROM security_audit_log) - %1 LIMIT %2)")
                          .arg(kSecurityRows)
                          .arg(step),
                      {before(kSecurityDays) / 1000}, stop));
    note("order timings", rtn_in_steps(db, "order_latency",
                                       QStringLiteral("DELETE FROM order_latency WHERE id IN (SELECT id FROM "
                                                      "order_latency WHERE timestamp_ms < ? LIMIT %1)")
                                           .arg(step),
                                       {before(kOrderTimingDays)}, stop));
    if (!stop() && rtn_has_table(db, "iv_history_expiry"))
        note(
            "option volatilities",
            rtn_run(
                db, "iv_history_expiry", QStringLiteral("DELETE FROM iv_history_expiry WHERE date_iso < ?"),
                {QDateTime::fromMSecsSinceEpoch(before(kIvHistoryDays), QTimeZone::UTC).date().toString(Qt::ISODate)}));
    return out;
}

int Retention::arena_texts(Database& db, qint64 before_ms, const std::function<bool()>& stop) {
    if (!rtn_has_table(db, "arena_decisions"))
        return 0;
    int total = 0;
    while (!stop()) {
        qint64 first = 0, last = 0;
        int rows = 0;
        {
            auto r = db.execute(QStringLiteral("SELECT rowid, ts FROM arena_decisions WHERE rowid > ? ORDER BY rowid "
                                               "LIMIT %1")
                                    .arg(rtn_kTextStep),
                                {arena_row_});
            if (r.is_err())
                break;
            QSqlQuery& q = r.value();
            while (q.next() && q.value(1).toLongLong() < before_ms) {
                first = first == 0 ? q.value(0).toLongLong() : first;
                last = q.value(0).toLongLong();
                ++rows;
            }
        }
        if (rows == 0)
            break;
        // What the model did, what it cost and how long it took stay.
        const int n =
            rtn_run(db, "arena_decisions",
                    QStringLiteral("UPDATE arena_decisions SET system_prompt = '', user_prompt = '', "
                                   "raw_response = '' WHERE rowid BETWEEN ? AND ? AND (system_prompt <> '' OR "
                                   "user_prompt <> '' OR raw_response <> '')"),
                    {first, last});
        if (n < 0)
            break;
        total += n;
        arena_row_ = last;
        if (rows < rtn_kTextStep)
            break;
        if (n > 0)
            QThread::msleep(rtn_kPauseMs);
    }
    return total;
}

} // namespace fincept
