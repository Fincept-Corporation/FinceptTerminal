#include "storage/repositories/PaperTradingRepository.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>

namespace fincept {

using namespace trading;

PaperTradingRepository& PaperTradingRepository::instance() {
    static PaperTradingRepository s;
    return s;
}

// ── Row Mappers (ported from PaperTrading.cpp read_*_row functions) ──────────

PtPortfolio PaperTradingRepository::map_portfolio(QSqlQuery& q) {
    PtPortfolio p;
    p.id = q.value(0).toString();
    p.name = q.value(1).toString();
    p.initial_balance = q.value(2).toDouble();
    p.balance = q.value(3).toDouble();
    p.currency = q.value(4).toString();
    p.leverage = q.value(5).toDouble();
    p.margin_mode = q.value(6).toString();
    p.fee_rate = q.value(7).toDouble();
    p.exchange = q.value(8).toString();
    p.created_at = q.value(9).toString();
    return p;
}

PtOrder PaperTradingRepository::map_order(QSqlQuery& q) {
    PtOrder o;
    o.id = q.value(0).toString();
    o.portfolio_id = q.value(1).toString();
    o.symbol = q.value(2).toString();
    o.side = q.value(3).toString();
    o.order_type = q.value(4).toString();
    o.quantity = q.value(5).toDouble();
    o.price = q.value(6).isNull() ? std::nullopt : std::optional<double>(q.value(6).toDouble());
    o.stop_price = q.value(7).isNull() ? std::nullopt : std::optional<double>(q.value(7).toDouble());
    o.filled_qty = q.value(8).toDouble();
    o.avg_price = q.value(9).isNull() ? std::nullopt : std::optional<double>(q.value(9).toDouble());
    o.status = q.value(10).toString();
    o.reduce_only = q.value(11).toBool();
    o.created_at = q.value(12).toString();
    o.filled_at = q.value(13).isNull() ? std::nullopt : std::optional<QString>(q.value(13).toString());
    o.product = q.value(14).toString();
    o.exchange = q.value(15).toString();
    o.leverage = q.value(16).toDouble();
    o.worth = q.value(17).toDouble();
    return o;
}

PtPosition PaperTradingRepository::map_position(QSqlQuery& q) {
    PtPosition p;
    p.id = q.value(0).toString();
    p.portfolio_id = q.value(1).toString();
    p.symbol = q.value(2).toString();
    p.side = q.value(3).toString();
    p.quantity = q.value(4).toDouble();
    p.entry_price = q.value(5).toDouble();
    p.current_price = q.value(6).toDouble();
    p.unrealized_pnl = q.value(7).toDouble();
    p.realized_pnl = q.value(8).toDouble();
    p.leverage = q.value(9).toDouble();
    p.liquidation_price = q.value(10).isNull() ? std::nullopt : std::optional<double>(q.value(10).toDouble());
    p.opened_at = q.value(11).toString();
    // Blank product = a legacy position from before product tracking. Treat it as
    // delivery (carry-forward / Holdings), NOT MIS — defaulting to MIS made the
    // 15:30 auto-square wrongly close pre-existing positions.
    p.product = q.value(12).toString().isEmpty() ? QStringLiteral("CNC") : q.value(12).toString();
    p.held_margin = q.value(13).toDouble();
    p.exchange = q.value(14).toString();
    p.worth = q.value(15).toDouble();
    return p;
}

PtTrade PaperTradingRepository::map_trade(QSqlQuery& q) {
    PtTrade t;
    t.id = q.value(0).toString();
    t.portfolio_id = q.value(1).toString();
    t.order_id = q.value(2).toString();
    t.symbol = q.value(3).toString();
    t.side = q.value(4).toString();
    t.price = q.value(5).toDouble();
    t.quantity = q.value(6).toDouble();
    t.fee = q.value(7).toDouble();
    t.pnl = q.value(8).toDouble();
    t.timestamp = q.value(9).toString();
    return t;
}

// ── Column lists ─────────────────────────────────────────────────────────────

static const char* kPortfolioCols =
    "id, name, initial_balance, balance, currency, leverage, margin_mode, fee_rate, exchange, created_at";

static const char* kOrderCols = "id, portfolio_id, symbol, side, order_type, quantity, price, stop_price, "
                                "filled_qty, avg_price, status, reduce_only, created_at, filled_at, product, exchange, "
                                "leverage, worth";

static const char* kPositionCols = "id, portfolio_id, symbol, side, quantity, entry_price, current_price, "
                                   "unrealized_pnl, realized_pnl, leverage, liquidation_price, opened_at, "
                                   "product, held_margin, exchange, worth";

static const char* kTradeCols = "id, portfolio_id, order_id, symbol, side, price, quantity, fee, pnl, timestamp";

// ── Portfolios ───────────────────────────────────────────────────────────────

Result<void> PaperTradingRepository::insert_portfolio(const PtPortfolio& p) {
    return exec_write("INSERT INTO pt_portfolios (id, name, initial_balance, balance, currency, "
                      "leverage, margin_mode, fee_rate, exchange, created_at) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                      {p.id, p.name, p.initial_balance, p.balance, p.currency, p.leverage, p.margin_mode, p.fee_rate,
                       p.exchange, p.created_at});
}

