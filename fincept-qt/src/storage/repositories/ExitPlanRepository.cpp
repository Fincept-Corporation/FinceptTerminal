#include "storage/repositories/ExitPlanRepository.h"

namespace fincept {

using trading::ExitMethod;
using trading::ExitPlan;
using trading::ExitState;
using trading::OrderSide;

namespace {

// A null QString would be stored as NULL, which these columns do not take.
QString plan_text(const QString& s) {
    return s.isNull() ? QStringLiteral("") : s;
}

} // namespace

ExitPlanRepository& ExitPlanRepository::instance() {
    static ExitPlanRepository repo;
    return repo;
}

Result<QVector<ExitPlan>> ExitPlanRepository::open_plans() const {
    return query_list(
        "SELECT id, account_id, portfolio_id, entry_order_id, symbol, exchange, product, "
        "instrument_token, entry_side, stop, target, method, state, covered, orders, note, created_ms, "
        "netted, trail, placed_ms, live, opened, ordered, asked FROM exit_plans WHERE state NOT IN (?, ?) ORDER BY id",
        {static_cast<int>(ExitState::Done), static_cast<int>(ExitState::Failed)}, [](QSqlQuery& q) {
            ExitPlan p;
            p.id = q.value(0).toLongLong();
            p.account_id = q.value(1).toString();
            p.portfolio_id = q.value(2).toString();
            p.entry_order_id = q.value(3).toString();
            p.symbol = q.value(4).toString();
            p.exchange = q.value(5).toString();
            p.product = q.value(6).toString();
            p.instrument_token = q.value(7).toString();
            p.entry_side = q.value(8).toString() == QLatin1String("sell") ? OrderSide::Sell : OrderSide::Buy;
            p.stop = q.value(9).toDouble();
            p.target = q.value(10).toDouble();
            p.method = static_cast<ExitMethod>(q.value(11).toInt());
            p.state = static_cast<ExitState>(q.value(12).toInt());
            p.covered = q.value(13).toDouble();
            p.orders = q.value(14).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
            p.note = q.value(15).toString();
            p.created_ms = q.value(16).toLongLong();
            p.netted = q.value(17).toDouble();
            p.trail = q.value(18).toDouble();
            p.placed_ms = q.value(19).toLongLong();
            p.live = q.value(20).toBool();
            p.opened = q.value(21).toDouble();
            p.ordered = q.value(22).toDouble();
            p.asked = q.value(23).toDouble();
            return p;
        });
}

Result<qint64> ExitPlanRepository::insert(const ExitPlan& p) {
    auto r =
        db().execute("INSERT INTO exit_plans (account_id, portfolio_id, entry_order_id, symbol, exchange, product, "
                     "instrument_token, entry_side, stop, target, method, state, covered, orders, note, created_ms, "
                     "netted, trail, live, opened, ordered) "
                     "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                     {plan_text(p.account_id),
                      plan_text(p.portfolio_id),
                      plan_text(p.entry_order_id),
                      p.symbol,
                      plan_text(p.exchange),
                      plan_text(p.product),
                      plan_text(p.instrument_token),
                      order_side_str(p.entry_side),
                      p.stop,
                      p.target,
                      static_cast<int>(p.method),
                      static_cast<int>(p.state),
                      p.covered,
                      plan_text(p.orders.join(QLatin1Char(','))),
                      plan_text(p.note),
                      p.created_ms,
                      p.netted,
                      p.trail,
                      p.live ? 1 : 0,
                      p.opened,
                      p.ordered});
    return r.is_ok() ? Result<qint64>::ok(r.value().lastInsertId().toLongLong()) : Result<qint64>::err(r.error());
}

Result<void> ExitPlanRepository::update(const ExitPlan& p) {
    auto r =
        db().execute("UPDATE exit_plans SET entry_order_id = ?, product = ?, stop = ?, target = ?, trail = ?, "
                     "method = ?, state = ?, opened = ?, netted = ?, covered = ?, asked = ?, orders = ?, note = ?, "
                     "placed_ms = ? "
                     "WHERE id = ?",
                     {plan_text(p.entry_order_id), plan_text(p.product), p.stop, p.target, p.trail,
                      static_cast<int>(p.method), static_cast<int>(p.state), p.opened, p.netted, p.covered, p.asked,
                      plan_text(p.orders.join(QLatin1Char(','))), plan_text(p.note), p.placed_ms, p.id});
    return r.is_ok() ? Result<void>::ok() : Result<void>::err(r.error());
}

} // namespace fincept
