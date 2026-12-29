// src/algo_engine/PositionManager.cpp
#include "algo_engine/PositionManager.h"

#include "algo_engine/AlgoLegJson.h"
#include "core/logging/Logger.h"

#include <QDate>
#include <QDateTime>
#include <QMutexLocker>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace fincept::algo {

namespace {
// Fractional quantities add up with floating error: this little left over means nothing is left.
bool pm_is_flat(double left, double before) {
    return left <= 1e-9 * std::max(1.0, before);
}
} // namespace

PositionManager::PositionManager(const QString& deployment_id, double stop_loss_pct, double take_profit_pct,
                                 double trailing_stop_pct, double max_order_value, double max_daily_loss)
    : deployment_id_(deployment_id),
      stop_loss_pct_(stop_loss_pct),
      take_profit_pct_(take_profit_pct),
      trailing_stop_pct_(trailing_stop_pct),
      max_order_value_(max_order_value),
      max_daily_loss_(max_daily_loss) {
    risk_.day_start_epoch = QDateTime::currentMSecsSinceEpoch();
}

std::optional<AlgoOrderSignal> PositionManager::check_risk(double current_price) {
    QMutexLocker lock(&mutex_);

    // ── Multi-leg basket branch (P3) ────────────────────────────────────────
    // Entered ONLY when legs are active. Single-position logic below is UNCHANGED.
    if (multi_leg_) {
        if (legs_.isEmpty())
            return std::nullopt;

        // The loss limits count what the basket cost to open, like the single position's; the
        // stop, target and trailing percentages are price moves.
        const double basket_move = basket_move_locked();
        const double basket_pnl = basket_move - basket_fees_;

        double basket_pnl_pct = basket_entry_value_ > 1e-10 ? basket_move / basket_entry_value_ * 100.0 : 0;

        // Drawdown tracking includes the open basket's marks.
        {
            const double equity = metrics_.total_pnl + basket_pnl;
            if (equity > risk_.peak_equity)
                risk_.peak_equity = equity;
            risk_.max_drawdown = std::max(risk_.max_drawdown, risk_.peak_equity - equity);
            metrics_.max_drawdown = risk_.max_drawdown;
        }

        // Daily loss limit — realized today PLUS what the open basket lost today
        // (it used to wait for the loss to be realized, so an open position could run
        // far past the limit before anything happened).
        if (max_daily_loss_ > 0 &&
            risk_.daily_pnl + basket_pnl - risk_.day_start_unrealized <= -std::abs(max_daily_loss_)) {
            risk_.paused_by_loss_limit = true;
            risk_.halt_reason = QStringLiteral("daily_loss_limit");
            sync_risk_metrics_locked();
            AlgoOrderSignal sig;
            sig.deployment_id = deployment_id_;
            sig.reason = "daily_loss_limit";
            return sig;
        }

        // Max drawdown limit (realized + unrealized from the running peak).
        if (max_drawdown_limit_ > 0 && risk_.peak_equity - (metrics_.total_pnl + basket_pnl) >= max_drawdown_limit_) {
            risk_.halted_by_drawdown = true;
            risk_.halt_reason = QStringLiteral("max_drawdown_limit");
            sync_risk_metrics_locked();
            AlgoOrderSignal sig;
            sig.deployment_id = deployment_id_;
            sig.reason = "max_drawdown_limit";
            return sig;
        }

        // Stop loss
        if (stop_loss_pct_ > 0 && basket_pnl_pct <= -std::abs(stop_loss_pct_)) {
            AlgoOrderSignal sig;
            sig.deployment_id = deployment_id_;
            sig.reason = "stop_loss";
            return sig;
        }

        // Take profit
        if (take_profit_pct_ > 0 && basket_pnl_pct >= std::abs(take_profit_pct_)) {
            AlgoOrderSignal sig;
            sig.deployment_id = deployment_id_;
            sig.reason = "take_profit";
            return sig;
        }

        // Trailing stop — track peak basket P&L
        if (trailing_stop_pct_ > 0) {
            if (basket_move > basket_peak_pnl_)
                basket_peak_pnl_ = basket_move;
            double peak_pct = basket_entry_value_ > 1e-10 ? basket_peak_pnl_ / basket_entry_value_ * 100.0 : 0;
            if (peak_pct - basket_pnl_pct >= trailing_stop_pct_) {
                AlgoOrderSignal sig;
                sig.deployment_id = deployment_id_;
                sig.reason = "trailing_stop";
                return sig;
            }
        }

        return std::nullopt;
    }
    // ── End multi-leg branch ────────────────────────────────────────────────

    if (position_.side == PositionSide::None)
        return std::nullopt;

    // Daily loss limit — realized today PLUS what the open position lost today (net of
    // its entry fees). A position carried overnight counts from where it stood when the
    // day began: yesterday's gain must not hide today's loss, nor yesterday's loss use
    // up today's limit.
    if (max_daily_loss_ > 0 &&
        risk_.daily_pnl + position_.unrealized_pnl - risk_.day_start_unrealized <= -std::abs(max_daily_loss_)) {
        risk_.paused_by_loss_limit = true;
        risk_.halt_reason = QStringLiteral("daily_loss_limit");
        sync_risk_metrics_locked();
        AlgoOrderSignal sig;
        sig.deployment_id = deployment_id_;
        sig.side = (position_.side == PositionSide::Long) ? "SELL" : "BUY";
        sig.quantity = position_.quantity;
        sig.reason = "daily_loss_limit";
        return sig;
    }

    // Max drawdown limit: realized + unrealized P&L this far below its running peak.
    if (max_drawdown_limit_ > 0 &&
        risk_.peak_equity - (metrics_.total_pnl + position_.unrealized_pnl) >= max_drawdown_limit_) {
        risk_.halted_by_drawdown = true;
        risk_.halt_reason = QStringLiteral("max_drawdown_limit");
        sync_risk_metrics_locked();
        AlgoOrderSignal sig;
        sig.deployment_id = deployment_id_;
        sig.side = (position_.side == PositionSide::Long) ? "SELL" : "BUY";
        sig.quantity = position_.quantity;
        sig.reason = "max_drawdown_limit";
        return sig;
    }

    double pnl_pct = 0;
    if (position_.side == PositionSide::Long && position_.entry_price > 1e-10)
        pnl_pct = (current_price - position_.entry_price) / position_.entry_price * 100.0;
    else if (position_.side == PositionSide::Short && position_.entry_price > 1e-10)
        pnl_pct = (position_.entry_price - current_price) / position_.entry_price * 100.0;

    // Stop loss
    if (stop_loss_pct_ > 0 && pnl_pct <= -std::abs(stop_loss_pct_)) {
        AlgoOrderSignal sig;
        sig.deployment_id = deployment_id_;
        sig.side = (position_.side == PositionSide::Long) ? "SELL" : "BUY";
        sig.quantity = position_.quantity;
        sig.reason = "stop_loss";
        return sig;
    }

    // Take profit
    if (take_profit_pct_ > 0 && pnl_pct >= std::abs(take_profit_pct_)) {
        AlgoOrderSignal sig;
        sig.deployment_id = deployment_id_;
        sig.side = (position_.side == PositionSide::Long) ? "SELL" : "BUY";
        sig.quantity = position_.quantity;
        sig.reason = "take_profit";
        return sig;
    }

    // Trailing stop: this many percent off the BEST PRICE since entry, as in the backtest
    // (BacktestEngine). It used to be percentage points of the entry price, so a live
    // position left at another price than its own backtest did.
    if (trailing_stop_pct_ > 0) {
        if (position_.side == PositionSide::Long) {
            if (current_price > position_.highest_since_entry)
                position_.highest_since_entry = current_price;
            if (current_price <= position_.highest_since_entry * (1.0 - trailing_stop_pct_ / 100.0)) {
                AlgoOrderSignal sig;
                sig.deployment_id = deployment_id_;
                sig.side = "SELL";
                sig.quantity = position_.quantity;
                sig.reason = "trailing_stop";
                return sig;
            }
        } else {
            if (current_price < position_.lowest_since_entry || position_.lowest_since_entry < 1e-10)
                position_.lowest_since_entry = current_price;
            if (current_price >= position_.lowest_since_entry * (1.0 + trailing_stop_pct_ / 100.0)) {
                AlgoOrderSignal sig;
                sig.deployment_id = deployment_id_;
                sig.side = "BUY";
                sig.quantity = position_.quantity;
                sig.reason = "trailing_stop";
                return sig;
            }
        }
    }

    return std::nullopt;
}

