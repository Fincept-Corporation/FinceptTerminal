#include "storage/repositories/ResearchDeskRepository.h"

namespace fincept {

namespace {

QVariant research_desk_null(const std::optional<double>& v) {
    return v ? QVariant(*v) : QVariant();
}

std::optional<double> research_desk_number(const QVariant& v) {
    return v.isNull() ? std::nullopt : std::optional<double>(v.toDouble());
}

/// A null QString binds as SQL NULL, which the NOT NULL columns refuse.
QString research_desk_text(const QString& s) {
    return s.isNull() ? QStringLiteral("") : s;
}

} // namespace

ResearchDeskRepository& ResearchDeskRepository::instance() {
    static ResearchDeskRepository r;
    return r;
}

bool ResearchDeskRepository::available() const {
    if (available_)
        return true;
    auto r = db().execute(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                                         "('screen_watches', 'equity_valuations', 'calendar_reminders')"));
    if (r.is_ok() && r.value().next())
        available_ = r.value().value(0).toInt() == 3;
    return available_;
}

Result<void> ResearchDeskRepository::no_tables() {
    return Result<void>::err("this database has no tables for it yet: restart the terminal once");
}

// ── Watched screens ──────────────────────────────────────────────────────────

Result<QVector<ScreenWatchRow>> ResearchDeskRepository::screen_watches() const {
    if (!available())
        return Result<QVector<ScreenWatchRow>>::ok({});
    return query_list(QStringLiteral("SELECT name, mode, every_hours, query_key, matches_json, matches_at, seen_json, "
                                     "seen_at, last_run_at, last_error FROM screen_watches"),
                      {}, [](QSqlQuery& q) {
                          ScreenWatchRow r;
                          r.name = q.value(0).toString();
                          r.mode = q.value(1).toString();
                          r.every_hours = q.value(2).toInt();
                          r.query_key = q.value(3).toString();
                          r.matches_json = q.value(4).toString();
                          r.matches_at = q.value(5).toLongLong();
                          r.seen_json = q.value(6).toString();
                          r.seen_at = q.value(7).toLongLong();
                          r.last_run_at = q.value(8).toLongLong();
                          r.last_error = q.value(9).toString();
                          return r;
                      });
}

Result<void> ResearchDeskRepository::save_screen_watch(const ScreenWatchRow& row) {
    if (!available())
        return no_tables();
    return exec_write(QStringLiteral("INSERT OR REPLACE INTO screen_watches (name, mode, every_hours, query_key, "
                                     "matches_json, matches_at, seen_json, seen_at, last_run_at, last_error) "
                                     "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"),
                      {row.name, research_desk_text(row.mode), row.every_hours, research_desk_text(row.query_key),
                       research_desk_text(row.matches_json), row.matches_at, research_desk_text(row.seen_json),
                       row.seen_at, row.last_run_at, research_desk_text(row.last_error)});
}

Result<void> ResearchDeskRepository::remove_screen_watch(const QString& name) {
    if (!available())
        return Result<void>::ok();
    return exec_write(QStringLiteral("DELETE FROM screen_watches WHERE name = ?"), {name});
}

// ── Valuations ───────────────────────────────────────────────────────────────

Result<QVector<ValuationRow>> ResearchDeskRepository::valuations(const QString& symbol) const {
    if (!available())
        return Result<QVector<ValuationRow>>::ok({});
    return query_list_as<ValuationRow>(
        QStringLiteral("SELECT id, symbol, company, name, note, created_at, method, currency, value_per_share, price, "
                       "price_currency, upside, inputs_json FROM equity_valuations WHERE symbol = ? "
                       "ORDER BY created_at DESC, id DESC"),
        {symbol}, [](QSqlQuery& q) {
            ValuationRow r;
            r.id = q.value(0).toLongLong();
            r.symbol = q.value(1).toString();
            r.company = q.value(2).toString();
            r.name = q.value(3).toString();
            r.note = q.value(4).toString();
            r.created_at = q.value(5).toLongLong();
            r.method = q.value(6).toString();
            r.currency = q.value(7).toString();
            r.value_per_share = research_desk_number(q.value(8));
            r.price = research_desk_number(q.value(9));
            r.price_currency = q.value(10).toString();
            r.upside = research_desk_number(q.value(11));
            r.inputs_json = q.value(12).toString();
            return r;
        });
}