Result<PtPortfolio> PaperTradingRepository::get_portfolio(const QString& id) {
    return query_one(QString("SELECT %1 FROM pt_portfolios WHERE id = ?").arg(kPortfolioCols), {id}, map_portfolio);
}

std::optional<PtPortfolio> PaperTradingRepository::find_portfolio(const QString& name, const QString& exchange) {
    return query_optional(QString("SELECT %1 FROM pt_portfolios WHERE name = ? AND exchange = ?").arg(kPortfolioCols),
                          {name, exchange}, map_portfolio);
}

Result<QVector<PtPortfolio>> PaperTradingRepository::list_portfolios(const QString& exchange) {
    if (exchange.isEmpty()) {
        return query_list(QString("SELECT %1 FROM pt_portfolios ORDER BY created_at DESC").arg(kPortfolioCols), {},
                          map_portfolio);
    }
    return query_list(
        QString("SELECT %1 FROM pt_portfolios WHERE exchange = ? ORDER BY created_at DESC").arg(kPortfolioCols),
        {exchange}, map_portfolio);
}

Result<void> PaperTradingRepository::update_balance(const QString& id, double new_balance) {
    return exec_write("UPDATE pt_portfolios SET balance = ? WHERE id = ?", {new_balance, id});
}

Result<void> PaperTradingRepository::delete_portfolio(const QString& id) {
    // Cascade via foreign keys, but be explicit for safety. Six statements whose
    // results used to be discarded: a failure part-way left a half-deleted
    // portfolio (orders gone, positions still there). All-or-nothing now; if the
    // caller already holds a transaction, BEGIN fails and we join theirs.
    const bool own_tx = db().begin_transaction().is_ok();
    Result<void> r = Result<void>::ok();
    for (const char* sql : {"DELETE FROM pt_trades WHERE portfolio_id = ?",
                            "DELETE FROM pt_positions WHERE portfolio_id = ?",
                            "DELETE FROM pt_orders WHERE portfolio_id = ?",
                            "DELETE FROM pt_margin_blocks WHERE portfolio_id = ?",
                            "DELETE FROM pt_holdings WHERE portfolio_id = ?",
                            "DELETE FROM pt_portfolios WHERE id = ?"}) {
        r = exec_write(QString::fromLatin1(sql), {id});
        if (r.is_err())
            break;
    }
    if (own_tx) {
        if (r.is_ok()) {
            auto c = db().commit();
            if (c.is_err()) {
                db().rollback();
                return c;
            }
        } else {
            db().rollback();
        }
    }
    return r;
}

// ── Orders ───────────────────────────────────────────────────────────────────

Result<void> PaperTradingRepository::insert_order(const PtOrder& o) {
    return exec_write("INSERT INTO pt_orders (id, portfolio_id, symbol, side, order_type, quantity, "
                      "price, stop_price, filled_qty, avg_price, status, reduce_only, created_at, product, exchange, "
                      "leverage, worth) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                      {o.id, o.portfolio_id, o.symbol, o.side, o.order_type, o.quantity,
                       o.price.has_value() ? QVariant(o.price.value()) : QVariant(),
                       o.stop_price.has_value() ? QVariant(o.stop_price.value()) : QVariant(), o.filled_qty,
                       o.avg_price.has_value() ? QVariant(o.avg_price.value()) : QVariant(), o.status,
                       o.reduce_only ? 1 : 0, o.created_at, o.product, o.exchange, o.leverage, o.worth});
}

Result<PtOrder> PaperTradingRepository::get_order(const QString& id) {
    auto r = db().execute(QString("SELECT %1 FROM pt_orders WHERE id = ?").arg(kOrderCols), {id});
    if (r.is_err())
        return Result<PtOrder>::err(r.error());
    auto& q = r.value();
    if (!q.next())
        return Result<PtOrder>::err("Not found");
    return Result<PtOrder>::ok(map_order(q));
}