void PositionManager::record_entry(PositionSide side, double qty, double price, int64_t time_ms, double fees) {
    QMutexLocker lock(&mutex_);
    Q_ASSERT(!multi_leg_); // invariant: single-leg path must not be called while a basket is active
    if (side == PositionSide::None || !(qty > 0))
        return; // nothing was filled
    double fill_fees = std::max(0.0, fees);
    if (position_.side != PositionSide::None && position_.side != side) {
        // The broker nets an opposite fill: it closes what is held before it opens anything.
        const double closing = std::min(qty, position_.quantity);
        const double closing_fees = fill_fees * closing / qty;
        close_part_locked(closing, price, time_ms, closing_fees);
        if (pm_is_flat(qty - closing, qty))
            return;
        qty -= closing;
        fill_fees -= closing_fees;
    }
    metrics_.total_fees += fill_fees;
    metrics_.last_trade_time = time_ms;
    if (position_.side == side) {
        // More of the same position (an entry filled in parts): still one trade of the day.
        const double total = position_.quantity + qty;
        position_.entry_price = (position_.entry_price * position_.quantity + price * qty) / total;
        position_.quantity = total;
        position_.entry_fees += fill_fees;
        position_.highest_since_entry = std::max(position_.highest_since_entry, price);
        position_.lowest_since_entry = std::min(position_.lowest_since_entry, price);
    } else {
        position_ = AlgoPosition{};
        position_.side = side;
        position_.quantity = qty;
        position_.entry_price = price;
        position_.entry_time = time_ms;
        position_.entry_fees = fill_fees;
        position_.highest_since_entry = price;
        position_.lowest_since_entry = price;
        risk_.day_start_unrealized = 0;
        ++risk_.trades_today;
    }
    // The entry fees are already spent: the position starts that far under water.
    position_.unrealized_pnl = unrealized_at_locked(price);
    sync_position_metrics_locked();
    sync_risk_metrics_locked();
}

