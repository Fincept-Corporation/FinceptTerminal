#include "trading/instruments/InstrumentRepository.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentSearchSql.h"

#include <QSqlQuery>
#include <QThread>

#include <algorithm>

namespace fincept::trading {

InstrumentRepository& InstrumentRepository::instance() {
    static InstrumentRepository inst;
    return inst;
}

// ── Row mapper ────────────────────────────────────────────────────────────────

Instrument InstrumentRepository::map_row(QSqlQuery& q) {
    Instrument i;
    i.instrument_token = q.value(0).toLongLong();
    i.exchange_token = q.value(1).toLongLong();
    i.symbol = q.value(2).toString();
    i.brsymbol = q.value(3).toString();
    i.name = q.value(4).toString();
    i.exchange = q.value(5).toString();
    i.brexchange = q.value(6).toString();
    i.expiry = q.value(7).toString();
    i.strike = q.value(8).toDouble();
    i.lot_size = q.value(9).toInt();
    i.instrument_type = parse_instrument_type(q.value(10).toString());
    i.tick_size = q.value(11).toDouble();
    i.broker_id = q.value(12).toString();
    i.broker_token = q.value(13).toString();
    i.freeze_quantity = q.value(14).toInt();
    return i;
}

Instrument InstrumentRepository::map_row_static(QSqlQuery& q) {
    return map_row(q);
}

// ── Write ─────────────────────────────────────────────────────────────────────

fincept::Result<void> InstrumentRepository::replace_all(const QString& broker_id,
                                                        const std::vector<Instrument>& instruments) {
    // In slices with a pause between them. As one transaction this holds the write lock for
    // several seconds, and a write from the UI thread would freeze the terminal, then fail.
    constexpr std::size_t kSlice = 5000;
    constexpr unsigned long kPauseMs = 20;

    qint64 last_old_id = 0;
    int old_rows = 0;
    {
        auto r = db().execute("SELECT MAX(id), COUNT(*) FROM instruments WHERE broker_id = ?", {broker_id});
        if (r.is_err())
            return fincept::Result<void>::err(r.error());
        if (r.value().next()) {
            last_old_id = r.value().value(0).toLongLong();
            old_rows = r.value().value(1).toInt();
        }
    }

    // A default-constructed QString is *null*, and QtSql binds a null QString as
    // SQL NULL. Every text column here is NOT NULL, so a null bind (e.g. an unset
    // broker_token, which numeric-token brokers never populate) would drop the row.
    auto nn = [](const QString& s) { return s.isNull() ? QStringLiteral("") : s; };

    // A contract that is in both lists takes the place of its old row. The date is the real one
    // only at the very end: until then last_updated() must not call the list a current one.
    const QString sql = "INSERT OR REPLACE INTO instruments "
                        "(instrument_token, exchange_token, symbol, brsymbol, name, exchange, brexchange, "
                        " expiry, strike, lot_size, instrument_type, tick_size, broker_id, broker_token, "
                        " freeze_quantity, updated_at) "
                        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '2000-01-01 00:00:00')";
    for (std::size_t at = 0; at < instruments.size(); at += kSlice) {
        QVector<QVariantList> rows;
        const std::size_t end = std::min(at + kSlice, instruments.size());
        rows.reserve(static_cast<qsizetype>(end - at));
        for (std::size_t i = at; i < end; ++i) {
            const Instrument& inst = instruments[i];
            rows.append(QVariantList{
                inst.instrument_token,
                inst.exchange_token,
                nn(inst.symbol),
                nn(inst.brsymbol),
                nn(inst.name),
                nn(inst.exchange),
                nn(inst.brexchange),
                nn(inst.expiry),
                inst.strike,
                inst.lot_size,
                QString(instrument_type_str(inst.instrument_type)),
                inst.tick_size,
                broker_id,
                nn(inst.broker_token),
                inst.freeze_quantity,
            });
        }
        auto r = db().begin_transaction();
        if (r.is_err())
            return r;
        if (r = db().execute_many(sql, rows); r.is_err()) {
            db().rollback();
            return r;
        }
        if (r = db().commit(); r.is_err()) {
            db().rollback();
            return r;
        }
        QThread::msleep(kPauseMs);
    }

    for (std::size_t done = 0; done < static_cast<std::size_t>(old_rows); done += kSlice) {
        auto r = exec_write("DELETE FROM instruments WHERE id IN "
                            "(SELECT id FROM instruments WHERE broker_id = ? AND id <= ? LIMIT ?)",
                            {broker_id, last_old_id, static_cast<int>(kSlice)});
        if (r.is_err())
            return r;
        QThread::msleep(kPauseMs);
    }

    auto r = exec_write("UPDATE instruments SET updated_at = datetime('now') "
                        "WHERE id = (SELECT MAX(id) FROM instruments WHERE broker_id = ?)",
                        {broker_id});
    if (r.is_err())
        return r;
    LOG_INFO("InstrumentRepo", logf("Instrument list stored", {{"broker", broker_id},
                                                               {"parsed", static_cast<qint64>(instruments.size())},
                                                               {"stored", count(broker_id)}}));
    return fincept::Result<void>::ok();
}

// ── Read ──────────────────────────────────────────────────────────────────────