Result<QVector<PtOrder>> PaperTradingRepository::get_orders(const QString& portfolio_id, const QString& status) {
    QString sql = QString("SELECT %1 FROM pt_orders WHERE portfolio_id = ?").arg(kOrderCols);
    QVariantList params = {portfolio_id};
    if (!status.isEmpty()) {
        sql += " AND status = ?";
        params.append(status);
    }
    sql += " ORDER BY created_at DESC";
    auto r = db().execute(sql, params);
    if (r.is_err())
        return Result<QVector<PtOrder>>::err(r.error());
    QVector<PtOrder> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_order(q));
    return Result<QVector<PtOrder>>::ok(std::move(result));
}

Result<QVector<PtOrder>> PaperTradingRepository::get_open_orders(const QString& portfolio_id) {
    // Same ordering as get_orders(); idx_pt_orders_portfolio / idx_pt_orders_status
    // (v001) serve the filter.
    auto r = db().execute(QString("SELECT %1 FROM pt_orders WHERE portfolio_id = ? AND status IN ('pending', "
                                  "'partial') ORDER BY created_at DESC")
                              .arg(kOrderCols),
                          {portfolio_id});
    if (r.is_err())
        return Result<QVector<PtOrder>>::err(r.error());
    QVector<PtOrder> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_order(q));
    return Result<QVector<PtOrder>>::ok(std::move(result));
}

Result<QVector<PtOrder>> PaperTradingRepository::get_orders_between(const QString& portfolio_id,
                                                                    const QString& from_iso, const QString& to_iso) {
    // created_at is stored as a naive UTC ISO string (fixed width), so lexical
    // comparison on the [from, to) UTC bounds yields the right day's orders.
    auto r = db().execute(QString("SELECT %1 FROM pt_orders WHERE portfolio_id = ? AND created_at >= ? "
                                  "AND created_at < ? ORDER BY created_at DESC")
                              .arg(kOrderCols),
                          {portfolio_id, from_iso, to_iso});
    if (r.is_err())
        return Result<QVector<PtOrder>>::err(r.error());
    QVector<PtOrder> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_order(q));
    return Result<QVector<PtOrder>>::ok(std::move(result));
}

Result<void> PaperTradingRepository::update_order_fill(const QString& id, double filled_qty, double avg_price,
                                                       const QString& status, const QString& filled_at) {
    return exec_write("UPDATE pt_orders SET filled_qty = ?, avg_price = ?, status = ?, filled_at = ? WHERE id = ?",
                      {filled_qty, avg_price, status, filled_at, id});
}

Result<void> PaperTradingRepository::cancel_order(const QString& id) {
    return exec_write("UPDATE pt_orders SET status = 'cancelled' WHERE id = ?", {id});
}

Result<void> PaperTradingRepository::cancel_all_orders(const QString& portfolio_id) {
    return exec_write("UPDATE pt_orders SET status = 'cancelled' WHERE portfolio_id = ? AND status = 'pending'",
                      {portfolio_id});
}

// ── Positions ────────────────────────────────────────────────────────────────

Result<void> PaperTradingRepository::insert_position(const PtPosition& p) {
    return exec_write("INSERT INTO pt_positions (id, portfolio_id, symbol, side, quantity, entry_price, "
                      "current_price, unrealized_pnl, realized_pnl, leverage, liquidation_price, opened_at, "
                      "product, held_margin, exchange, worth) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                      {p.id, p.portfolio_id, p.symbol, p.side, p.quantity, p.entry_price, p.current_price,
                       p.unrealized_pnl, p.realized_pnl, p.leverage,
                       p.liquidation_price.has_value() ? QVariant(p.liquidation_price.value()) : QVariant(),
                       p.opened_at, p.product, p.held_margin, p.exchange, p.worth});
}

Result<PtPosition> PaperTradingRepository::get_position(const QString& id) {
    auto r = db().execute(QString("SELECT %1 FROM pt_positions WHERE id = ?").arg(kPositionCols), {id});
    if (r.is_err())
        return Result<PtPosition>::err(r.error());
    auto& q = r.value();
    if (!q.next())
        return Result<PtPosition>::err("Position not found");
    return Result<PtPosition>::ok(map_position(q));
}