double PositionManager::record_exit(double qty, double price, int64_t time_ms, double fees) {
    QMutexLocker lock(&mutex_);
    return close_part_locked(qty, price, time_ms, fees);
}

double PositionManager::close_part_locked(double qty, double price, int64_t time_ms, double fees) {
    last_exit_gross_ = 0;
    if (position_.side == PositionSide::None || !(qty > 0))
        return 0; // nothing held, nothing closed
    const double held = position_.quantity;
    const double closed = std::min(qty, held);
    const double share = held > 0 ? closed / held : 1.0;
    const double dir = position_.side == PositionSide::Long ? 1.0 : -1.0;
    const double gross = (price - position_.entry_price) * closed * dir;
    // Entry fees in proportion to the quantity closed (a partial fill closes part).
    const double entry_fees = position_.entry_fees * share;
    const double exit_fees = std::max(0.0, fees);
    const double pnl = gross - entry_fees - exit_fees;
    last_exit_gross_ = gross;

    metrics_.total_fees += exit_fees;
    metrics_.last_trade_time = time_ms;
    realize_locked(pnl, share);
    position_.realized_pnl += pnl;

    if (pm_is_flat(held - closed, held)) {
        // One round trip is one trade, however many fills closed it.
        count_round_trip_locked(position_.realized_pnl);
        go_flat_locked();
    } else {
        position_.quantity = held - closed;
        position_.entry_fees -= entry_fees;
        position_.unrealized_pnl = unrealized_at_locked(price);
    }
    sync_position_metrics_locked();
    update_drawdown();
    latch_daily_loss_if_breached();
    sync_risk_metrics_locked();
    return pnl;
}

void PositionManager::realize_locked(double pnl, double share) {
    metrics_.total_pnl += pnl;
    const double before_today = risk_.day_start_unrealized * share;
    risk_.daily_pnl += pnl - before_today;
    risk_.day_start_unrealized -= before_today;
}

