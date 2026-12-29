#include "storage/repositories/TradeJournalRepository.h"

namespace fincept {

namespace {

QVariant trade_journal_null(const std::optional<double>& v) {
    return v ? QVariant(*v) : QVariant();
}

std::optional<double> trade_journal_number(const QVariant& v) {
    return v.isNull() ? std::nullopt : std::optional<double>(v.toDouble());
}

/// A null QString binds as SQL NULL, which the NOT NULL columns refuse.
QString trade_journal_text(const QString& s) {
    return s.isNull() ? QStringLiteral("") : s;
}

} // namespace

TradeJournalRepository& TradeJournalRepository::instance() {
    static TradeJournalRepository r;
    return r;
}

bool TradeJournalRepository::available() const {
    if (available_)
        return true;
    auto r = db().execute(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                                         "('journal_fills', 'journal_notes')"));
    if (r.is_ok() && r.value().next())
        available_ = r.value().value(0).toInt() == 2;
    return available_;
}

Result<void> TradeJournalRepository::no_tables() {
    return Result<void>::err("this database has no tables for it yet: restart the terminal once");
}

Result<void> TradeJournalRepository::write_all(const QString& sql, const QVector<QVariantList>& rows) const {
    if (!available())
        return no_tables();
    if (rows.isEmpty())
        return Result<void>::ok();
    if (const auto begun = db().begin_transaction(); begun.is_err())
        return begun;
    if (const auto done = db().execute_many(sql, rows); done.is_err()) {
        db().rollback();
        LOG_ERROR("Repo", QString("write_all failed: %1 %2")
                              .arg(QString::fromStdString(done.error()), sql_context(sql, rows.first())));
        return done;
    }
    return db().commit();
}

// ── Fills ────────────────────────────────────────────────────────────────────

Result<QVector<services::journal::Fill>> TradeJournalRepository::fills(qint64 after_id) const {
    if (!available())
        return Result<QVector<services::journal::Fill>>::ok({});
    return query_list(QStringLiteral("SELECT id, account_id, account_name, broker_id, paper, fill_key, fill_id, "
                                     "order_id, symbol, exchange, product, side, quantity, price, multiplier, charges, "
                                     "currency, time_ms, time_known, utc_offset_s, source "
                                     "FROM journal_fills WHERE id > ? ORDER BY time_ms, id"),
                      {after_id}, [](QSqlQuery& q) {
                          services::journal::Fill f;
                          f.id = q.value(0).toLongLong();
                          f.account_id = q.value(1).toString();
                          f.account_name = q.value(2).toString();
                          f.broker_id = q.value(3).toString();
                          f.paper = q.value(4).toBool();
                          f.key = q.value(5).toString();
                          f.fill_id = q.value(6).toString();
                          f.order_id = q.value(7).toString();
                          f.symbol = q.value(8).toString();
                          f.exchange = q.value(9).toString();
                          f.product = q.value(10).toString();
                          f.buy = q.value(11).toString() == QLatin1String("buy");
                          f.quantity = q.value(12).toDouble();
                          f.price = q.value(13).toDouble();
                          f.multiplier = q.value(14).toDouble(); // NULL: 0, not known
                          f.charges = trade_journal_number(q.value(15));
                          f.currency = q.value(16).toString();
                          f.time_ms = q.value(17).toLongLong();
                          f.time_known = q.value(18).toBool();
                          f.utc_offset_s = q.value(19).toInt();
                          f.source = q.value(20).toString();
                          return f;
                      });
}

Result<void> TradeJournalRepository::add_fills(const QVector<services::journal::Fill>& fills) {
    QVector<QVariantList> rows;
    rows.reserve(fills.size());
    for (const services::journal::Fill& f : fills) {
        rows.append({f.account_id,
                     trade_journal_text(f.account_name),
                     trade_journal_text(f.broker_id),
                     f.paper ? 1 : 0,
                     f.key,
                     trade_journal_text(f.fill_id),
                     trade_journal_text(f.order_id),
                     f.symbol,
                     trade_journal_text(f.exchange),
                     trade_journal_text(f.product),
                     f.buy ? QStringLiteral("buy") : QStringLiteral("sell"),
                     f.quantity,
                     f.price,
                     f.multiplier > 0 ? QVariant(f.multiplier) : QVariant(),
                     trade_journal_null(f.charges),
                     trade_journal_text(f.currency),
                     f.time_ms,
                     f.time_known ? 1 : 0,
                     f.utc_offset_s,
                     f.source});
    }
    return write_all(QStringLiteral("INSERT INTO journal_fills (account_id, account_name, broker_id, paper, fill_key, "
                                    "fill_id, order_id, symbol, exchange, product, side, quantity, price, multiplier, "
                                    "charges, currency, time_ms, time_known, utc_offset_s, source) "
                                    "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                                    "ON CONFLICT (account_id, fill_key) DO NOTHING"),
                     rows);
}

Result<void> TradeJournalRepository::remove_fills(const QVector<qint64>& ids) {
    QVector<QVariantList> rows;
    for (const qint64 id : ids)
        rows.append(QVariantList{id});
    return write_all(QStringLiteral("DELETE FROM journal_fills WHERE id = ?"), rows);
}

Result<void> TradeJournalRepository::set_multiplier(const QVector<qint64>& ids, double multiplier) {
    QVector<QVariantList> rows;
    for (const qint64 id : ids)
        rows.append({multiplier > 0 ? QVariant(multiplier) : QVariant(), id});
    return write_all(QStringLiteral("UPDATE journal_fills SET multiplier = ? WHERE id = ?"), rows);
}

// ── Notes ────────────────────────────────────────────────────────────────────

Result<services::journal::Notes> TradeJournalRepository::notes() const {
    services::journal::Notes out;
    if (!available())
        return Result<services::journal::Notes>::ok(out);
    auto r = db().execute(
        QStringLiteral("SELECT account_id, fill_key, setup, tags, stop, target, rating, body FROM journal_notes"));
    if (r.is_err()) {
        LOG_ERROR("Repo", QString("notes failed: %1").arg(QString::fromStdString(r.error())));
        return Result<services::journal::Notes>::err(r.error());
    }
    auto& q = r.value();
    while (q.next()) {
        services::journal::Note n;
        n.setup = q.value(2).toString();
        n.tags = q.value(3).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        n.stop = trade_journal_number(q.value(4));
        n.target = trade_journal_number(q.value(5));
        n.rating = q.value(6).toInt();
        n.text = q.value(7).toString();
        out.insert({q.value(0).toString(), q.value(1).toString()}, n);
    }
    return Result<services::journal::Notes>::ok(out);
}

Result<void> TradeJournalRepository::save_note(const QString& account_id, const QString& fill_key,
                                               const services::journal::Note& note) {
    if (!available())
        return no_tables();
    if (note.is_empty())
        return exec_write(QStringLiteral("DELETE FROM journal_notes WHERE account_id = ? AND fill_key = ?"),
                          {account_id, fill_key});
    return exec_write(QStringLiteral("INSERT OR REPLACE INTO journal_notes (account_id, fill_key, setup, tags, stop, "
                                     "target, rating, body) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"),
                      {account_id, fill_key, trade_journal_text(note.setup),
                       trade_journal_text(note.tags.join(QLatin1Char(' '))), trade_journal_null(note.stop),
                       trade_journal_null(note.target), note.rating, trade_journal_text(note.text)});
}

} // namespace fincept