Result<QVector<PtPosition>> PaperTradingRepository::get_positions(const QString& portfolio_id) {
    auto r = db().execute(
        QString("SELECT %1 FROM pt_positions WHERE portfolio_id = ? ORDER BY opened_at DESC").arg(kPositionCols),
        {portfolio_id});
    if (r.is_err())
        return Result<QVector<PtPosition>>::err(r.error());
    QVector<PtPosition> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_position(q));
    return Result<QVector<PtPosition>>::ok(std::move(result));
}

std::optional<PtPosition> PaperTradingRepository::find_position(const QString& portfolio_id, const QString& symbol,
                                                                const QString& side, const QString& product) {
    const QString any = product.isNull() ? QStringLiteral("") : product; // a null text would be bound as NULL
    // A row without a product is a delivery position (map_position).
    auto r = db().execute(QString("SELECT %1 FROM pt_positions WHERE portfolio_id = ? AND symbol = ? AND side = ? "
                                  "AND (? = '' OR COALESCE(NULLIF(product, ''), 'CNC') = ? COLLATE NOCASE)")
                              .arg(kPositionCols),
                          {portfolio_id, symbol, side, any, any});
    if (r.is_err())
        return std::nullopt;
    auto& q = r.value();
    if (!q.next())
        return std::nullopt;
    return map_position(q);
}

Result<void> PaperTradingRepository::update_position(const QString& id, double quantity, double entry_price) {
    // Recompute unrealized_pnl in the same write. Previously this updated only
    // quantity/entry_price, leaving unrealized_pnl stale after an averaging fill
    // or a partial close until the next price tick — so a freshly averaged/reduced
    // position showed P&L against the OLD entry/qty. Recompute against the last
    // good current_price (guarded: a 0/unset mark keeps the existing value so we
    // never surface a phantom full-notional P&L).
    return exec_write("UPDATE pt_positions SET quantity = ?, entry_price = ?, "
                      "unrealized_pnl = CASE WHEN current_price > 0 THEN "
                      "(CASE WHEN side = 'long' THEN (current_price - ?) * ? ELSE (? - current_price) * ? END) * worth "
                      "ELSE unrealized_pnl END "
                      "WHERE id = ?",
                      {quantity, entry_price, entry_price, quantity, entry_price, quantity, id});
}

Result<void> PaperTradingRepository::update_position_price(const QString& portfolio_id, const QString& symbol,
                                                           double price) {
    // Guard against garbage/zero ticks. A non-finite or non-positive mark price
    // is never a real trade — feeds occasionally emit 0.0 for an illiquid leg or
    // a malformed packet. Writing it through recomputes unrealized_pnl as
    // (entry - 0) * qty, which on a SHORT option surfaces the FULL premium as a
    // phantom profit (the "square-off shows total trade value in profit" bug).
    // Ignore it so the position keeps its last good price + P&L.
    if (!std::isfinite(price) || price <= 0.0)
        return Result<void>::ok();

    // Update current_price AND recompute unrealized_pnl atomically
    // long: (price - entry) * qty * worth,  short: (entry - price) * qty * worth
    return exec_write("UPDATE pt_positions SET current_price = ?, "
                      "unrealized_pnl = CASE WHEN side = 'long' THEN (? - entry_price) * quantity * worth "
                      "ELSE (entry_price - ?) * quantity * worth END "
                      "WHERE portfolio_id = ? AND symbol = ?",
                      {price, price, price, portfolio_id, symbol});
}

Result<void> PaperTradingRepository::add_realized_pnl(const QString& id, double pnl) {
    return exec_write("UPDATE pt_positions SET realized_pnl = realized_pnl + ? WHERE id = ?", {pnl, id});
}

Result<void> PaperTradingRepository::set_liquidation_price(const QString& id, double price) {
    return exec_write("UPDATE pt_positions SET liquidation_price = ? WHERE id = ?", {price, id});
}

QVector<PtPosition> PaperTradingRepository::positions_to_liquidate(const QString& portfolio_id, const QString& symbol,
                                                                   double price) {
    auto r = db().execute(QString("SELECT %1 FROM pt_positions WHERE portfolio_id = ? AND symbol = ? "
                                  "AND liquidation_price > 0 AND ((side = 'long' AND ? <= liquidation_price) "
                                  "OR (side = 'short' AND ? >= liquidation_price))")
                              .arg(kPositionCols),
                          {portfolio_id, symbol, price, price});
    QVector<PtPosition> result;
    if (r.is_err())
        return result;
    auto& q = r.value();
    while (q.next())
        result.append(map_position(q));
    return result;
}