void PositionManager::count_round_trip_locked(double pnl) {
    metrics_.total_trades++;
    if (pnl > 0)
        metrics_.winning_trades++;
    else if (pnl < 0)
        metrics_.losing_trades++;
    metrics_.win_rate = static_cast<double>(metrics_.winning_trades) / metrics_.total_trades * 100.0;
}

void PositionManager::go_flat_locked() {
    position_ = AlgoPosition{};
    legs_.clear();
    multi_leg_ = false;
    basket_entry_value_ = 0;
    basket_peak_pnl_ = 0;
    basket_fees_ = 0;
    risk_.day_start_unrealized = 0;
}

void PositionManager::keep_only(double qty) {
    QMutexLocker lock(&mutex_);
    const double unrealized_before = multi_leg_ ? metrics_.unrealized_pnl : position_.unrealized_pnl;
    const double held = multi_leg_ ? 0.0 : position_.quantity;
    const double keep = std::clamp(qty, 0.0, held);
    if (pm_is_flat(keep, held)) {
        // The parts this deployment closed itself are a finished trade.
        if (position_.realized_pnl != 0)
            count_round_trip_locked(position_.realized_pnl);
        go_flat_locked();
    } else {
        const double share = keep / held;
        position_.quantity = keep;
        position_.entry_fees *= share;
        position_.unrealized_pnl *= share;
        risk_.day_start_unrealized *= share;
    }
    // The part that is gone took its unrealized P&L with it: neither a drawdown nor a recovery.
    risk_.peak_equity += position_.unrealized_pnl - unrealized_before;
    sync_position_metrics_locked();
    sync_risk_metrics_locked();
}

double PositionManager::unrealized_at_locked(double price) const {
    if (position_.side == PositionSide::None)
        return 0;
    const double dir = position_.side == PositionSide::Long ? 1.0 : -1.0;
    return (price - position_.entry_price) * position_.quantity * dir - position_.entry_fees;
}

double PositionManager::basket_move_locked() const {
    double move = 0;
    for (const auto& leg : legs_)
        move += leg.unrealized_pnl;
    return move;
}

void PositionManager::sync_position_metrics_locked() {
    if (multi_leg_) {
        double total_qty = 0;
        for (const auto& leg : std::as_const(legs_))
            total_qty += leg.quantity;
        metrics_.current_position_side = QStringLiteral("BASKET");
        metrics_.current_position_qty = total_qty;
        metrics_.current_position_entry = 0;
        metrics_.unrealized_pnl = basket_move_locked() - basket_fees_;
        return;
    }
    metrics_.current_position_side = position_side_to_string(position_.side);
    metrics_.current_position_qty = position_.quantity;
    metrics_.current_position_entry = position_.entry_price;
    metrics_.unrealized_pnl = position_.unrealized_pnl;
}

void PositionManager::count_orders(int filled) {
    QMutexLocker lock(&mutex_);
    risk_.orders_today += std::max(0, filled);
    sync_risk_metrics_locked();
}

double PositionManager::last_exit_gross() const {
    QMutexLocker lock(&mutex_);
    return last_exit_gross_;
}

void PositionManager::set_max_drawdown_limit(double limit) {
    QMutexLocker lock(&mutex_);
    max_drawdown_limit_ = std::max(0.0, limit);
}

void PositionManager::sync_risk_metrics_locked() {
    metrics_.daily_pnl = risk_.daily_pnl;
    metrics_.trades_today = risk_.trades_today;
    metrics_.orders_today = risk_.orders_today;
    metrics_.risk_halted = risk_.paused_by_loss_limit || risk_.halted_by_drawdown;
    metrics_.halt_reason = metrics_.risk_halted ? risk_.halt_reason : QString();
    metrics_.max_drawdown = risk_.max_drawdown;
}

