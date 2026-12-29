#include "storage/repositories/IvHistoryRepository.h"

#include <cmath>

namespace fincept {

namespace {
const char* const kIvhUpsertExpiry = "INSERT OR REPLACE INTO iv_history_expiry "
                                     "(underlying, expiry_iso, date_iso, days_left, atm_iv, updated_at) "
                                     "VALUES (?, ?, ?, ?, ?, datetime('now'))";

QVariant ivh_figure(double v) {
    return std::isfinite(v) ? QVariant(v) : QVariant();
}
} // namespace

IvHistoryRepository& IvHistoryRepository::instance() {
    static IvHistoryRepository s;
    return s;
}

IvHistoryRow IvHistoryRepository::map_row(QSqlQuery& q) {
    IvHistoryRow r;
    r.underlying = q.value(0).toString();
    r.expiry_iso = q.value(1).toString();
    r.date_iso = q.value(2).toString();
    r.days_left = q.value(3).toDouble();
    r.atm_iv = q.value(4).toDouble();
    return r;
}

Result<void> IvHistoryRepository::upsert(const IvHistoryRow& row) {
    return exec_write(kIvhUpsertExpiry, {row.underlying, row.expiry_iso, row.date_iso, row.days_left, row.atm_iv});
}

Result<QVector<IvHistoryRow>> IvHistoryRepository::get_window(const QString& underlying, const QString& since_iso) {
    return query_list("SELECT underlying, expiry_iso, date_iso, days_left, atm_iv FROM iv_history_expiry "
                      "WHERE underlying = ? AND date_iso >= ? ORDER BY date_iso ASC",
                      {underlying, since_iso}, &IvHistoryRepository::map_row);
}

Result<void> IvHistoryRepository::save_days(const QVector<OptionDay>& days, const QVector<IvHistoryRow>& by_expiry) {
    QVector<QVariantList> day_rows, expiry_rows;
    day_rows.reserve(days.size());
    for (const OptionDay& d : days)
        day_rows.append({d.exchange, d.underlying, d.date_iso, ivh_figure(d.spot), ivh_figure(d.call_volume),
                         ivh_figure(d.put_volume), ivh_figure(d.call_oi), ivh_figure(d.put_oi), ivh_figure(d.iv),
                         ivh_figure(d.hv)});
    expiry_rows.reserve(by_expiry.size());
    for (const IvHistoryRow& r : by_expiry)
        expiry_rows.append({r.underlying, r.expiry_iso, r.date_iso, r.days_left, r.atm_iv});

    if (auto begun = db().begin_transaction(); begun.is_err())
        return begun;
    auto saved = db().execute_many(
        "INSERT INTO option_daily "
        "(exchange, underlying, date_iso, spot, call_volume, put_volume, call_oi, put_oi, iv, hv) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT (exchange, underlying, date_iso) DO UPDATE SET "
        "spot = COALESCE(excluded.spot, spot), call_volume = COALESCE(excluded.call_volume, call_volume), "
        "put_volume = COALESCE(excluded.put_volume, put_volume), call_oi = COALESCE(excluded.call_oi, call_oi), "
        "put_oi = COALESCE(excluded.put_oi, put_oi), iv = COALESCE(excluded.iv, iv), hv = COALESCE(excluded.hv, hv)",
        day_rows);
    if (saved.is_ok())
        saved = db().execute_many(kIvhUpsertExpiry, expiry_rows);
    if (saved.is_err()) {
        db().rollback();
        return saved;
    }
    return db().commit();
}

Result<QVector<OptionDay>> IvHistoryRepository::get_days(const QString& exchange, const QString& underlying,
                                                         const QString& since_iso) {
    return query_list_as<OptionDay>(
        "SELECT exchange, underlying, date_iso, spot, call_volume, put_volume, call_oi, put_oi, iv, hv "
        "FROM option_daily WHERE exchange = ? AND underlying = ? AND date_iso >= ? ORDER BY date_iso ASC",
        {exchange, underlying, since_iso}, [](QSqlQuery& q) {
            const auto figure = [&q](int column) {
                return q.isNull(column) ? OptionDay::kUnknown : q.value(column).toDouble();
            };
            return OptionDay{q.value(0).toString(),
                             q.value(1).toString(),
                             q.value(2).toString(),
                             figure(3),
                             figure(4),
                             figure(5),
                             figure(6),
                             figure(7),
                             figure(8),
                             figure(9)};
        });
}

Result<QStringList> IvHistoryRepository::stored_days(const QString& exchange, const QString& since_iso) {
    auto r = query_list_as<QString>("SELECT DISTINCT date_iso FROM option_daily WHERE exchange = ? AND date_iso >= ?",
                                    {exchange, since_iso}, [](QSqlQuery& q) { return q.value(0).toString(); });
    return r.is_ok() ? Result<QStringList>::ok(QStringList(r.value())) : Result<QStringList>::err(r.error());
}

} // namespace fincept