Result<qint64> ResearchDeskRepository::add_valuation(const ValuationRow& row) {
    if (!available())
        return Result<qint64>::err(no_tables().error());
    return exec_insert(
        QStringLiteral("INSERT INTO equity_valuations (symbol, company, name, note, created_at, method, currency, "
                       "value_per_share, price, price_currency, upside, inputs_json) "
                       "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"),
        {row.symbol, research_desk_text(row.company), research_desk_text(row.name), research_desk_text(row.note),
         row.created_at, row.method, research_desk_text(row.currency), research_desk_null(row.value_per_share),
         research_desk_null(row.price), research_desk_text(row.price_currency), research_desk_null(row.upside),
         research_desk_text(row.inputs_json)});
}

Result<void> ResearchDeskRepository::rename_valuation(qint64 id, const QString& name, const QString& note) {
    if (!available())
        return no_tables();
    return exec_write(QStringLiteral("UPDATE equity_valuations SET name = ?, note = ? WHERE id = ?"),
                      {research_desk_text(name), research_desk_text(note), id});
}

Result<void> ResearchDeskRepository::remove_valuation(qint64 id) {
    if (!available())
        return no_tables();
    return exec_write(QStringLiteral("DELETE FROM equity_valuations WHERE id = ?"), {id});
}

// ── Calendar reminders ───────────────────────────────────────────────────────

Result<QVector<CalendarReminderRow>> ResearchDeskRepository::reminders() const {
    if (!available())
        return Result<QVector<CalendarReminderRow>>::ok({});
    return query_list_as<CalendarReminderRow>(
        QStringLiteral("SELECT id, kind, event_key, symbol, title, event_date, event_at, days_before, standing, "
                       "created_at, told_at FROM calendar_reminders ORDER BY event_date, event_at, id"),
        {}, [](QSqlQuery& q) {
            CalendarReminderRow r;
            r.id = q.value(0).toLongLong();
            r.kind = q.value(1).toString();
            r.event_key = q.value(2).toString();
            r.symbol = q.value(3).toString();
            r.title = q.value(4).toString();
            r.event_date = q.value(5).toString();
            r.event_at = q.value(6).toLongLong();
            r.days_before = q.value(7).toInt();
            r.standing = q.value(8).toInt() != 0;
            r.created_at = q.value(9).toLongLong();
            r.told_at = q.value(10).toLongLong();
            return r;
        });
}

Result<void> ResearchDeskRepository::save_reminder(const CalendarReminderRow& row) {
    if (!available())
        return no_tables();
    return exec_write(QStringLiteral("INSERT INTO calendar_reminders (kind, event_key, symbol, title, event_date, "
                                     "event_at, days_before, standing, created_at, told_at) "
                                     "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                                     "ON CONFLICT(kind, event_key, event_date, standing) DO UPDATE SET "
                                     "symbol = excluded.symbol, title = excluded.title, event_at = excluded.event_at, "
                                     "days_before = excluded.days_before, told_at = excluded.told_at"),
                      {row.kind, row.event_key, research_desk_text(row.symbol), research_desk_text(row.title),
                       row.event_date, row.event_at, row.days_before, row.standing ? 1 : 0, row.created_at,
                       row.told_at});
}

Result<void> ResearchDeskRepository::remove_reminder(qint64 id) {
    if (!available())
        return no_tables();
    return exec_write(QStringLiteral("DELETE FROM calendar_reminders WHERE id = ?"), {id});
}

Result<void> ResearchDeskRepository::prune_reminders(const QString& iso_date) {
    if (!available())
        return Result<void>::ok();
    return exec_write(QStringLiteral("DELETE FROM calendar_reminders WHERE event_date < ?"), {iso_date});
}

} // namespace fincept