void PositionManager::restore_risk_state(const RiskState& state, int today_key, double total_fees,
                                         double last_unrealized) {
    QMutexLocker lock(&mutex_);
    metrics_.total_fees = std::max(0.0, total_fees);
    if (state.peak_equity > risk_.peak_equity)
        risk_.peak_equity = state.peak_equity;
    risk_.halted_by_drawdown = state.halted_by_drawdown;
    // The daily figures only carry over within the same exchange trading day; a
    // restart on a new day starts clean (as the day rollover would have).
    if (state.day_key > 0 && today_key > 0 && state.day_key == today_key) {
        risk_.day_key = state.day_key;
        risk_.daily_pnl = state.daily_pnl;
        risk_.trades_today = state.trades_today;
        // Not in this older record. Every position opened was an order.
        risk_.orders_today = std::max(state.orders_today, state.trades_today);
        risk_.paused_by_loss_limit = state.paused_by_loss_limit;
        risk_.day_start_unrealized = state.day_start_unrealized;
    } else {
        risk_.day_key = today_key;
        risk_.day_start_unrealized = last_unrealized;
    }
    if (risk_.halted_by_drawdown || risk_.paused_by_loss_limit)
        risk_.halt_reason = state.halt_reason;
    latch_daily_loss_if_breached();
    sync_risk_metrics_locked();
}

void PositionManager::clear_halts() {
    QMutexLocker lock(&mutex_);
    const int orders_today = risk_.orders_today; // a new budget, but they were filled all the same
    reset_daily_locked();
    risk_.orders_today = orders_today;
    risk_.halted_by_drawdown = false;
    risk_.halt_reason.clear();
    // Re-base the drawdown peak on where the P&L is now, or the limit trips again
    // on the next tick.
    risk_.peak_equity = metrics_.total_pnl + (multi_leg_ ? metrics_.unrealized_pnl : position_.unrealized_pnl);
    sync_risk_metrics_locked();
}

// The daily-loss halt used to be raised only from check_risk() while a position was
// open. A realized loss that breaches the limit closes the position, so check_risk()
// then returns early (no position) and never sees the breach — the runner stayed
// un-latched, took one MORE entry, and only halted when that fresh position's next
// tick tripped the check (an extra round trip beyond the configured loss limit).
// Latching on the realizing exit itself closes that hole. Caller holds mutex_.
void PositionManager::latch_daily_loss_if_breached() {
    if (max_daily_loss_ > 0 && risk_.daily_pnl <= -std::abs(max_daily_loss_)) {
        risk_.paused_by_loss_limit = true;
        if (risk_.halt_reason.isEmpty())
            risk_.halt_reason = QStringLiteral("daily_loss_limit");
    }
}

void PositionManager::restore_state(PositionSide side, double qty, double entry_price, double total_pnl,
                                    int total_trades, double win_rate, double max_drawdown) {
    QMutexLocker lock(&mutex_);
    position_ = AlgoPosition{};
    if (side != PositionSide::None && qty > 0) {
        position_.side = side;
        position_.quantity = qty;
        position_.entry_price = entry_price;
        position_.highest_since_entry = entry_price; // the best price so far was not saved
        position_.lowest_since_entry = entry_price;
    }

    metrics_.total_pnl = total_pnl;
    metrics_.total_trades = total_trades;
    metrics_.win_rate = win_rate;
    metrics_.winning_trades = static_cast<int>(std::lround(win_rate * total_trades / 100.0));
    metrics_.losing_trades = total_trades - metrics_.winning_trades;
    if (metrics_.losing_trades < 0)
        metrics_.losing_trades = 0;
    metrics_.max_drawdown = max_drawdown;
    sync_position_metrics_locked();

    risk_.max_drawdown = max_drawdown;
    risk_.peak_equity = total_pnl > 0 ? total_pnl : 0;
}

void PositionManager::set_legs_locked(const QVector<fincept::algo::AlgoLegPosition>& legs) {
    go_flat_locked();
    if (legs.isEmpty())
        return;
    legs_ = legs;
    multi_leg_ = true;
    for (const auto& leg : std::as_const(legs_)) {
        basket_entry_value_ += std::abs(leg.entry_price * leg.quantity); // denominator of the percentages
        basket_fees_ += std::max(0.0, leg.entry_fees);
    }
}

