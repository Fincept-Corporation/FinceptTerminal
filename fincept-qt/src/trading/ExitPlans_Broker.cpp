// ExitPlans_Broker.cpp — the requests to the broker (ExitPlans.h). One at a time for a plan. A request
// is written down before it goes out and its outcome as soon as it is known, on the thread it runs on.

#include "core/logging/Logger.h"
#include "trading/ExitPlansCommon.h"
#include "trading/OrderWatch.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"

#include <QDeadlineTimer>
#include <QThread>

namespace fincept::trading {

namespace {

constexpr int kLostLooks = 3;      // for an order nobody confirmed
constexpr int kMakeWayMs = 60'000; // the longest wait for a request that is at the broker

/// The price step where no instrument list says it: cents, and for currencies as fine as they are written.
double exit_step(const ExitPlan& plan, double price) {
    if (plan.exchange != QLatin1String("FOREX"))
        return price > 0 && price < 1 ? 0.0001 : 0.01;
    int decimals = 2;
    const auto whole = [](double v) { return std::abs(v - std::round(v)) < 1e-4; };
    for (const double level : {plan.stop, plan.target, plan.trail, price}) {
        while (decimals < 6 && !whole(level * std::pow(10.0, decimals)))
            ++decimals;
    }
    return std::pow(10.0, -decimals);
}

/// Worker thread: may read the stored instrument list.
ExitRules exit_rules(const ExitPlan& plan, double price) {
    auto& names = InstrumentService::instance();
    const QString broker_id = AccountManager::instance().get_account(plan.account_id).broker_id;
    if (!names.has_list(broker_id))
        return {.tick = exit_step(plan, price), .option = false, .stop_limit = false, .day_orders = false};
    names.load_from_db_worker(broker_id);
    const auto listing = names.resolve(plan.symbol, broker_id, plan.exchange);
    if (!listing)
        return {};
    return {.tick = listing->tick_size,
            .option = listing->instrument_type == InstrumentType::CE || listing->instrument_type == InstrumentType::PE,
            .stop_limit = true,
            .day_orders = true};
}

/// The broker has `id` for `quantity` of the position.
void exit_taken(ExitPlan& plan, const QString& id, double quantity) {
    plan.asked = 0;
    if (plan.method == ExitMethod::Trigger) {
        plan.orders << id;
        plan.covered += quantity;
    } else {
        plan.orders = {id};
        plan.covered = quantity;
    }
    if (plan.state != ExitState::Taking)
        plan.state = ExitState::Active;
}

ExitPlan without_orders(ExitPlan plan) {
    plan.orders.clear();
    plan.covered = 0;
    return plan;
}

/// Is `order` the exit that went out for `plan` at plan.placed_ms, and never got an answer?
bool lost_exit(const ExitPlan& plan, const BrokerOrderInfo& order) {
    const QString state = order_state(order.status);
    if (order.symbol != plan.symbol || order_side_from_str(order.side) != exit_side(plan) ||
        std::abs(order.quantity - plan.asked) > 1e-6 || state == QLatin1String("rejected") ||
        state == QLatin1String("cancelled") || state == QLatin1String("expired"))
        return false;
    if (const QDateTime placed = QDateTime::fromString(order.timestamp, Qt::ISODate); placed.isValid())
        return placed.toMSecsSinceEpoch() >= plan.placed_ms - kClockSkewMs;
    const auto is = [](double price, double level) { return level > 0 && std::abs(price - level) < 1e-6; };
    return is(order.trigger_price, plan.stop) || is(order.stop_price, plan.stop) || is(order.price, plan.target) ||
           order.order_type.compare(QLatin1String("market"), Qt::CaseInsensitive) == 0;
}

bool lost_trigger(const ExitPlan& plan, const GttOrder& order) {
    if (order.symbol != plan.symbol || order.triggers.isEmpty() ||
        order.status.compare(QLatin1String("active"), Qt::CaseInsensitive) != 0)
        return false;
    return std::all_of(order.triggers.begin(), order.triggers.end(), [&](const GttTrigger& leg) {
        return leg.side == exit_side(plan) && std::abs(leg.quantity - plan.asked) < 1e-6 &&
               (std::abs(leg.trigger_price - plan.stop) < 1e-6 || std::abs(leg.trigger_price - plan.target) < 1e-6);
    });
}

void tell_left(const ExitPlan& plan, const QStringList& orders) {
    if (!orders.isEmpty())
        exit_notify(ExitPlans::tr("Exit order still there: %1").arg(plan.symbol),
                    ExitPlans::tr("%1 could not be cancelled. Cancel it at your broker: it could open a new position.")
                        .arg(orders.join(QStringLiteral(", "))),
                    notifications::NotifLevel::Critical);
}

} // namespace

// ── Turns ───────────────────────────────────────────────────────────────────

QThreadPool& ExitPlans::pool_of(const QString& account_id) {
    QThreadPool*& pool = pools_[account_id];
    if (!pool) {
        pool = new QThreadPool;
        pool->setMaxThreadCount(1);
    }
    return *pool;
}

bool ExitPlans::run(const ExitPlan& before, Work work) {
    quint64 number = 0;
    {
        QMutexLocker lock(&mutex_);
        const auto it = plans_.constFind(before.id);
        if (stopping_ || it == plans_.cend() || it->version != before.version || under_way_.contains(before.id))
            return false;
        number = ++steps_;
        under_way_.insert(before.id, {.number = number});
    }
    missing_since_.remove(before.id); // it may have other orders after this
    pool_of(before.account_id).start([this, number, id = before.id, work = std::move(work)]() {
        ExitPlan was;
        {
            QMutexLocker lock(&mutex_);
            const auto step = under_way_.find(id);
            if (step == under_way_.end() || step->number != number)
                return; // the plan was dropped, or its position is being closed
            step->running = true;
            was = plans_.value(id);
        }
        const bool go = awake(was);
        Outcome outcome = go ? work(was) : Outcome{.plan = was};
        ExitPlan& now = outcome.plan;
        if (!outcome.problem.isEmpty()) {
            now.note = outcome.problem;
            now.netted = now.opened - now.covered; // what has no exit is the user's from now on
            if (now.covered <= kNoQuantity)
                now.state = ExitState::Failed;
        }
        if (now.orders != was.orders && !now.orders.isEmpty())
            now.placed_ms = now_ms();
        if (!keep(now, number)) // dropped meanwhile: what has just been placed goes again
            give_back(now);
        else if (go)
            later([this, was, outcome]() { apply(was, outcome); });
    });
    return true;
}

void ExitPlans::cover_rest(const ExitPlan& plan) {
    run(plan, [this](const ExitPlan& now) { return cover(now); });
}

void ExitPlans::again(const ExitPlan& plan, const QString& why) {
    if (paused(plan.id))
        return;
    run(plan, [this, why](const ExitPlan& now) {
        Outcome outcome = cover_what_is_left(now);
        outcome.why = why;
        return outcome;
    });
}

void ExitPlans::amend(const ExitPlan& now, const ExitPlan& wanted, Move move, double price) {
    run(now, [this, wanted, move, price](const ExitPlan& plan) {
        ExitPlan to = plan;
        to.stop = wanted.stop;
        to.target = wanted.target;
        to.trail = wanted.trail;
        to.method = wanted.method;
        to.state = wanted.state;
        Outcome outcome = move_orders(plan, to, move, price);
        outcome.move = move;
        return outcome;
    });
}

// `gone` of its cover is not at the broker any more, and no trade was seen that explains it. The
// position tells whether it has done its work.
void ExitPlans::explain(const ExitPlan& plan, double gone, const QStringList& waiting, const QString& why) {
    run(plan, [this, gone, waiting, why](const ExitPlan& now) -> Outcome {
        const auto held = still_held(now);
        if (!held)
            return {.plan = now, .unread = true};
        ExitPlan left = now;
        left.netted += gone;
        left.covered = std::max(0.0, left.covered - gone);
        left.orders = waiting;
        if (left.covered <= kNoQuantity)
            left.state = ExitState::Waiting;
        const bool open = std::min(now.covered, *held) > left.covered + kNoQuantity;
        return {.plan = left, .lost = open ? why : QString()};
    });
}

// Other orders have sold part of the position: only `left` is still to be covered.
void ExitPlans::shrink(const ExitPlan& plan, double left) {
    run(plan, [this, left](const ExitPlan& now) -> Outcome {
        ExitPlan rest = now;
        rest.netted += now.covered - left;
        if (now.method == ExitMethod::Resting && left > kNoQuantity)
            return resize(rest, left);
        // A trigger order cannot be made smaller everywhere: the rest gets a new one.
        const TakenBack back = take_back(now);
        tell_left(now, back.left);
        if (!back.left.isEmpty() && left > kNoQuantity) { // never a second one beside it
            rest.orders = back.left;
            rest.covered = left;
            return {.plan = rest};
        }
        rest = without_orders(rest);
        rest.state = ExitState::Waiting;
        if (left > kNoQuantity) {
            rest.covered = back.was_gone ? left : 0;
            return back.was_gone ? cover_what_is_left(rest) : cover(rest);
        }
        if (rest.entry_order_id.isEmpty() || rest.opened >= rest.ordered - kNoQuantity) { // nothing more will come
            rest.state = ExitState::Done;
            rest.note = tr("The position was closed; its stop and target have been taken back.");
        }
        return {.plan = rest};
    });
}

void ExitPlans::withdraw(const ExitPlan& plan) {
    if (plan.account_id.isEmpty() || (plan.orders.isEmpty() && plan.asked <= 0) || plan.state == ExitState::Closing)
        return;
    if (awake(plan))
        pool_of(plan.account_id).start([this, plan]() { give_back(plan); });
    else
        tell_left(plan, plan.orders);
}

// ── Placing ─────────────────────────────────────────────────────────────────

double ExitPlans::last_price(const ExitPlan& plan) {
    const auto quotes = UnifiedTrading::instance().get_multi_quotes(plan.account_id, {{plan.symbol, plan.exchange}});
    return quotes.success && quotes.data && !quotes.data->isEmpty() ? quotes.data->first().ltp : 0;
}

std::optional<double> ExitPlans::still_held(const ExitPlan& plan) const {
    const auto held =
        UnifiedTrading::instance().quantity_held(plan.account_id, plan.symbol, plan.exchange, plan.product);
    if (!held.success || !held.data)
        return std::nullopt;
    double left = plan.entry_side == OrderSide::Buy ? *held.data : -*held.data;
    QMutexLocker lock(&mutex_);
    for (const ExitPlan& other : plans_) { // what the others cover is theirs
        if (other.id != plan.id && other.account_id == plan.account_id && other.live == plan.live &&
            other.entry_side == plan.entry_side && exit_position_key(other) == exit_position_key(plan) &&
            exits_at_work(other))
            left -= other.covered;
    }
    return std::max(0.0, left);
}

bool ExitPlans::known(const ExitPlan& plan, const QString& order_id) const {
    QMutexLocker lock(&mutex_);
    return std::any_of(plans_.begin(), plans_.end(), [&](const ExitPlan& other) {
        return other.account_id == plan.account_id &&
               (other.entry_order_id == order_id || other.orders.contains(order_id));
    });
}

// Writes down what goes out now: if the answer is lost, the order is not. False when the plan was
// dropped, and then nothing may go out.
bool ExitPlans::asking(ExitPlan& plan, double quantity) {
    plan.asked = quantity;
    plan.placed_ms = now_ms();
    return update(plan.id, [&plan](ExitPlan& now) {
        ExitPlan asked = plan;
        asked.entry_order_id = now.entry_order_id;
        asked.opened = std::max(now.opened, plan.opened);
        now = asked;
    });
}

// An exit went out (plan.asked), and nobody knows what became of it: takes it into the plan when the
// broker lists it.
ExitPlans::Found ExitPlans::find_lost(ExitPlan& plan) const {
    auto& trading = UnifiedTrading::instance();
    bool read = false;
    for (int look = 0; look < kLostLooks; ++look) {
        QThread::msleep(delays_.lost_look);
        const auto book = trading.order_book(plan.account_id);
        read = book.success && book.data;
        for (const BrokerOrderInfo& order : read ? *book.data : QVector<BrokerOrderInfo>{}) {
            if (!lost_exit(plan, order) || known(plan, order.order_id))
                continue;
            const bool sale = plan.method == ExitMethod::Trigger; // then it was not its trigger order
            exit_taken(plan, order.order_id, plan.asked);
            if (sale)
                plan.state = ExitState::Closing;
            return Found::Yes;
        }
        if (plan.method != ExitMethod::Trigger)
            continue;
        const auto list = trading.list_gtts(plan.account_id);
        const bool listed = list.success && list.data;
        read = read && listed;
        for (const GttOrder& order : listed ? *list.data : QVector<GttOrder>{}) {
            if (!lost_trigger(plan, order) || known(plan, order.gtt_id))
                continue;
            exit_taken(plan, order.gtt_id, plan.asked);
            return Found::Yes;
        }
    }
    if (!read)
        return Found::Unknown;
    plan.asked = 0;
    return Found::No;
}

// Sends one exit order for `quantity` and sees to it that its fate is known. Why it was refused, or
// nothing. While plan.asked is set afterwards, nobody can say.
QString ExitPlans::place(ExitPlan& plan, double quantity, const std::function<UnifiedOrderResponse()>& send) {
    QString error;
    for (int attempt = 0; attempt < 2; ++attempt) { // once more when the first one never arrived
        if (!asking(plan, quantity))
            return tr("it was removed meanwhile");
        const auto answer = send();
        if (answer.success) {
            exit_taken(plan, answer.order_id, quantity);
            return {};
        }
        error = answer.message.isEmpty() ? tr("the broker gave no reason") : answer.message;
        if (!outcome_unknown(answer.message)) {
            plan.asked = 0;
            return error;
        }
        switch (find_lost(plan)) {
            case Found::Yes:
                return {};
            case Found::Unknown:
                return error;
            case Found::No:
                break;
        }
    }
    return error;
}

// Covers what has been bought and has no exit yet.
ExitPlans::Outcome ExitPlans::cover(ExitPlan plan) {
    using Kind = ExitStep::Kind;
    if (plan.asked > 0 && find_lost(plan) == Found::Unknown)
        return {.plan = plan, .unsure = tr("its order list cannot be read")};
    auto& trading = UnifiedTrading::instance();
    const double last = last_price(plan);
    const ExitRules rules = exit_rules(plan, last);
    const ExitStep step = cover_step(plan, plan.opened - plan.netted, last);
    if (step.kind == Kind::Nothing || step.kind == Kind::Cover || plan.state == ExitState::Closing)
        return {.plan = plan};
    if (step.kind == Kind::ExitNow)
        return sell_now(plan, step.quantity, rules);
    if (step.kind == Kind::Resize)
        return resize(plan, step.quantity);
    if (step.kind == Kind::PlaceTrigger) {
        const GttOrder order = exit_trigger_order(plan, step.quantity, last, rules);
        const QString refusal = place(plan, step.quantity, [&]() -> UnifiedOrderResponse {
            const auto answer = trading.place_gtt(plan.account_id, order, exit_source(plan));
            return {answer.success, answer.gtt_id, answer.error, {}};
        });
        if (plan.asked > 0)
            return {.plan = plan, .unsure = refusal};
        if (refusal.isEmpty())
            return {.plan = plan};
        if (!plan.orders.isEmpty())
            return {.plan = plan, .problem = refusal};
        // Too close to the price, a product it does not take, …: then a stop order in the book.
        LOG_WARN(kExitPlansTag, logf("Trigger order refused, placing a stop order instead",
                                     {{"symbol", plan.symbol}, {"reason", refusal}}));
        plan.method = ExitMethod::Resting;
    }
    if (rules.day_orders && !exit_market_open(plan, clock_())) {
        plan.state = ExitState::Overnight;
        plan.covered = step.quantity;
        return {.plan = plan};
    }
    const UnifiedOrder order = exit_resting_order(plan, step.quantity, rules);
    const QString refusal = place(plan, step.quantity, [&]() { return trading.place_order(plan.account_id, order); });
    if (plan.asked > 0)
        return {.plan = plan, .unsure = refusal};
    return {.plan = plan, .problem = refusal};
}

// Its exits go in again, for what the broker says is still there.
ExitPlans::Outcome ExitPlans::cover_what_is_left(ExitPlan plan) {
    const auto held = still_held(plan);
    const double wanted = plan.covered > kNoQuantity ? plan.covered : exit_due(plan);
    if (!held) {
        // Nothing covers it now, and it must not say so: follow_close() comes back to it.
        if (plan.orders.isEmpty() && plan.state != ExitState::Overnight) {
            plan.state = ExitState::Closing;
            plan.covered = wanted;
            plan.orders = QStringList{kNoCloseAnswer};
        }
        return {.plan = plan, .unread = true};
    }
    const double left = std::min(wanted, *held);
    if (left <= kNoQuantity)
        return {.plan = plan, .nothing_held = true};
    plan = without_orders(plan);
    plan.netted += wanted - left;
    if (plan.state != ExitState::Taking)
        plan.state = ExitState::Waiting;
    return cover(plan);
}

// The price is beyond the stop already: a market order, followed like any other that closes a position.
ExitPlans::Outcome ExitPlans::sell_now(ExitPlan plan, double quantity, const ExitRules& rules) {
    if (!plan.orders.isEmpty()) {
        // They go on covering the rest. This part becomes a plan of its own; look_again() sees to it.
        ExitPlan part = without_orders(plan);
        part.id = 0;
        part.entry_order_id.clear();
        part.state = ExitState::Waiting;
        part.opened = part.ordered = quantity;
        part.netted = part.asked = 0;
        if (!insert(part))
            return {.plan = plan, .problem = tr("it could not be saved")};
        plan.netted += quantity;
        return {.plan = plan};
    }
    UnifiedOrder order = exit_resting_order(plan, quantity, rules);
    order.order_type = OrderType::Market;
    order.validity = QStringLiteral("DAY");
    order.price = order.stop_price = 0;
    const QString refusal =
        place(plan, quantity, [&]() { return UnifiedTrading::instance().place_order(plan.account_id, order); });
    if (plan.asked > 0)
        return {.plan = plan, .unsure = refusal};
    if (!refusal.isEmpty())
        return {.plan = plan, .problem = refusal};
    plan.state = ExitState::Closing;
    return {.plan = plan};
}

// The resting order for `quantity` in all: in place where the broker can.
ExitPlans::Outcome ExitPlans::resize(ExitPlan plan, double quantity) {
    const auto answer = UnifiedTrading::instance().change_order(plan.account_id, plan.orders.first(),
                                                                {.quantity = quantity, .source = exit_source(plan)});
    if (answer.success) {
        plan.orders = {answer.order_id};
        plan.covered = quantity;
        return {.plan = plan};
    }
    if (outcome_unknown(answer.message)) // asked for again soon: the same change twice does no harm
        return {.plan = plan, .unsure = answer.message};
    const TakenBack back = take_back(plan);
    tell_left(plan, back.left);
    if (!back.left.isEmpty())
        return {.plan = plan, .problem = answer.message};
    plan = without_orders(plan);
    if (!back.was_gone)
        return cover(plan);
    plan.covered = quantity;
    return cover_what_is_left(plan);
}

// ── Moving ──────────────────────────────────────────────────────────────────

// Replaces the orders of `now` by those of `wanted`. For a trailing stop `price` says where it belongs.
ExitPlans::Outcome ExitPlans::move_orders(const ExitPlan& now, ExitPlan wanted, Move move, double price) {
    auto& trading = UnifiedTrading::instance();
    const double last = price > 0 ? price : last_price(now);
    const ExitRules rules = exit_rules(now, last);
    if (move == Move::Trail) {
        wanted.stop = trailed_stop(now, price, rules.tick);
        if (wanted.stop <= 0)
            return {.plan = now};
    }
    if (move == Move::ByUser && stop_reached(wanted, last))
        return {.plan = now, .unchanged = tr("The price is beyond the new stop already.")};
    // In place where the broker can: then the position is never without its stop.
    const auto in_place = [&]() -> UnifiedOrderResponse {
        if (wanted.method == ExitMethod::Trigger) {
            const auto answer =
                trading.modify_gtt(now.account_id, now.orders.first(),
                                   exit_trigger_order(wanted, now.covered, last, rules), exit_source(now));
            const bool renumbered = answer.data && !answer.data->gtt_id.isEmpty();
            return {answer.success, renumbered ? answer.data->gtt_id : now.orders.first(), answer.error, {}};
        }
        const UnifiedOrder order = exit_resting_order(wanted, now.covered, rules);
        return trading.change_order(now.account_id, now.orders.first(),
                                    {.type = order.order_type,
                                     .quantity = order.quantity,
                                     .price = order.price,
                                     .stop_price = order.stop_price,
                                     .source = order.source});
    };
    if (wanted.method == now.method && now.orders.size() == 1) {
        auto answer = in_place();
        if (!answer.success && outcome_unknown(answer.message)) { // the same change twice does no harm
            QThread::msleep(delays_.lost_look);
            answer = in_place();
        }
        if (answer.success) {
            wanted.orders = {answer.order_id};
            return {.plan = wanted};
        }
        if (outcome_unknown(answer.message))
            return {.plan = now, .unchanged = answer.message};
        LOG_WARN(kExitPlansTag, logf("Exit order not changed in place, replacing it",
                                     {{"plan", now.id}, {"symbol", now.symbol}, {"reason", answer.message}}));
    }
    const auto unchanged = [&](const QString& reason) -> Outcome {
        ExitPlan kept = now;
        if (move == Move::Trail)
            kept.trail = 0; // or every price would ask again
        return {.plan = kept, .unchanged = reason};
    };
    const TakenBack back = take_back(now);
    if (back.left == now.orders)
        return unchanged(tr("Its order could not be cancelled; it may just have filled."));
    if (!back.left.isEmpty()) {
        ExitPlan partly = now;
        partly.orders = back.left;
        partly.covered = back.covers;
        return {.plan = partly, .problem = tr("only some of its orders could be cancelled")};
    }
    if (back.was_gone) { // it may have filled a moment ago
        wanted.orders.clear();
        return cover_what_is_left(wanted);
    }
    Outcome placed = cover(without_orders(wanted));
    if (placed.problem.isEmpty())
        return placed;
    const Outcome restored = cover(without_orders(now)); // refused: then the old one again
    if (!restored.problem.isEmpty())
        return placed;
    if (!restored.unsure.isEmpty())
        return restored;
    Outcome kept = unchanged(placed.problem);
    const double trail = kept.plan.trail;
    kept.plan = restored.plan;
    kept.plan.trail = trail;
    return kept;
}

// The stop has triggered, but nobody took its limit: a new one, as far beyond the price as a market
// order may go.
ExitPlans::Outcome ExitPlans::follow_down(ExitPlan plan) {
    auto& trading = UnifiedTrading::instance();
    const double last = last_price(plan);
    const ExitRules rules = exit_rules(plan, last);
    const auto limit =
        protected_limit({.side = exit_side(plan), .reference = last, .option = rules.option, .tick = rules.tick});
    if (!limit || !stop_reached(plan, last))
        return {.plan = plan};
    const auto answer = trading.change_order(plan.account_id, plan.orders.first(),
                                             {.type = OrderType::Limit, .price = *limit, .source = exit_source(plan)});
    if (answer.success) {
        plan.orders = {answer.order_id};
        return {.plan = plan};
    }
    if (outcome_unknown(answer.message))
        return {.plan = plan}; // the next look decides
    const TakenBack back = take_back(plan);
    if (!back.left.isEmpty())
        return {.plan = plan};
    if (back.was_gone) {
        plan.orders.clear();
        return cover_what_is_left(plan);
    }
    const double quantity = plan.covered;
    return sell_now(without_orders(plan), quantity, rules);
}

// Cancels its orders at the broker.
ExitPlans::TakenBack ExitPlans::take_back(const ExitPlan& plan) const {
    auto& trading = UnifiedTrading::instance();
    const bool triggers = plan.method == ExitMethod::Trigger && plan.state != ExitState::Closing;
    QStringList refused;
    bool cancelled = false;
    for (const QString& id : plan.orders) {
        if (id == kNoCloseAnswer || id == kClosesPart)
            continue;
        if (triggers ? trading.cancel_gtt(plan.account_id, id).success
                     : trading.cancel_order(plan.account_id, id).success)
            cancelled = true;
        else
            refused << id;
    }
    if (refused.isEmpty() && (triggers || !cancelled))
        return {};
    // Those refused are still there, or were gone already. Of those cancelled a part may have filled.
    TakenBack back;
    QHash<QString, double> waiting; // with what they still cover
    bool read = false;
    if (triggers) {
        const auto list = trading.list_gtts(plan.account_id);
        read = list.success && list.data;
        for (const GttOrder& order : list.data.value_or(QVector<GttOrder>{})) {
            if (order.status.compare(QLatin1String("active"), Qt::CaseInsensitive) == 0 && !order.triggers.isEmpty())
                waiting.insert(order.gtt_id, order.triggers.first().quantity);
        }
    } else {
        const auto book = trading.order_book(plan.account_id);
        read = book.success && book.data;
        for (const BrokerOrderInfo& order : book.data.value_or(QVector<BrokerOrderInfo>{})) {
            if (!order_is_done(order.status))
                waiting.insert(order.order_id, order.quantity - order.filled_qty);
            back.was_gone = back.was_gone || (order.filled_qty > 0 && plan.orders.contains(order.order_id));
        }
        back.was_gone = back.was_gone || !read;
    }
    for (const QString& id : std::as_const(refused)) {
        if (!read || waiting.contains(id)) {
            back.left << id;
            back.covers += waiting.value(id, plan.covered);
        } else {
            back.was_gone = true;
        }
    }
    back.covers = std::min(back.covers, plan.covered);
    return back;
}

// The same with an exit that nobody has confirmed, and the user hears what is still there.
ExitPlans::TakenBack ExitPlans::give_back(ExitPlan plan) const {
    const bool unknown = plan.asked > 0 && find_lost(plan) == Found::Unknown;
    const TakenBack back = take_back(plan);
    tell_left(plan, unknown ? back.left + QStringList{tr("An exit order the broker never confirmed")} : back.left);
    return back;
}

// ── A position that is about to be closed ───────────────────────────────────

QVector<ExitPlan> ExitPlans::make_way(const QString& account_id, const QString& symbol, const QString& exchange,
                                      const QString& product) {
    const bool live = exit_account_live(account_id);
    const auto concerned = [&](const ExitPlan& plan) {
        return plan.account_id == account_id && plan.live == live && plan.symbol == symbol &&
               (exchange.isEmpty() || plan.exchange.isEmpty() || plan.exchange == exchange) &&
               (product.isEmpty() || plan.product.isEmpty() ||
                product_from_broker_str(plan.product) == product_from_broker_str(product)) &&
               plan.covered + exit_due(plan) > kNoQuantity;
    };
    QVector<ExitPlan> plans;
    {
        QMutexLocker lock(&mutex_);
        // A request that is at the broker may be placing the very order that has to go.
        const auto at_broker = [&]() {
            return std::any_of(plans_.begin(), plans_.end(), [&](const ExitPlan& plan) {
                return concerned(plan) && under_way_.value(plan.id).running;
            });
        };
        QDeadlineTimer patience(kMakeWayMs);
        while (at_broker() && step_done_.wait(&mutex_, patience)) {
        }
        for (const ExitPlan& plan : std::as_const(plans_)) {
            if (!concerned(plan))
                continue;
            plans.append(plan);
            under_way_.insert(plan.id, {.number = ++steps_, .running = true}); // until it is known how the close went
        }
    }
    QVector<ExitPlan> cleared;
    for (ExitPlan& plan : plans) {
        const TakenBack back = give_back(plan);
        if (!back.left.isEmpty()) {
            // It goes on covering the position: should this close be refused, no second one goes in beside it.
            // Once the position is gone, it is taken back again.
            released({plan}, [&](ExitPlan& now) {
                now.orders = back.left;
                now.asked = 0;
            });
            continue;
        }
        update(plan.id, [&](ExitPlan& now) {
            now.covered += exit_due(now); // what is to be covered again if the close does not come about
            now.state = ExitState::Closing;
            now.asked = 0;
            now.orders = QStringList{kNoCloseAnswer};
            now.placed_ms = now_ms();
            plan = now;
        });
        cleared.append(plan);
    }
    return cleared;
}

void ExitPlans::released(const QVector<ExitPlan>& plans, const std::function<void(ExitPlan&)>& change) {
    for (const ExitPlan& plan : plans) {
        update(plan.id, change);
        QMutexLocker lock(&mutex_);
        under_way_.remove(plan.id);
    }
    step_done_.wakeAll();
}

void ExitPlans::closing_by(const QVector<ExitPlan>& plans, const QStringList& order_ids, Closes what) {
    if (plans.isEmpty())
        return;
    QStringList orders = order_ids;
    orders.removeAll(QString()); // a broker that accepts without a number
    if (what == Closes::Part)
        orders << kClosesPart;
    if (what == Closes::Unanswered || orders.size() < order_ids.size())
        orders << kNoCloseAnswer;
    released(plans, [&](ExitPlan& now) {
        now.orders = orders;
        now.placed_ms = now_ms();
    });
    later([account_id = plans.first().account_id]() { OrderWatch::instance().watch(account_id); });
}

void ExitPlans::put_back(const QVector<ExitPlan>& plans, const QString& why) {
    released(plans, [&](ExitPlan& now) { now.placed_ms = now_ms(); });
    later([this, plans, why]() {
        for (const ExitPlan& was : plans) {
            if (const auto now = plan(was.id); now && now->state == ExitState::Closing)
                again(*now, why);
        }
    });
}

void ExitPlans::closed_already(const QVector<ExitPlan>& plans) {
    if (plans.isEmpty())
        return;
    released(plans, [](ExitPlan& now) {
        now.netted += now.covered;
        now.covered = 0;
        now.orders.clear();
        now.state = ExitState::Waiting; // the order book says whether more of its entry can fill
    });
    later([this, account_id = plans.first().account_id]() { look_again(account_id); });
}

} // namespace fincept::trading