Result<void> PaperTradingRepository::set_position_margin(const QString& id, double held_margin) {
    return exec_write("UPDATE pt_positions SET held_margin = ? WHERE id = ?", {held_margin, id});
}

Result<void> PaperTradingRepository::set_position_product(const QString& id, const QString& product) {
    return exec_write("UPDATE pt_positions SET product = ? WHERE id = ?", {product, id});
}

Result<void> PaperTradingRepository::delete_position(const QString& id) {
    return exec_write("DELETE FROM pt_positions WHERE id = ?", {id});
}

Result<void> PaperTradingRepository::delete_all_positions(const QString& portfolio_id) {
    return exec_write("DELETE FROM pt_positions WHERE portfolio_id = ?", {portfolio_id});
}

// ── Margin Blocks (Phase 3 §4) ───────────────────────────────────────────────

Result<void> PaperTradingRepository::insert_margin_block(const QString& id, const QString& portfolio_id,
                                                         const QString& order_id, const QString& symbol,
                                                         double blocked_amount) {
    // order_id is UNIQUE; use INSERT OR REPLACE so a re-block on the same order
    // overwrites rather than failing on the unique constraint.
    return exec_write("INSERT OR REPLACE INTO pt_margin_blocks "
                      "(id, portfolio_id, order_id, symbol, blocked_amount) VALUES (?, ?, ?, ?, ?)",
                      {id, portfolio_id, order_id, symbol, blocked_amount});
}

double PaperTradingRepository::get_margin_block(const QString& order_id) {
    auto r = db().execute("SELECT blocked_amount FROM pt_margin_blocks WHERE order_id = ?", {order_id});
    if (r.is_err())
        return 0.0;
    auto& q = r.value();
    if (!q.next())
        return 0.0;
    return q.value(0).toDouble();
}

Result<void> PaperTradingRepository::delete_margin_block(const QString& order_id) {
    return exec_write("DELETE FROM pt_margin_blocks WHERE order_id = ?", {order_id});
}

Result<void> PaperTradingRepository::delete_all_margin_blocks(const QString& portfolio_id) {
    return exec_write("DELETE FROM pt_margin_blocks WHERE portfolio_id = ?", {portfolio_id});
}

// ── Trades ───────────────────────────────────────────────────────────────────

Result<void> PaperTradingRepository::insert_trade(const PtTrade& t) {
    return exec_write(
        "INSERT INTO pt_trades (id, portfolio_id, order_id, symbol, side, price, quantity, fee, pnl, timestamp, value) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        {t.id, t.portfolio_id, t.order_id, t.symbol, t.side, t.price, t.quantity, t.fee, t.pnl, t.timestamp, t.value});
}

Result<QVector<PtTrade>> PaperTradingRepository::get_trades(const QString& portfolio_id, int64_t limit) {
    auto r = db().execute(
        QString("SELECT %1 FROM pt_trades WHERE portfolio_id = ? ORDER BY timestamp DESC, rowid DESC LIMIT %2")
            .arg(kTradeCols)
            .arg(limit),
        {portfolio_id});
    if (r.is_err())
        return Result<QVector<PtTrade>>::err(r.error());
    QVector<PtTrade> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_trade(q));
    return Result<QVector<PtTrade>>::ok(std::move(result));
}

Result<QVector<PtTrade>> PaperTradingRepository::get_trades_between(const QString& portfolio_id,
                                                                    const QString& from_iso, const QString& to_iso) {
    auto r = db().execute(QString("SELECT %1 FROM pt_trades WHERE portfolio_id = ? AND timestamp >= ? "
                                  "AND timestamp < ? ORDER BY timestamp DESC, rowid DESC")
                              .arg(kTradeCols),
                          {portfolio_id, from_iso, to_iso});
    if (r.is_err())
        return Result<QVector<PtTrade>>::err(r.error());
    QVector<PtTrade> result;
    auto& q = r.value();
    while (q.next())
        result.append(map_trade(q));
    return Result<QVector<PtTrade>>::ok(std::move(result));
}

Result<void> PaperTradingRepository::delete_all_trades(const QString& portfolio_id) {
    return exec_write("DELETE FROM pt_trades WHERE portfolio_id = ?", {portfolio_id});
}

// ── Stats ────────────────────────────────────────────────────────────────────