void PositionManager::restore_legs(const QVector<fincept::algo::AlgoLegPosition>& legs) {
    QMutexLocker lock(&mutex_);
    set_legs_locked(legs);
    sync_position_metrics_locked();
}

QJsonObject PositionManager::to_json() const {
    QMutexLocker lock(&mutex_);
    QJsonObject o;
    o["v"] = 1;
    if (position_.side != PositionSide::None) {
        QJsonObject p;
        p["side"] = position_side_to_string(position_.side);
        p["qty"] = position_.quantity;
        p["entry"] = position_.entry_price;
        p["entry_ms"] = static_cast<double>(position_.entry_time);
        p["fees"] = position_.entry_fees;
        p["unrealized"] = position_.unrealized_pnl;
        p["high"] = position_.highest_since_entry;
        p["low"] = position_.lowest_since_entry;
        p["realized"] = position_.realized_pnl;
        o["position"] = p;
    }
    if (multi_leg_) {
        QJsonObject b;
        b["legs"] = algo_legs_to_json(legs_);
        b["peak"] = basket_peak_pnl_;
        o["basket"] = b;
    }
    QJsonObject t;
    t["pnl"] = metrics_.total_pnl;
    t["fees"] = metrics_.total_fees;
    t["trades"] = metrics_.total_trades;
    t["wins"] = metrics_.winning_trades;
    t["losses"] = metrics_.losing_trades;
    t["price"] = metrics_.current_price;
    t["last_trade_ms"] = static_cast<double>(metrics_.last_trade_time);
    o["totals"] = t;
    QJsonObject r;
    r["day"] = risk_.day_key;
    r["daily_pnl"] = risk_.daily_pnl;
    r["day_start_unrealized"] = risk_.day_start_unrealized;
    r["trades_today"] = risk_.trades_today;
    r["orders_today"] = risk_.orders_today;
    r["loss_halt"] = risk_.paused_by_loss_limit;
    r["drawdown_halt"] = risk_.halted_by_drawdown;
    r["halt_reason"] = risk_.halt_reason;
    r["peak"] = risk_.peak_equity;
    r["max_drawdown"] = risk_.max_drawdown;
    o["risk"] = r;
    return o;
}

bool PositionManager::restore(const QJsonObject& state, int today_key) {
    const QJsonObject t = state.value(QStringLiteral("totals")).toObject();
    const QJsonObject r = state.value(QStringLiteral("risk")).toObject();
    if (t.isEmpty() || r.isEmpty())
        return false;
    QMutexLocker lock(&mutex_);
    const QJsonObject b = state.value(QStringLiteral("basket")).toObject();
    set_legs_locked(algo_legs_from_json(b.value(QStringLiteral("legs")).toArray()));
    basket_peak_pnl_ = b.value(QStringLiteral("peak")).toDouble();

    const QJsonObject p = state.value(QStringLiteral("position")).toObject();
    const QString side = p.value(QStringLiteral("side")).toString();
    const double qty = p.value(QStringLiteral("qty")).toDouble();
    if (!multi_leg_ && (side == QLatin1String("LONG") || side == QLatin1String("SHORT")) && qty > 0) {
        position_.side = side == QLatin1String("LONG") ? PositionSide::Long : PositionSide::Short;
        position_.quantity = qty;
        position_.entry_price = p.value(QStringLiteral("entry")).toDouble();
        position_.entry_time = static_cast<int64_t>(p.value(QStringLiteral("entry_ms")).toDouble());
        position_.entry_fees = p.value(QStringLiteral("fees")).toDouble();
        position_.unrealized_pnl = p.value(QStringLiteral("unrealized")).toDouble();
        position_.highest_since_entry = p.value(QStringLiteral("high")).toDouble(position_.entry_price);
        position_.lowest_since_entry = p.value(QStringLiteral("low")).toDouble(position_.entry_price);
        position_.realized_pnl = p.value(QStringLiteral("realized")).toDouble();
    }

    metrics_ = AlgoMetrics{};
    metrics_.total_pnl = t.value(QStringLiteral("pnl")).toDouble();
    metrics_.total_fees = t.value(QStringLiteral("fees")).toDouble();
    metrics_.total_trades = t.value(QStringLiteral("trades")).toInt();
    metrics_.winning_trades = t.value(QStringLiteral("wins")).toInt();
    metrics_.losing_trades = t.value(QStringLiteral("losses")).toInt();
    metrics_.win_rate =
        metrics_.total_trades > 0 ? static_cast<double>(metrics_.winning_trades) / metrics_.total_trades * 100.0 : 0;
    metrics_.current_price = t.value(QStringLiteral("price")).toDouble();
    metrics_.last_trade_time = static_cast<int64_t>(t.value(QStringLiteral("last_trade_ms")).toDouble());
    sync_position_metrics_locked();

    risk_.peak_equity = r.value(QStringLiteral("peak")).toDouble();
    risk_.max_drawdown = r.value(QStringLiteral("max_drawdown")).toDouble();
    risk_.halted_by_drawdown = r.value(QStringLiteral("drawdown_halt")).toBool();
    risk_.day_key = r.value(QStringLiteral("day")).toInt();
    risk_.daily_pnl = r.value(QStringLiteral("daily_pnl")).toDouble();
    risk_.day_start_unrealized = r.value(QStringLiteral("day_start_unrealized")).toDouble();
    risk_.trades_today = r.value(QStringLiteral("trades_today")).toInt();
    risk_.orders_today = r.value(QStringLiteral("orders_today")).toInt();
    risk_.paused_by_loss_limit = r.value(QStringLiteral("loss_halt")).toBool();
    risk_.halt_reason = r.value(QStringLiteral("halt_reason")).toString();
    if (risk_.day_key <= 0 || today_key <= 0 || risk_.day_key != today_key) {
        // Another trading day: it starts clean, from the last value the position was seen at.
        risk_.day_key = today_key;
        reset_daily_locked();
    }
    latch_daily_loss_if_breached();
    sync_risk_metrics_locked();
    return true;
}