QVector<Instrument> InstrumentRepository::search_all(const QString& query, const QString& exchange,
                                                     const QStringList& broker_ids, int limit) const {
    namespace iss = instrument_search_sql;
    const QString text = query.trimmed();
    if (text.isEmpty() || limit <= 0)
        return {};
    // Exchange stored upper-case; normalise the filter. Empty = any exchange.
    const QString exch = exchange.trimmed().toUpper();

    QString sql = "SELECT instrument_token, exchange_token, symbol, brsymbol, name, exchange, brexchange, "
                  "expiry, strike, lot_size, instrument_type, tick_size, broker_id, broker_token, freeze_quantity "
                  "FROM instruments "
                  "WHERE (exchange = ? OR ? = '') ";
    QVariantList params = {exch, exch};

    // User text is bound and its LIKE wildcards are escaped (see InstrumentSearchSql.h).
    // A short query ("N", "RE") matches symbol prefixes only, as a range on the
    // symbol index; "%N%" over three columns read every instrument row per keystroke.
    const bool prefix_only = iss::prefix_only(text);
    if (prefix_only) {
        QString lo, hi;
        if (iss::prefix_range(text.toUpper(), lo, hi)) {
            sql += "AND symbol >= ? AND symbol < ? ";
            params << lo << hi;
        } else {
            sql += "AND symbol LIKE ? ESCAPE '\\' ";
            params << iss::starts_with_pattern(text);
        }
    } else {
        const QString pattern = iss::contains_pattern(text);
        sql += "AND (UPPER(symbol) LIKE ? ESCAPE '\\' OR UPPER(brsymbol) LIKE ? ESCAPE '\\' "
               "OR UPPER(name) LIKE ? ESCAPE '\\') ";
        params << pattern << pattern << pattern;
    }

    // Scope to the connected brokers. Empty list = all brokers in the catalog.
    if (!broker_ids.isEmpty()) {
        QStringList placeholders;
        for (const QString& b : broker_ids) {
            placeholders << "?";
            params.append(b);
        }
        // For the prefix range the unary '+' keeps the planner on the symbol index:
        // an equality on broker_id would otherwise win (idx_instruments_broker_updated)
        // and read every row of the broker again.
        sql += QString(prefix_only ? "AND +broker_id IN (%1) " : "AND broker_id IN (%1) ").arg(placeholders.join(","));
    }

    // Active broker (first in the list) first; then symbol-prefix hits before other
    // hits (the in-memory search's order); then EQ → INDEX → FUT → other; symbol.
    const QString active = broker_ids.isEmpty() ? QString() : broker_ids.first();
    sql += "ORDER BY CASE WHEN broker_id = ? THEN 0 ELSE 1 END, "
           "CASE WHEN symbol LIKE ? ESCAPE '\\' THEN 0 ELSE 1 END, "
           "CASE instrument_type WHEN 'EQ' THEN 0 WHEN 'INDEX' THEN 1 WHEN 'FUT' THEN 2 ELSE 3 END, "
           "symbol, broker_id "
           "LIMIT ?";
    params.append(active);
    params.append(iss::starts_with_pattern(text));
    params.append(limit);

    auto r = db().execute(sql, params);
    if (r.is_err()) {
        // Not the typed text (policy B.6): its length.
        LOG_WARN("InstrumentRepo", logf("Instrument search failed", {{"query_chars", text.size()},
                                                                     {"error", QString::fromStdString(r.error())}}));
        return {};
    }
    QVector<Instrument> results;
    auto& q = r.value();
    while (q.next())
        results.append(map_row(q));
    return results;
}

QVector<Instrument> InstrumentRepository::list(const QString& exchange, const QString& broker_id,
                                               InstrumentType type) const {
    QString sql = "SELECT instrument_token, exchange_token, symbol, brsymbol, name, exchange, brexchange, "
                  "expiry, strike, lot_size, instrument_type, tick_size, broker_id, broker_token, freeze_quantity "
                  "FROM instruments WHERE exchange = ? AND broker_id = ?";
    QVariantList params = {exchange, broker_id};
    if (type != InstrumentType::UNKNOWN) {
        sql += " AND instrument_type = ?";
        params.append(QString(instrument_type_str(type)));
    }
    sql += " ORDER BY symbol";
    auto r = db().execute(sql, params);
    if (r.is_err()) {
        LOG_WARN("InstrumentRepo", logf("Instrument query failed", {{"broker", broker_id},
                                                                    {"exchange", exchange},
                                                                    {"error", QString::fromStdString(r.error())}}));
        return {};
    }
    QVector<Instrument> results;
    auto& q = r.value();
    while (q.next())
        results.append(map_row(q));
    return results;
}

int InstrumentRepository::count(const QString& broker_id) const {
    auto r = db().execute("SELECT COUNT(*) FROM instruments WHERE broker_id = ?", {broker_id});
    if (r.is_err()) {
        // 0 makes the caller download the whole master again.
        LOG_WARN("InstrumentRepo", logf("Instrument count failed", {{"broker", broker_id},
                                                                    {"error", QString::fromStdString(r.error())}}));
        return 0;
    }
    auto& q = r.value();
    return q.next() ? q.value(0).toInt() : 0;
}

QDateTime InstrumentRepository::last_updated(const QString& broker_id) const {
    auto r = db().execute("SELECT MAX(updated_at) FROM instruments WHERE broker_id = ?", {broker_id});
    if (r.is_err()) {
        LOG_WARN("InstrumentRepo", logf("Instrument last-updated lookup failed",
                                        {{"broker", broker_id}, {"error", QString::fromStdString(r.error())}}));
        return {};
    }
    auto& q = r.value();
    if (!q.next() || q.value(0).isNull())
        return {};
    QDateTime dt = QDateTime::fromString(q.value(0).toString(), "yyyy-MM-dd HH:mm:ss");
    dt.setTimeZone(QTimeZone::UTC); // updated_at is written as datetime('now') (UTC)
    return dt;
}

} // namespace fincept::trading