Result<PtStats> PaperTradingRepository::get_stats(const QString& portfolio_id, const QString& today_from_iso) {
    auto r = db().execute("SELECT "
                          "  COALESCE(SUM(pnl), 0),"                                                      // 0 realized
                          "  COUNT(*),"                                                                   // 1 fills
                          "  SUM(CASE WHEN pnl > 0 THEN 1 ELSE 0 END),"                                   // 2 winners
                          "  SUM(CASE WHEN pnl < 0 THEN 1 ELSE 0 END),"                                   // 3 losers
                          "  COALESCE(MAX(pnl), 0),"                                                      // 4 max win
                          "  COALESCE(MIN(pnl), 0),"                                                      // 5 max loss
                          "  COALESCE(SUM(CASE WHEN pnl > 0 THEN pnl ELSE 0 END), 0),"                    // 6 gross+
                          "  COALESCE(SUM(CASE WHEN pnl < 0 THEN pnl ELSE 0 END), 0),"                    // 7 gross-
                          "  COALESCE(SUM(fee), 0),"                                                      // 8 fees
                          "  COALESCE(SUM(CASE WHEN value > 0 THEN value ELSE price * quantity END), 0)," // 9 turnover
                          "  COALESCE(SUM(CASE WHEN timestamp >= ? THEN pnl ELSE 0 END), 0)"              // 10 today
                          " FROM pt_trades WHERE portfolio_id = ?",
                          {today_from_iso, portfolio_id});

    if (r.is_err())
        return Result<PtStats>::err(r.error());

    auto& q = r.value();
    if (!q.next())
        return Result<PtStats>::ok(PtStats{});

    PtStats s;
    s.total_pnl = q.value(0).toDouble();
    s.total_trades = q.value(1).toLongLong();
    s.winning_trades = q.value(2).toLongLong();
    s.losing_trades = q.value(3).toLongLong();
    s.largest_win = q.value(4).toDouble();
    s.largest_loss = q.value(5).toDouble();
    s.gross_profit = q.value(6).toDouble();
    s.gross_loss = q.value(7).toDouble(); // <= 0
    s.total_fees = q.value(8).toDouble();
    s.turnover = q.value(9).toDouble();
    s.today_pnl = q.value(10).toDouble();

    // Win rate over *decided* trades (winners + losers), excluding zero-P&L opening
    // fills — a truer hit-rate than dividing by every fill.
    const int64_t decided = s.winning_trades + s.losing_trades;
    s.win_rate = decided > 0 ? static_cast<double>(s.winning_trades) / static_cast<double>(decided) : 0.0;
    s.avg_win = s.winning_trades > 0 ? s.gross_profit / static_cast<double>(s.winning_trades) : 0.0;
    s.avg_loss = s.losing_trades > 0 ? s.gross_loss / static_cast<double>(s.losing_trades) : 0.0;
    const double gross_loss_abs = s.gross_loss < 0 ? -s.gross_loss : s.gross_loss;
    s.profit_factor = gross_loss_abs > 0 ? s.gross_profit / gross_loss_abs : 0.0; // 0: nothing lost yet
    return Result<PtStats>::ok(s);
}

// ── GTT Orders (v068) ────────────────────────────────────────────────────────