void PositionManager::update_price(double price) {
    QMutexLocker lock(&mutex_);
    metrics_.current_price = price;
    // Mark-to-market net of the entry fees already paid.
    position_.unrealized_pnl = unrealized_at_locked(price);
    sync_position_metrics_locked();
    if (position_.side != PositionSide::None)
        update_drawdown();
}

// Drawdown of realized + UNREALIZED P&L from its running peak. It used to be
// measured on realized P&L at exits only, so an open position's slide never
// showed up until (and unless) it was closed.
void PositionManager::update_drawdown() {
    const double unrealized = multi_leg_ ? metrics_.unrealized_pnl : position_.unrealized_pnl;
    const double equity = metrics_.total_pnl + unrealized;
    if (equity > risk_.peak_equity)
        risk_.peak_equity = equity;
    const double dd = risk_.peak_equity - equity;
    if (dd > risk_.max_drawdown)
        risk_.max_drawdown = dd;
    metrics_.max_drawdown = risk_.max_drawdown;
}

bool PositionManager::has_position() const {
    QMutexLocker lock(&mutex_);
    return position_.side != PositionSide::None;
}

bool PositionManager::is_paused() const {
    QMutexLocker lock(&mutex_);
    return risk_.paused_by_loss_limit || risk_.halted_by_drawdown;
}

bool PositionManager::validate_order_value(double qty, double price) const {
    return validate_order_notional(qty * price);
}

bool PositionManager::validate_order_notional(double notional) const {
    if (max_order_value_ <= 0)
        return true;
    return std::abs(notional) <= max_order_value_;
}

AlgoPosition PositionManager::position() const {
    QMutexLocker lock(&mutex_);
    return position_;
}

AlgoMetrics PositionManager::metrics() const {
    QMutexLocker lock(&mutex_);
    return metrics_;
}

RiskState PositionManager::risk_state() const {
    QMutexLocker lock(&mutex_);
    return risk_;
}

void PositionManager::reset_daily_locked() {
    risk_.daily_pnl = 0;
    // The day (or the budget a manual resume grants) starts where the position stands now.
    risk_.day_start_unrealized = metrics_.unrealized_pnl;
    risk_.paused_by_loss_limit = false;
    risk_.trades_today = 0;
    risk_.orders_today = 0;
    if (!risk_.halted_by_drawdown)
        risk_.halt_reason.clear();
    risk_.day_start_epoch = QDateTime::currentMSecsSinceEpoch();
    sync_risk_metrics_locked();
}

bool PositionManager::reset_daily_if_new_day(int exchange_day_key) {
    QMutexLocker lock(&mutex_);
    if (exchange_day_key <= 0)
        return false;
    if (risk_.day_key <= 0) {
        risk_.day_key = exchange_day_key; // first stamp: today is day one
        return false;
    }
    if (exchange_day_key == risk_.day_key)
        return false;
    risk_.day_key = exchange_day_key;
    reset_daily_locked();
    return true;
}

void PositionManager::reset_daily() {
    QMutexLocker lock(&mutex_);
    reset_daily_locked();
}

bool PositionManager::reset_daily_if_new_day() {
    QMutexLocker lock(&mutex_);
    if (risk_.day_start_epoch <= 0) {
        // Never stamped (restored state / defensive) — adopt today as day one.
        risk_.day_start_epoch = QDateTime::currentMSecsSinceEpoch();
        return false;
    }
    // day_start_epoch is stamped with currentMSecsSinceEpoch(), so the matching
    // trading date is the LOCAL date of that instant. Compare dates, not a fixed
    // 24h window, so the reset lands on the day boundary regardless of when the
    // deployment was started.
    const QDate start_day = QDateTime::fromMSecsSinceEpoch(risk_.day_start_epoch).date();
    if (start_day >= QDate::currentDate())
        return false;
    reset_daily_locked();
    return true;
}

// ── Multi-leg basket methods (P3) ───────────────────────────────────────────

void PositionManager::record_entry_legs(const QVector<fincept::algo::AlgoLegPosition>& legs, int64_t time_ms) {
    QMutexLocker lock(&mutex_);
    Q_ASSERT(position_.side ==
             PositionSide::None); // invariant: multi-leg path must not be called while a single-leg position is open
    if (legs.isEmpty())
        return; // nothing was filled
    set_legs_locked(legs);
    metrics_.total_fees += basket_fees_;
    metrics_.last_trade_time = time_ms;
    ++risk_.trades_today;
    sync_position_metrics_locked();
    sync_risk_metrics_locked();
}

double PositionManager::record_exit_legs(int64_t time_ms, double fees) {
    QMutexLocker lock(&mutex_);
    last_exit_gross_ = 0;
    if (!multi_leg_)
        return 0; // nothing held, nothing closed
    const double gross = basket_move_locked();
    const double exit_fees = std::max(0.0, fees);
    const double pnl = gross - basket_fees_ - exit_fees;
    last_exit_gross_ = gross;

    metrics_.total_fees += exit_fees;
    metrics_.last_trade_time = time_ms;
    realize_locked(pnl, 1.0);
    count_round_trip_locked(pnl);
    go_flat_locked();
    sync_position_metrics_locked();
    update_drawdown();
    latch_daily_loss_if_breached();
    sync_risk_metrics_locked();
    return pnl;
}

void PositionManager::update_leg_price(const QString& symbol, double ltp) {
    QMutexLocker lock(&mutex_);
    bool found = false;
    // Two legs may stand on the same contract: every one of them is marked.
    for (auto& leg : legs_) {
        if (leg.symbol == symbol) {
            leg.current_price = ltp;
            leg.unrealized_pnl = (ltp - leg.entry_price) * leg.quantity * leg.side_sign;
            found = true;
        }
    }
    if (!found) // per tick: one line per symbol every 5 minutes
        LOG_WARN_RL("AlgoEngine", QStringLiteral("leg_price:") + symbol, 300000,
                    logf("Leg price update ignored, symbol not in basket", {{"symbol", symbol}}));
    if (multi_leg_)
        sync_position_metrics_locked();
}

bool PositionManager::has_legs() const {
    QMutexLocker lock(&mutex_);
    return multi_leg_ && !legs_.isEmpty();
}

QVector<fincept::algo::AlgoLegPosition> PositionManager::legs() const {
    QMutexLocker lock(&mutex_);
    return legs_;
}

} // namespace fincept::algo