namespace {

const char* kGttCols = "id, portfolio_id, symbol, exchange, gtt_type, last_price, status, "
                       "triggers_json, triggered_leg_index, triggered_order_id, created_at, updated_at";

QString gtt_non_null(const QString& s) {
    return s.isNull() ? QStringLiteral("") : s;
}

QString gtt_type_to_str(GttOrderType t) {
    return t == GttOrderType::OCO ? QStringLiteral("oco") : QStringLiteral("single");
}

GttOrderType gtt_type_from_str(const QString& s) {
    return s.compare(QLatin1String("oco"), Qt::CaseInsensitive) == 0 ? GttOrderType::OCO : GttOrderType::Single;
}

QString gtt_product_to_str(ProductType p) {
    switch (p) {
        case ProductType::Intraday:
            return QStringLiteral("MIS");
        case ProductType::Margin:
            return QStringLiteral("NRML");
        case ProductType::MTF:
            return QStringLiteral("MTF");
        default:
            return QStringLiteral("CNC");
    }
}

ProductType gtt_product_from_str(const QString& s) {
    const QString u = s.trimmed().toUpper();
    if (u == QLatin1String("MIS") || u == QLatin1String("INTRADAY"))
        return ProductType::Intraday;
    if (u == QLatin1String("NRML") || u == QLatin1String("MARGIN"))
        return ProductType::Margin;
    if (u == QLatin1String("MTF"))
        return ProductType::MTF;
    return ProductType::Delivery;
}

QString encode_gtt_triggers(const QVector<GttTrigger>& triggers) {
    QJsonArray arr;
    for (const auto& t : triggers) {
        QJsonObject o;
        o.insert(QStringLiteral("trigger_price"), t.trigger_price);
        o.insert(QStringLiteral("limit_price"), t.limit_price);
        o.insert(QStringLiteral("quantity"), t.quantity);
        o.insert(QStringLiteral("side"), t.side == OrderSide::Sell ? QStringLiteral("sell") : QStringLiteral("buy"));
        o.insert(QStringLiteral("order_type"),
                 t.order_type == OrderType::Market ? QStringLiteral("market") : QStringLiteral("limit"));
        o.insert(QStringLiteral("product"), gtt_product_to_str(t.product));
        arr.append(o);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QVector<GttTrigger> decode_gtt_triggers(const QString& json) {
    QVector<GttTrigger> out;
    const QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array();
    out.reserve(arr.size());
    for (const QJsonValue& v : arr) {
        if (!v.isObject())
            continue;
        const QJsonObject o = v.toObject();
        GttTrigger t;
        t.trigger_price = o.value(QStringLiteral("trigger_price")).toDouble();
        t.limit_price = o.value(QStringLiteral("limit_price")).toDouble();
        t.quantity = o.value(QStringLiteral("quantity")).toDouble();
        t.side = o.value(QStringLiteral("side")).toString().compare(QLatin1String("sell"), Qt::CaseInsensitive) == 0
                     ? OrderSide::Sell
                     : OrderSide::Buy;
        t.order_type =
            o.value(QStringLiteral("order_type")).toString().compare(QLatin1String("market"), Qt::CaseInsensitive) == 0
                ? OrderType::Market
                : OrderType::Limit;
        t.product = gtt_product_from_str(o.value(QStringLiteral("product")).toString());
        out.append(t);
    }
    return out;
}

PaperTradingRepository::PtGttRow map_gtt_row(QSqlQuery& q) {
    PaperTradingRepository::PtGttRow row;
    row.order.gtt_id = q.value(0).toString();
    row.portfolio_id = q.value(1).toString();
    row.order.symbol = q.value(2).toString();
    row.order.exchange = q.value(3).toString();
    row.order.type = gtt_type_from_str(q.value(4).toString());
    row.order.last_price = q.value(5).toDouble();
    row.order.status = q.value(6).toString();
    row.order.triggers = decode_gtt_triggers(q.value(7).toString());
    row.triggered_leg_index = q.value(8).isNull() ? -1 : q.value(8).toInt();
    row.triggered_order_id = q.value(9).toString();
    row.order.created_at = q.value(10).toString();
    row.order.updated_at = q.value(11).toString();
    return row;
}

} // namespace

Result<void> PaperTradingRepository::insert_gtt(const QString& portfolio_id, const GttOrder& gtt) {
    const QString status = gtt.status.isEmpty() ? QStringLiteral("active") : gtt.status;
    return exec_write("INSERT INTO pt_gtt_orders (id, portfolio_id, symbol, exchange, gtt_type, last_price, status, "
                      "triggers_json, triggered_order_id, created_at, updated_at) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, '', ?, ?)",
                      {gtt_non_null(gtt.gtt_id), gtt_non_null(portfolio_id), gtt_non_null(gtt.symbol),
                       gtt_non_null(gtt.exchange), gtt_type_to_str(gtt.type), gtt.last_price, status,
                       encode_gtt_triggers(gtt.triggers), gtt_non_null(gtt.created_at), gtt_non_null(gtt.updated_at)});
}

Result<PaperTradingRepository::PtGttRow> PaperTradingRepository::get_gtt(const QString& gtt_id) {
    auto r = db().execute(QStringLiteral("SELECT %1 FROM pt_gtt_orders WHERE id = ?").arg(QLatin1String(kGttCols)),
                          {gtt_id});
    if (r.is_err())
        return Result<PtGttRow>::err(r.error());
    auto& q = r.value();
    if (!q.next())
        return Result<PtGttRow>::err("GTT order not found");
    return Result<PtGttRow>::ok(map_gtt_row(q));
}

Result<QVector<PaperTradingRepository::PtGttRow>> PaperTradingRepository::list_gtts(const QString& portfolio_id,
                                                                                    const QString& status) {
    auto r = status.isEmpty()
                 ? db().execute(
                       QStringLiteral("SELECT %1 FROM pt_gtt_orders WHERE portfolio_id = ? ORDER BY created_at DESC")
                           .arg(QLatin1String(kGttCols)),
                       {portfolio_id})
                 : db().execute(QStringLiteral("SELECT %1 FROM pt_gtt_orders WHERE portfolio_id = ? AND status = ? "
                                               "ORDER BY created_at DESC")
                                    .arg(QLatin1String(kGttCols)),
                                {portfolio_id, status});
    if (r.is_err())
        return Result<QVector<PtGttRow>>::err(r.error());
    QVector<PtGttRow> out;
    auto& q = r.value();
    while (q.next())
        out.append(map_gtt_row(q));
    return Result<QVector<PtGttRow>>::ok(std::move(out));
}

Result<QVector<PaperTradingRepository::PtGttRow>> PaperTradingRepository::list_active_gtts(const QString& portfolio_id,
                                                                                           const QString& symbol) {
    auto r = symbol.isEmpty()
                 ? db().execute(QStringLiteral("SELECT %1 FROM pt_gtt_orders WHERE portfolio_id = ? "
                                               "AND status = 'active' ORDER BY created_at ASC")
                                    .arg(QLatin1String(kGttCols)),
                                {portfolio_id})
                 : db().execute(QStringLiteral("SELECT %1 FROM pt_gtt_orders WHERE portfolio_id = ? "
                                               "AND symbol = ? AND status = 'active' ORDER BY created_at ASC")
                                    .arg(QLatin1String(kGttCols)),
                                {portfolio_id, symbol});
    if (r.is_err())
        return Result<QVector<PtGttRow>>::err(r.error());
    QVector<PtGttRow> out;
    auto& q = r.value();
    while (q.next())
        out.append(map_gtt_row(q));
    return Result<QVector<PtGttRow>>::ok(std::move(out));
}

Result<void> PaperTradingRepository::update_gtt(const QString& gtt_id, const QString& portfolio_id,
                                                const GttOrder& gtt) {
    return exec_write("UPDATE pt_gtt_orders SET symbol = ?, exchange = ?, gtt_type = ?, last_price = ?, "
                      "triggers_json = ?, updated_at = ? WHERE id = ? AND portfolio_id = ? AND status = 'active'",
                      {gtt_non_null(gtt.symbol), gtt_non_null(gtt.exchange), gtt_type_to_str(gtt.type), gtt.last_price,
                       encode_gtt_triggers(gtt.triggers), gtt_non_null(gtt.updated_at), gtt_id, portfolio_id});
}

Result<bool> PaperTradingRepository::claim_gtt_trigger(const QString& gtt_id, int leg_index,
                                                       const QString& updated_at) {
    auto r = db().execute(
        QStringLiteral("UPDATE pt_gtt_orders SET status = 'triggered', triggered_leg_index = ?, updated_at = ? "
                       "WHERE id = ? AND status = 'active'"),
        {leg_index, gtt_non_null(updated_at), gtt_id});
    if (r.is_err())
        return Result<bool>::err(r.error());
    return Result<bool>::ok(r.value().numRowsAffected() == 1);
}

Result<void> PaperTradingRepository::set_gtt_triggered_order(const QString& gtt_id, const QString& order_id,
                                                             const QString& updated_at) {
    return exec_write("UPDATE pt_gtt_orders SET triggered_order_id = ?, updated_at = ? WHERE id = ?",
                      {gtt_non_null(order_id), gtt_non_null(updated_at), gtt_id});
}

Result<bool> PaperTradingRepository::cancel_gtt(const QString& gtt_id, const QString& portfolio_id,
                                                const QString& updated_at) {
    auto r = db().execute(QStringLiteral("UPDATE pt_gtt_orders SET status = 'cancelled', updated_at = ? "
                                         "WHERE id = ? AND portfolio_id = ? AND status = 'active'"),
                          {gtt_non_null(updated_at), gtt_id, portfolio_id});
    if (r.is_err())
        return Result<bool>::err(r.error());
    return Result<bool>::ok(r.value().numRowsAffected() == 1);
}

Result<void> PaperTradingRepository::cancel_all_gtts(const QString& portfolio_id, const QString& updated_at) {
    return exec_write("UPDATE pt_gtt_orders SET status = 'cancelled', updated_at = ? "
                      "WHERE portfolio_id = ? AND status = 'active'",
                      {gtt_non_null(updated_at), portfolio_id});
}

Result<void> PaperTradingRepository::delete_all_gtts(const QString& portfolio_id) {
    return exec_write("DELETE FROM pt_gtt_orders WHERE portfolio_id = ?", {portfolio_id});
}

} // namespace fincept
