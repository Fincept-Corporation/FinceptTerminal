#include "trading/ExitPlans.h"

#include "core/logging/Logger.h"
#include "storage/repositories/ExitPlanRepository.h"
#include "trading/BrokerRegistry.h"
#include "trading/DataStreamManager.h"
#include "trading/ExitPlansCommon.h"
#include "trading/OrderWatch.h"
#include "trading/TradeSizing.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"

#include <QDeadlineTimer>
#include <QThread>
#include <QTimeZone>

namespace fincept::trading {

namespace {

constexpr qint64 kExitDayMs = 86'400'000;
constexpr int kExitUpkeepMs = 30'000;
constexpr qint64 kExitLookMs = 300'000;     // how often trigger orders and positions are checked
constexpr int kExitTries = 3;               // to get out at the market, before the user is asked
constexpr qint64 kExitAnswerMs = 20'000;    // an order nobody has confirmed shows up and fills by then
constexpr qint64 kExitLateBookMs = 120'000; // an order book lags behind by this much at most
constexpr qint64 kExitPauseMs = 30'000;     // before the same is tried again
constexpr qint64 kExitTargetPauseMs = 600'000;
constexpr int kExitStopMs = 10'000; // at quit, for the requests that are at a broker

using Level = notifications::NotifLevel;

/// Has the day ended on which its last order went out?
bool exit_day_over(const ExitPlan& plan, const QDateTime& now) {
    namespace mk = fincept::core::market;
    const QDateTime placed = QDateTime::fromMSecsSinceEpoch(plan.placed_ms, QTimeZone::UTC);
    const mk::Venue* venue = mk::venue_by_code(plan.exchange);
    const QDateTime close = venue ? mk::session_close_utc(*venue, mk::trading_date(*venue, placed)) : QDateTime();
    return close.isValid() ? now >= close : placed.msecsTo(now) > kExitDayMs / 2;
}

/// The last price the terminal has seen; it may be old.
double exit_seen_price(const ExitPlan& plan) {
    const auto* stream = DataStreamManager::instance().stream_for(plan.account_id);
    if (!stream)
        return 0;
    if (const double ltp = stream->cached_quote(plan.exchange + QLatin1Char(':') + plan.symbol).ltp; ltp > 0)
        return ltp;
    for (const BrokerPosition& p : stream->cached_positions()) {
        if (p.symbol == plan.symbol && p.exchange == plan.exchange)
            return p.ltp;
    }
    return 0;
}

QString exit_feed(qint64 plan_id) {
    return QStringLiteral("exit_plan:%1").arg(plan_id);
}

} // namespace

ExitPlans& ExitPlans::instance() {
    static ExitPlans plans;
    return plans;
}

ExitPlans::ExitPlans() {
    upkeep_.setInterval(kExitUpkeepMs);
    connect(&upkeep_, &QTimer::timeout, this, &ExitPlans::upkeep);
}

ExitPlans::~ExitPlans() {
    stop();
    qDeleteAll(pools_); // each waits for its thread
}

void ExitPlans::start() {
    if (started_)
        return;
    started_ = true;
    const auto stored = ExitPlanRepository::instance().open_plans();
    if (stored.is_err()) {
        LOG_ERROR(kExitPlansTag,
                  logf("Stops and targets could not be read", {{"error", QString::fromStdString(stored.error())}}));
        exit_notify(tr("Stops and targets could not be loaded"),
                    tr("Check the stop orders of your open positions at your broker."), Level::Critical);
    }
    const QVector<ExitPlan> plans = stored.is_ok() ? stored.value() : QVector<ExitPlan>{};
    {
        QMutexLocker lock(&mutex_);
        for (const ExitPlan& plan : plans)
            plans_.insert(plan.id, plan);
    }
    auto& watch = OrderWatch::instance();
    connect(&watch, &OrderWatch::book_read, this, &ExitPlans::on_book);
    connect(&watch, &OrderWatch::order_changed, this, &ExitPlans::on_order_event);
    for (const ExitPlan& plan : plans) {
        if (plan.state == ExitState::Sending) // the terminal ended before the broker's answer came
            unanswered_.insert(plan.id);
        if (!plan.account_id.isEmpty())
            watch.watch(plan.account_id);
        watch_price(plan);
    }
    upkeep_.start(); // stops by itself when there is nothing to look after
}

void ExitPlans::stop() {
    {
        QMutexLocker lock(&mutex_);
        stopping_ = true;
        under_way_.removeIf([](const auto& step) { return !step.value().running; });
    }
    upkeep_.stop();
    QDeadlineTimer patience(kExitStopMs);
    for (QThreadPool* pool : std::as_const(pools_))
        pool->waitForDone(int(patience.remainingTime()));
}

// ── What an account can do ──────────────────────────────────────────────────

ExitMeans ExitPlans::means_for(const QString& account_id, const QString& product) {
    const BrokerAccount account = AccountManager::instance().get_account(account_id);
    const IBroker* broker = BrokerRegistry::instance().get(account.broker_id);
    if (!broker ||
        (account.trading_mode == QLatin1String("paper") && !UnifiedTrading::instance().uses_native_paper(account_id)))
        return {.simulated = true};
    const BrokerProfile profile = broker->profile();
    const bool day_orders = InstrumentService::instance().has_list(account.broker_id);
    return {.simulated = false,
            .trigger_orders =
                profile.trigger_orders && (profile.trigger_orders_intraday || !product_is_intraday(product)),
            .one_cancels_other = profile.trigger_orders_oco,
            .day_orders = day_orders,
            .squares_off = day_orders && product_is_intraday(product)};
}

QString ExitPlans::means_text(const QString& account_id, ProductType product, double stop, double target, double trail,
                              bool held) {
    const ExitMeans means = means_for(account_id, product_to_broker_str(product));
    if (means.simulated)
        return tr("Watched by the terminal, on the prices of this paper account.");
    const IBroker* broker =
        BrokerRegistry::instance().get(AccountManager::instance().get_account(account_id).broker_id);
    if (broker && !held && trail <= 0 && entry_sl_tp_honoured(broker->profile(), product, stop > 0, target > 0))
        return tr("Sent to the broker together with the order.");
    QString text;
    if (exit_method(means, stop, target) == ExitMethod::Trigger) {
        text = held ? tr("A trigger order at the broker: it works while the terminal is closed.")
                    : tr("A trigger order at the broker as soon as the order fills, if the terminal is running then. "
                         "From then on it works while the terminal is closed.");
    } else {
        if (stop > 0 && target > 0)
            text = held ? tr("The stop goes into the market as an order now. The target is watched while the terminal "
                             "is running.")
                        : tr("The stop goes into the market as soon as the order fills, and the target is watched: "
                             "both only while the terminal is running.");
        else
            text = held ? tr("Goes into the market as an order now.")
                        : tr("Goes into the market as soon as the order fills, if the terminal is running then.");
        if (means.day_orders && !means.squares_off)
            text += QLatin1Char(' ') + tr("The exchange ends such orders with the day: it goes in again every morning, "
                                          "if the terminal is running.");
    }
    if (stop > 0 && trail > 0)
        text += QLatin1Char(' ') + tr("The stop follows the price while the terminal is running.");
    return text;
}

// ── The plans ───────────────────────────────────────────────────────────────

std::optional<ExitPlan> ExitPlans::plan(qint64 plan_id) const {
    QMutexLocker lock(&mutex_);
    const auto it = plans_.constFind(plan_id);
    return it == plans_.cend() ? std::nullopt : std::optional(*it);
}

bool ExitPlans::awake(const ExitPlan& plan) {
    return plan.account_id.isEmpty() || plan.live == exit_account_live(plan.account_id);
}

bool ExitPlans::busy(qint64 plan_id) const {
    QMutexLocker lock(&mutex_);
    return under_way_.contains(plan_id);
}

QVector<ExitPlan> ExitPlans::plans_of(const QString& account_or_portfolio) const {
    const bool live = exit_account_live(account_or_portfolio);
    QVector<ExitPlan> out;
    QMutexLocker lock(&mutex_);
    for (const ExitPlan& plan : plans_) {
        if ((!plan.account_id.isEmpty() && plan.account_id == account_or_portfolio && plan.live == live) ||
            (plan.account_id.isEmpty() && plan.portfolio_id == account_or_portfolio))
            out.append(plan);
    }
    std::sort(out.begin(), out.end(), [](const ExitPlan& a, const ExitPlan& b) { return a.id < b.id; });
    return out;
}

QSet<QString> ExitPlans::exit_orders_of(const QString& account_id) const {
    QSet<QString> orders;
    for (const ExitPlan& plan : plans_of(account_id)) {
        if (plan.state != ExitState::Closing)
            orders += QSet<QString>(plan.orders.begin(), plan.orders.end());
    }
    return orders;
}

bool ExitPlans::at_broker(const QString& account_id) const {
    if (const QThreadPool* pool = pools_.value(account_id); pool && pool->activeThreadCount() > 0)
        return true;
    QMutexLocker lock(&mutex_);
    return std::any_of(plans_.begin(), plans_.end(), [&](const ExitPlan& plan) {
        return plan.account_id == account_id && under_way_.contains(plan.id);
    });
}

QStringList ExitPlans::needs_terminal(const QString& account_id) const {
    QVector<ExitPlan> plans;
    {
        QMutexLocker lock(&mutex_);
        plans = plans_.values();
    }
    std::sort(plans.begin(), plans.end(), [](const ExitPlan& a, const ExitPlan& b) { return a.id < b.id; });
    QStringList lines;
    for (const ExitPlan& plan : std::as_const(plans)) {
        if (plan.account_id.isEmpty() || (!account_id.isEmpty() && plan.account_id != account_id))
            continue;
        QString what;
        if (plan.state == ExitState::Waiting || plan.state == ExitState::Sending || exit_due(plan) > kNoQuantity)
            what = tr("%1 goes in when the order has filled");
        else if (plan.state == ExitState::Overnight)
            what = tr("%1 goes in again when the market opens");
        else if (plan.state == ExitState::Closing)
            what = tr("%1 goes in again if the position does not close");
        else if (plan.trail > 0)
            what = QStringLiteral("%1");
        else if (plan.method == ExitMethod::Resting && plan.stop > 0 && plan.target > 0)
            what = tr("%1: the target is watched");
        else
            continue;
        lines << plan.symbol + QStringLiteral(" · ") + what.arg(exit_words(plan));
    }
    return lines;
}

void ExitPlans::later(std::function<void()> what) {
    QMetaObject::invokeMethod(this, std::move(what),
                              thread() == QThread::currentThread() ? Qt::DirectConnection : Qt::QueuedConnection);
}

void ExitPlans::put(const ExitPlan& plan) {
    if (exit_is_open(plan))
        plans_.insert(plan.id, plan);
    else
        plans_.remove(plan.id);
}

void ExitPlans::write(const ExitPlan& plan) {
    if (auto r = ExitPlanRepository::instance().update(plan); r.is_err())
        LOG_ERROR(kExitPlansTag, logf("Stop and target could not be updated",
                                      {{"plan", plan.id}, {"error", QString::fromStdString(r.error())}}));
}

bool ExitPlans::insert(ExitPlan& plan) {
    plan.created_ms = now_ms();
    if (!plan.account_id.isEmpty())
        plan.live = exit_account_live(plan.account_id);
    {
        QMutexLocker writing(&writing_);
        const auto id = ExitPlanRepository::instance().insert(plan);
        if (id.is_err()) {
            LOG_ERROR(kExitPlansTag, logf("Stop and target could not be stored",
                                          {{"symbol", plan.symbol}, {"error", QString::fromStdString(id.error())}}));
            return false;
        }
        plan.id = id.value();
        plan.version = 0;
        QMutexLocker lock(&mutex_);
        plans_.insert(plan.id, plan);
    }
    LOG_AUDIT("Orders", logf("Stop and target attached", {{"plan", plan.id},
                                                          {"order_id", plan.entry_order_id},
                                                          {"symbol", plan.symbol},
                                                          {"stop", plan.stop},
                                                          {"target", plan.target}}));
    noticed(plan.id);
    return true;
}

bool ExitPlans::store(ExitPlan& plan) {
    {
        QMutexLocker writing(&writing_);
        {
            QMutexLocker lock(&mutex_);
            const auto it = plans_.constFind(plan.id);
            if (it == plans_.cend() || it->version != plan.version || under_way_.contains(plan.id))
                return false;
            ++plan.version;
            put(plan);
        }
        write(plan);
    }
    noticed(plan.id);
    return true;
}

bool ExitPlans::update(qint64 plan_id, const std::function<void(ExitPlan&)>& change) {
    {
        QMutexLocker writing(&writing_);
        ExitPlan plan;
        {
            QMutexLocker lock(&mutex_);
            const auto it = plans_.constFind(plan_id);
            if (it == plans_.cend())
                return false;
            plan = *it;
            change(plan);
            plan.version = it->version + 1;
            put(plan);
        }
        write(plan);
    }
    noticed(plan_id);
    return true;
}

bool ExitPlans::keep(ExitPlan& plan, quint64 step) {
    {
        QMutexLocker writing(&writing_);
        {
            QMutexLocker lock(&mutex_);
            const auto it = plans_.constFind(plan.id);
            const auto own = under_way_.constFind(plan.id);
            if (it == plans_.cend() || own == under_way_.cend() || own->number != step)
                return false;
            plan.entry_order_id = it->entry_order_id; // what was learned of its entry meanwhile
            plan.opened = std::max(plan.opened, it->opened);
            plan.version = it->version + 1;
            under_way_.erase(own);
            put(plan);
        }
        write(plan);
    }
    step_done_.wakeAll();
    noticed(plan.id);
    return true;
}

std::optional<ExitPlan> ExitPlans::drop(qint64 plan_id, const QString& note) {
    std::optional<ExitPlan> was;
    {
        QMutexLocker writing(&writing_);
        {
            QMutexLocker lock(&mutex_);
            const auto it = plans_.constFind(plan_id);
            if (it == plans_.cend())
                return std::nullopt;
            was = *it;
            plans_.erase(it);
            under_way_.remove(plan_id); // a request that is at the broker takes back what it has placed
        }
        ExitPlan ended = *was;
        ended.state = ExitState::Done;
        ended.note = note;
        write(ended);
    }
    step_done_.wakeAll();
    LOG_AUDIT("Orders", logf("Stop and target ended", {{"plan", plan_id}, {"symbol", was->symbol}, {"note", note}}));
    noticed(plan_id);
    return was;
}

void ExitPlans::finish(ExitPlan plan, const QString& note, bool lost) {
    const QString words = exit_words(plan);
    plan.state = ExitState::Done;
    plan.note = note;
    if (!store(plan))
        return;
    LOG_AUDIT("Orders", logf("Stop and target ended",
                             {{"plan", plan.id}, {"symbol", plan.symbol}, {"note", note}, {"lost", lost}}));
    if (lost)
        exit_notify(tr("No longer protected: %1").arg(plan.symbol), words + QLatin1Char('\n') + note, Level::Alert);
    else if (!note.isEmpty())
        exit_notify(plan.symbol, note, Level::Info);
}

void ExitPlans::noticed(qint64 plan_id) {
    later([this, plan_id]() {
        if (const auto now = plan(plan_id)) {
            watch_price(*now);
            if (started_ && !now->account_id.isEmpty() && !upkeep_.isActive())
                upkeep_.start();
        } else {
            forget(plan_id);
        }
        emit changed();
    });
}

void ExitPlans::forget(qint64 plan_id) {
    if (const QString account_id = watched_.take(plan_id); !account_id.isEmpty())
        DataStreamManager::instance().close_quote_feed(exit_feed(plan_id), account_id);
    listed_before_.remove(plan_id);
    unanswered_.remove(plan_id);
    suspects_.remove(plan_id);
    told_.remove(plan_id);
    pause_until_.remove(plan_id);
    missing_since_.remove(plan_id);
    for (auto* looks : {&tries_, &unread_, &unseen_, &beyond_})
        looks->remove(plan_id);
}

bool ExitPlans::first_time(qint64 plan_id, const char* notice) {
    auto& told = told_[plan_id];
    const QString key = QString::fromLatin1(notice);
    if (told.contains(key))
        return false;
    told.insert(key);
    return true;
}

void ExitPlans::watch_price(const ExitPlan& plan) {
    // Paper prices come from their engine; a trigger order that stays where it is needs none.
    const bool stop_moves = plan.state == ExitState::Active && plan.stop > 0 &&
                            (plan.trail > 0 || (plan.method == ExitMethod::Resting && plan.target > 0));
    const bool wanted = !plan.account_id.isEmpty() && (stop_moves || plan.state == ExitState::Taking) && awake(plan);
    if (wanted == watched_.contains(plan.id))
        return;
    if (wanted) {
        watched_.insert(plan.id, plan.account_id);
        const qint64 id = plan.id;
        DataStreamManager::instance().open_quote_feed(
            this, exit_feed(id), plan.account_id, plan.symbol,
            [this, id](const BrokerQuote& q) { on_price(id, q.ltp); }, plan.exchange);
    } else {
        DataStreamManager::instance().close_quote_feed(exit_feed(plan.id), watched_.take(plan.id));
    }
}

// ── New plans, and changes the user asks for ────────────────────────────────

void ExitPlans::add(ExitPlan plan, double held) {
    if (plan.stop <= 0 && plan.target <= 0)
        return;
    if (const double most = plan.account_id.isEmpty() ? 0 : UnifiedTrading::largest_order(plan.symbol, plan.exchange);
        most > 0 && held > most) { // no exit order can hold more: one plan for each
        for (const double quantity : order_pieces(held, most))
            add(plan, quantity);
        return;
    }
    plan.id = 0;
    plan.state = ExitState::Waiting;
    plan.opened = held;
    plan.netted = held > 0 ? 0 : plan.netted;
    plan.covered = plan.asked = 0;
    plan.orders.clear();
    if (!insert(plan)) {
        exit_notify(tr("NOT PROTECTED: %1").arg(plan.symbol),
                    tr("The %1 could not be saved. Place a stop order yourself.").arg(exit_words(plan)),
                    Level::Critical);
        return;
    }
    if (plan.account_id.isEmpty())
        return;
    later([this, account_id = plan.account_id]() {
        OrderWatch::instance().watch(account_id);
        look_again(account_id); // the entry may have filled meanwhile
    });
}

qint64 ExitPlans::expect(ExitPlan plan) {
    plan.state = ExitState::Sending;
    if (!insert(plan))
        return 0;
    later([this, id = plan.id, account_id = plan.account_id]() {
        for (const BrokerOrderInfo& order : books_.value(account_id))
            listed_before_[id].insert(order.order_id);
    });
    return plan.id;
}

void ExitPlans::entry_accepted(qint64 plan_id, const QString& order_id) {
    QString account_id;
    bool twice = false;
    {
        // An order sent again after a timeout may be answered with the number of the first one.
        QMutexLocker lock(&mutex_);
        account_id = plans_.value(plan_id).account_id;
        for (const ExitPlan& other : std::as_const(plans_))
            twice =
                twice || (other.id != plan_id && other.account_id == account_id && other.entry_order_id == order_id);
    }
    if (twice) {
        drop(plan_id, tr("The order was there already."));
        return;
    }
    update(plan_id, [&](ExitPlan& plan) {
        plan.entry_order_id = order_id;
        if (plan.state == ExitState::Sending)
            plan.state = ExitState::Waiting;
    });
    later([this, plan_id, account_id]() {
        unanswered_.remove(plan_id);
        listed_before_.remove(plan_id);
        OrderWatch::instance().watch(account_id);
        look_again(account_id);
    });
}

void ExitPlans::entry_unanswered(qint64 plan_id) {
    later([this, plan_id]() {
        const auto now = plan(plan_id);
        if (!now)
            return;
        unanswered_.insert(plan_id);
        OrderWatch::instance().watch(now->account_id);
        look_again(now->account_id);
    });
}

void ExitPlans::entry_refused(qint64 plan_id) {
    drop(plan_id, tr("Its order was refused."));
}

void ExitPlans::order_replaced(const QString& account_id, const QString& order_id, const QString& new_order_id) {
    if (order_id == new_order_id)
        return;
    for (const ExitPlan& plan : plans_of(account_id)) {
        if (plan.entry_order_id == order_id)
            update(plan.id, [&](ExitPlan& now) { now.entry_order_id = new_order_id; });
    }
}

bool ExitPlans::change(qint64 plan_id, double stop, double target, double trail) {
    const auto now = plan(plan_id);
    if (!now || busy(plan_id) || now->state == ExitState::Closing)
        return false;
    ExitPlan wanted = *now;
    wanted.stop = stop;
    wanted.target = target;
    wanted.trail = stop > 0 ? trail : 0;
    if (wanted.method != ExitMethod::Simulated)
        wanted.method = exit_method(means_for(wanted.account_id, wanted.product), stop, target);
    LOG_AUDIT("Orders", logf("Stop and target change asked for", {{"plan", plan_id},
                                                                  {"symbol", wanted.symbol},
                                                                  {"stop", stop},
                                                                  {"target", target},
                                                                  {"trail", wanted.trail}}));
    if (now->orders.isEmpty())
        return store(wanted); // nothing is at a broker yet
    wanted.state = ExitState::Active;
    amend(*now, wanted, Move::ByUser);
    return true;
}

void ExitPlans::cancel(qint64 plan_id) {
    if (const auto was = drop(plan_id, tr("Removed by you.")))
        withdraw(*was);
}

// ── The order book ──────────────────────────────────────────────────────────

void ExitPlans::on_book(const QString& account_id, const QVector<BrokerOrderInfo>& book) {
    books_.insert(account_id, book);
    look_again(account_id);
}

void ExitPlans::look_again(const QString& account_id) {
    const bool read = books_.contains(account_id);
    const QVector<BrokerOrderInfo> book = books_.value(account_id);
    for (const ExitPlan& plan : plans_of(account_id)) {
        if (plan.account_id.isEmpty() || busy(plan.id) || plan.state == ExitState::Overnight)
            continue;
        if (plan.state == ExitState::Sending || plan.state == ExitState::Closing) {
            if (read && plan.state == ExitState::Sending)
                look_for_entry(plan, book);
            else if (read)
                follow_close(plan, book);
            continue;
        }
        ExitNews news = exit_news(plan, book);
        if (!read)
            news.entry_missing = news.exit_missing = false; // nobody has looked yet
        follow(plan, news);
    }
}

// No answer came to the order, and an order like it may be in the book.
void ExitPlans::look_for_entry(const ExitPlan& plan, const QVector<BrokerOrderInfo>& book) {
    if (!unanswered_.contains(plan.id))
        return;
    const QSet<QString> before = listed_before_.value(plan.id);
    const auto others = plans_of(plan.account_id);
    QString found;
    for (const BrokerOrderInfo& order : book) {
        const bool alike =
            order.symbol == plan.symbol && (order.exchange.isEmpty() || order.exchange == plan.exchange) &&
            order_side_from_str(order.side) == plan.entry_side && std::abs(order.quantity - plan.ordered) < 1e-6;
        const bool taken = std::any_of(others.begin(), others.end(), [&](const ExitPlan& other) {
            return other.entry_order_id == order.order_id || other.orders.contains(order.order_id);
        });
        // The one before it, long done, may look the same.
        const QDateTime placed = QDateTime::fromString(order.timestamp, Qt::ISODate);
        const bool older = placed.isValid() && placed.toMSecsSinceEpoch() < plan.created_ms - kClockSkewMs;
        if (alike && !taken && !older && !before.contains(order.order_id))
            found = order.order_id;
    }
    if (!found.isEmpty())
        entry_accepted(plan.id, found);
    else if (now_ms() - plan.created_ms > kExitLateBookMs)
        finish(
            plan,
            tr("Its order is not in the broker's order book. The %1 has been dropped with it.").arg(exit_words(plan)),
            false);
}

void ExitPlans::follow(ExitPlan plan, const ExitNews& news) {
    if (news.opened > plan.opened + kNoQuantity) {
        plan.opened = news.opened;
        if (!store(plan))
            return;
    }
    if (!news.exit_missing)
        missing_since_.remove(plan.id);
    if (news.exit_filled) { // it has done its work; more of the entry may have filled since
        plan.netted += plan.covered;
        plan.covered = 0;
        plan.orders.clear();
        plan.state = ExitState::Waiting;
        if (!store(plan))
            return;
    } else if (news.exit_missing || !news.exit_lost.isEmpty()) {
        const ExitMeans means = means_for(plan.account_id, plan.product);
        const bool by_day = news.exit_lost == QLatin1String("expired") ||
                            (means.day_orders && (news.exit_missing || news.exit_lost == QLatin1String("cancelled")));
        if (by_day && exit_day_over(plan, clock_())) {
            if (means.squares_off)
                finish(plan, {}, false); // the broker closed the position too
            else
                rest_overnight(plan);
            return;
        }
        if (!news.exit_lost.isEmpty()) {
            const QString state = news.exit_lost == QLatin1String("expired")    ? tr("has expired")
                                  : news.exit_lost == QLatin1String("rejected") ? tr("was refused")
                                                                                : tr("was cancelled");
            finish(plan, tr("Its exit order %1. %2").arg(state, news.exit_lost_reason).trimmed(), true);
            return;
        }
        const qint64 since = missing_since_.value(plan.id);
        if (since == 0) {
            missing_since_.insert(plan.id, now_ms()); // the book may be a moment behind
        } else if (now_ms() - since > kExitLateBookMs) {
            missing_since_.remove(plan.id);
            explain(plan, plan.covered, {}, tr("Its exit order is not in the broker's order book any more."));
            return;
        }
    }
    if (exit_due(plan) > kNoQuantity) {
        if (!paused(plan.id))
            cover_rest(plan);
        return;
    }
    if (plan.state != ExitState::Waiting)
        return;
    // Nothing to protect. Can more of the entry fill?
    if (plan.entry_order_id.isEmpty() || news.entry_over || (news.entry_missing && plan.opened > 0))
        finish(plan, {}, false);
    else if (news.entry_missing && now_ms() - plan.created_ms > kExitDayMs / 2)
        finish(plan,
               tr("Its entry order is no longer in the broker's order book. If it has filled, set the stop again."),
               true);
}

void ExitPlans::follow_close(ExitPlan plan, const QVector<BrokerOrderInfo>& book) {
    const CloseNews news = close_news(plan, book);
    const qint64 waited = now_ms() - plan.placed_ms;
    if (news.open) {
        if (waited > kExitAnswerMs && first_time(plan.id, "slow close"))
            exit_notify(tr("Not closed yet: %1").arg(plan.symbol),
                        tr("The order that is to close it has not filled, and its %1 has been taken back for it. It "
                           "goes in again if you cancel that order.")
                            .arg(exit_words(plan)),
                        Level::Alert);
        return;
    }
    if (waited < (news.missing ? kExitLateBookMs : news.unanswered ? kExitAnswerMs : 0))
        return;
    if (news.missing || news.unanswered || news.part || !news.refused.isEmpty()) {
        if (tries_.value(plan.id) >= kExitTries) { // the terminal's own market orders
            drop(plan.id, news.refused);
            exit_notify(tr("NOT PROTECTED: %1").arg(plan.symbol),
                        tr("The price is beyond its %1, and the orders to close it do not go through: %2. Close the "
                           "position yourself.")
                            .arg(exit_words(plan), news.refused),
                        Level::Critical);
            return;
        }
        again(plan, !news.refused.isEmpty() ? tr("The order to close it did not go through: %1").arg(news.refused)
                    : news.part             ? tr("The rest of the position is still there.")
                                            : tr("The order to close it did not go through."));
        return;
    }
    plan.netted += plan.covered;
    plan.covered = 0;
    plan.orders.clear();
    plan.state = ExitState::Waiting;
    if (store(plan)) // and if more of its entry fills, that is covered
        follow(plan, exit_news(plan, book));
}

void ExitPlans::on_order_event(const QString& account_id, const OrderEvent& event) {
    const auto plans = plans_of(account_id);
    const auto own = std::find_if(plans.begin(), plans.end(),
                                  [&](const ExitPlan& plan) { return plan.orders.contains(event.order.order_id); });
    if (own != plans.end()) { // the order book says what became of it
        if (event.kind == OrderEventKind::Triggered && own->state == ExitState::Active)
            QTimer::singleShot(delays_.chase, this, [this, id = own->id]() { chase(id); });
        return;
    }
    const double traded = event.filled_now > 0                   ? event.filled_now
                          : event.kind == OrderEventKind::Filled ? event.order.quantity
                                                                 : 0;
    const auto side = order_side_from_str(event.order.side);
    if (traded <= 0 || !side)
        return;
    const auto* stream = DataStreamManager::instance().stream_for(account_id);
    const IBroker* broker = stream ? BrokerRegistry::instance().get(stream->broker_id()) : nullptr;
    for (const ExitPlan& plan : plans) {
        const bool same_product =
            plan.product.isEmpty() || event.order.product_type.isEmpty() || !broker ||
            broker->product_from_wire(event.order.product_type) == product_from_broker_str(plan.product);
        const bool same_place = plan.exchange.isEmpty() || event.order.exchange.isEmpty() ||
                                plan.exchange.compare(event.order.exchange, Qt::CaseInsensitive) == 0;
        if (!exits_at_work(plan) || *side != exit_side(plan) || !same_product || !same_place ||
            plan.symbol.compare(event.order.symbol, Qt::CaseInsensitive) != 0)
            continue;
        sold_[account_id][exit_position_key(plan)] += traded;
        for (int delay : delays_.review)
            QTimer::singleShot(delay, this, [this, account_id]() {
                if (!sold_.value(account_id).isEmpty())
                    check_triggers(account_id);
            });
        return;
    }
}

// The stop has triggered, but its order is still there: nobody took its limit.
void ExitPlans::chase(qint64 plan_id) {
    const auto now = plan(plan_id);
    if (!now || !awake(*now) || now->method != ExitMethod::Resting || now->state != ExitState::Active ||
        now->orders.isEmpty())
        return;
    const auto book = books_.value(now->account_id);
    const bool waits = std::any_of(book.begin(), book.end(), [&](const BrokerOrderInfo& order) {
        return order.order_id == now->orders.first() && !order_is_done(order.status);
    });
    if (!waits)
        return;
    if (!busy(plan_id)) {
        if (++tries_[plan_id] > kExitTries) {
            if (first_time(plan_id, "stuck"))
                exit_notify(tr("Beyond its stop and not sold: %1").arg(now->symbol),
                            tr("Its %1 was reached, but the order does not fill. Close the position yourself.")
                                .arg(exit_words(*now)),
                            Level::Critical);
            return;
        }
        run(*now, [this](const ExitPlan& plan) { return follow_down(plan); });
    }
    QTimer::singleShot(delays_.chase, this, [this, plan_id]() { chase(plan_id); });
}

// ── Trigger orders and positions ────────────────────────────────────────────

// Reads the account's trigger orders. One that waits no longer has fired, or somebody took it back.
void ExitPlans::check_triggers(const QString& account_id) {
    looked_ms_.insert(account_id, now_ms());
    const auto plans = plans_of(account_id);
    if (std::none_of(plans.begin(), plans.end(),
                     [](const ExitPlan& plan) { return plan.method == ExitMethod::Trigger && exits_at_work(plan); })) {
        review_quantities(account_id);
        look_for_closed(account_id);
        return;
    }
    pool_of(account_id).start([this, account_id]() {
        const auto list = UnifiedTrading::instance().list_gtts(account_id);
        if (list.success && list.data) // else the next look decides
            later([this, account_id, orders = *list.data]() { on_triggers(account_id, orders); });
    });
}

void ExitPlans::on_triggers(const QString& account_id, const QVector<GttOrder>& list) {
    for (ExitPlan plan : plans_of(account_id)) {
        if (plan.method != ExitMethod::Trigger || !exits_at_work(plan) || busy(plan.id))
            continue;
        QStringList waiting;
        double still = 0;
        bool fired = false;
        for (const GttOrder& order : list) {
            if (!plan.orders.contains(order.gtt_id))
                continue;
            fired = fired || order.status.compare(QLatin1String("triggered"), Qt::CaseInsensitive) == 0;
            if (order.status.compare(QLatin1String("active"), Qt::CaseInsensitive) != 0)
                continue;
            waiting << order.gtt_id;
            still += order.triggers.isEmpty() ? plan.covered : order.triggers.first().quantity;
        }
        const double gone = waiting.size() == plan.orders.size() ? 0 : plan.covered - still;
        if (gone <= kNoQuantity) {
            suspects_.remove(plan.id);
            continue;
        }
        double& sold = sold_[account_id][exit_position_key(plan)];
        if (sold >= gone - kNoQuantity) { // they did their work
            sold -= gone;
            suspects_.remove(plan.id);
            plan.netted += gone;
            plan.covered -= gone;
            plan.orders = waiting;
            if (waiting.isEmpty())
                plan.state = ExitState::Waiting;
            store(plan);
            continue;
        }
        if (!suspects_.contains(plan.id)) { // look for the order it placed first
            suspects_.insert(plan.id);
            OrderWatch::instance().watch(account_id);
            QTimer::singleShot(delays_.suspect, this, [this, account_id]() { check_triggers(account_id); });
            continue;
        }
        sold = 0;
        const auto book = books_.value(account_id);
        const bool open_exit = std::any_of(book.begin(), book.end(), [&](const BrokerOrderInfo& order) {
            return order.symbol == plan.symbol && order_side_from_str(order.side) == exit_side(plan) &&
                   !order_is_done(order.status);
        });
        explain(plan, gone, waiting,
                fired || open_exit
                    ? tr("It has triggered, but the order it placed has not filled. Look at your open orders and "
                         "change it, or close the position at the market.")
                    : tr("The broker does not list its trigger order any more."));
    }
    review_quantities(account_id);
    look_for_closed(account_id);
    look_again(account_id); // a plan whose exits have worked is done, unless more of its entry fills
}

std::optional<double> ExitPlans::listed_quantity(const ExitPlan& plan) {
    const auto* stream = DataStreamManager::instance().stream_for(plan.account_id);
    if (!stream)
        return std::nullopt;
    const IBroker* broker = BrokerRegistry::instance().get(stream->broker_id());
    double held = 0;
    for (const BrokerPosition& p : stream->cached_positions()) {
        const bool same_product = p.product_type.isEmpty() || plan.product.isEmpty() || !broker ||
                                  broker->product_from_wire(p.product_type) == product_from_broker_str(plan.product);
        // A share is the same on either exchange, as among the holdings below.
        const bool same_place =
            p.exchange == plan.exchange || p.exchange.isEmpty() || product_is_delivery(plan.product);
        if (same_product && p.symbol == plan.symbol && same_place)
            held += signed_quantity(p);
    }
    if (plan.product.isEmpty() || product_is_delivery(plan.product)) {
        for (const BrokerHolding& h : stream->cached_holdings())
            held += h.symbol == plan.symbol ? h.quantity : 0;
    }
    return plan.entry_side == OrderSide::Sell ? -held : held;
}

// Positions that other orders have made smaller.
void ExitPlans::review_quantities(const QString& account_id) {
    const QHash<QString, double> sold = sold_.value(account_id);
    if (sold.isEmpty())
        return;
    QHash<QString, QVector<ExitPlan>> by_position;
    for (const ExitPlan& plan : plans_of(account_id)) {
        if (exits_at_work(plan) && !busy(plan.id) && !suspects_.contains(plan.id))
            by_position[exit_position_key(plan)].append(plan);
    }
    for (auto it = by_position.cbegin(); it != by_position.cend(); ++it) {
        const auto held = listed_quantity(it->first());
        if (!held || sold.value(it.key()) <= kNoQuantity)
            continue;
        const auto to = shrink_plans(*it, *held, sold.value(it.key()));
        for (const ExitPlan& plan : *it) {
            if (!to.contains(plan.id))
                continue;
            sold_[account_id][it.key()] -= plan.covered - to.value(plan.id);
            shrink(plan, to.value(plan.id));
        }
    }
    sold_[account_id].removeIf([](const auto& left) { return left.value() <= kNoQuantity; });
}

// Positions closed where the terminal did not see it: in the broker's own app, or by the broker.
void ExitPlans::look_for_closed(const QString& account_id) {
    for (const ExitPlan& plan : plans_of(account_id)) {
        if (!exits_at_work(plan) || busy(plan.id) || suspects_.contains(plan.id))
            continue;
        if (listed_quantity(plan).value_or(0) > kNoQuantity) {
            unseen_.remove(plan.id);
            continue;
        }
        run(plan, [this](const ExitPlan& now) -> Outcome {
            const auto held = still_held(now);
            return {.plan = now, .nothing_held = held && *held <= kNoQuantity};
        });
    }
}

void ExitPlans::not_found(const ExitPlan& plan) {
    if (++unseen_[plan.id] < 2) { // lists have gaps: once more
        if (exits_at_work(plan))
            QTimer::singleShot(delays_.suspect, this,
                               [this, account_id = plan.account_id]() { look_for_closed(account_id); });
        else
            pause_until_.insert(plan.id, now_ms() + kExitPauseMs); // upkeep() asks again
        return;
    }
    if (!exits_at_work(plan)) {
        finish(plan, tr("There is no such position any more: its %1 has ended.").arg(exit_words(plan)), false);
        return;
    }
    // In India shares that are not there cannot be sold: the order does no harm. And the wrong shares
    // without a stop would be the worse mistake.
    if (means_for(plan.account_id, plan.product).day_orders && product_is_delivery(plan.product)) {
        if (first_time(plan.id, "not held"))
            exit_notify(tr("Not held any more? %1").arg(plan.symbol),
                        tr("It is neither among your positions nor your holdings. Its %1 stays in place: remove it if "
                           "you have sold the shares.")
                            .arg(exit_words(plan)),
                        Level::Warning);
        return;
    }
    withdraw(plan);
    finish(plan, tr("The position was closed; its stop and target have been taken back."), false);
}

// ── Prices ──────────────────────────────────────────────────────────────────

void ExitPlans::on_price(qint64 plan_id, double price) {
    const auto now = plan(plan_id);
    if (!now || busy(plan_id) || paused(plan_id) || !awake(*now))
        return;
    ExitPlan wanted = *now;
    if (take_target_now(*now, price)) {
        wanted.state = ExitState::Taking;
        amend(*now, wanted, Move::ToTarget, price);
    } else if (back_to_stop_now(*now, price)) {
        wanted.state = ExitState::Active;
        amend(*now, wanted, Move::BackToStop, price);
    } else if (trailed_stop(*now, price, 0) > 0) {
        amend(*now, wanted, Move::Trail, price);
    }
}

// ── From day to day ─────────────────────────────────────────────────────────

void ExitPlans::rest_overnight(ExitPlan plan) {
    plan.state = ExitState::Overnight;
    plan.orders.clear();
    if (store(plan))
        exit_notify(tr("Stop order ended with the day: %1").arg(plan.symbol),
                    exit_words(plan) + QLatin1Char('\n') +
                        tr("It goes in again when the market opens, if the terminal is running then."),
                    Level::Warning);
}

void ExitPlans::upkeep() {
    const QDateTime now = clock_();
    QVector<ExitPlan> plans;
    {
        QMutexLocker lock(&mutex_);
        plans = plans_.values();
    }
    bool needed = false;
    QSet<QString> waiting, due; // accounts: orders decide there; positions and triggers are to be checked
    for (const ExitPlan& plan : std::as_const(plans)) {
        if (plan.account_id.isEmpty())
            continue;
        needed = true;
        watch_price(plan); // its account may trade in the other mode now
        if (!awake(plan))
            continue;
        if (plan.state == ExitState::Closing || unanswered_.contains(plan.id))
            waiting.insert(plan.account_id);
        if (busy(plan.id) || !exit_market_open(plan, now))
            continue;
        if (plan.state == ExitState::Overnight) {
            again(plan, {});
        } else if (plan.asked > 0 && !paused(plan.id)) {
            cover_rest(plan);
        } else if (exits_at_work(plan)) {
            if (now.toMSecsSinceEpoch() - looked_ms_.value(plan.account_id) >= kExitLookMs)
                due.insert(plan.account_id);
            if (!stop_reached(plan, exit_seen_price(plan)))
                beyond_.remove(plan.id);
            else if (++beyond_[plan.id] % 4 == 2) // twice in a row, and every other minute from then on
                run(plan, [this](const ExitPlan& p) -> Outcome {
                    const auto held = stop_reached(p, last_price(p)) ? still_held(p) : std::nullopt;
                    return {.plan = p, .stuck = held && *held > kNoQuantity};
                });
        }
    }
    for (const QString& account_id : std::as_const(waiting))
        OrderWatch::instance().watch(account_id);
    for (const QString& account_id : std::as_const(due))
        check_triggers(account_id);
    if (!needed)
        upkeep_.stop();
}

// ── What a request came to ──────────────────────────────────────────────────

void ExitPlans::apply(const ExitPlan& before, const Outcome& outcome) {
    namespace fmt = fincept::ui::formatting;
    const ExitPlan& now = outcome.plan;
    const qint64 id = now.id;
    if (outcome.unread) {
        pause_until_.insert(id, now_ms() + kExitPauseMs);
        if (++unread_[id] >= kExitTries && first_time(id, "unread"))
            exit_notify(tr("NOT PROTECTED for now: %1").arg(now.symbol),
                        tr("The broker does not say whether you still hold it, so its %1 is not in place. The terminal "
                           "goes on asking. Sign in to the account, or look at the position there.")
                            .arg(exit_words(now)),
                        Level::Critical);
        if (suspects_.contains(id))
            QTimer::singleShot(delays_.suspect, this,
                               [this, account_id = now.account_id]() { check_triggers(account_id); });
        return;
    }
    unread_.remove(id);
    suspects_.remove(id);
    if (outcome.nothing_held) {
        not_found(now);
        return;
    }
    unseen_.remove(id);
    if (outcome.stuck) {
        if (now.method == ExitMethod::Resting)
            chase(id);
        else if (first_time(id, "stuck"))
            exit_notify(tr("Beyond its stop and not sold: %1").arg(now.symbol),
                        tr("Its %1 was reached, but the position is still there. Look at your open orders, or close "
                           "the position yourself.")
                            .arg(exit_words(now)),
                        Level::Critical);
        return;
    }
    if (!outcome.unsure.isEmpty()) {
        pause_until_.insert(id, now_ms() + kExitPauseMs);
        if (first_time(id, "unsure"))
            exit_notify(tr("No answer from the broker: %1").arg(now.symbol),
                        tr("It is not known whether its %1 is in place (%2). The terminal goes on asking. Look at your "
                           "orders at the broker.")
                            .arg(exit_words(now), outcome.unsure),
                        Level::Critical);
        return;
    }
    if (!outcome.unchanged.isEmpty()) {
        not_changed(outcome);
        return;
    }
    const auto unprotected = [&](const QString& reason, Level level) {
        const bool some = now.covered > kNoQuantity;
        LOG_ERROR(kExitPlansTag,
                  logf("Position not protected",
                       {{"plan", id}, {"symbol", now.symbol}, {"covered", now.covered}, {"reason", reason}}));
        exit_notify(some ? tr("Only partly protected: %1").arg(now.symbol) : tr("NOT PROTECTED: %1").arg(now.symbol),
                    reason, level);
    };
    if (!outcome.lost.isEmpty()) {
        if (exits_at_work(now))
            unprotected(outcome.lost, Level::Alert);
        else
            finish(now, outcome.lost, true);
    } else if (!outcome.problem.isEmpty()) {
        unprotected(tr("%1 could not be placed: %2. Check your orders and place a stop yourself.")
                        .arg(exit_words(now), outcome.problem),
                    Level::Critical);
    } else if (now.state == ExitState::Done) {
        exit_notify(now.symbol, now.note, Level::Info);
    } else if (now.state == ExitState::Closing) {
        ++tries_[id];
        if (first_time(id, "sold"))
            exit_notify(tr("Beyond its stop: %1").arg(now.symbol),
                        tr("The price was beyond the %1 already. A market order to close it has gone out.")
                            .arg(exit_words(now)),
                        Level::Alert);
        OrderWatch::instance().watch(now.account_id);
    } else if (now.state == ExitState::Overnight && before.state != ExitState::Overnight) {
        exit_notify(tr("Waits for the market: %1").arg(now.symbol),
                    exit_words(now) + QLatin1Char('\n') +
                        tr("It goes in when the market opens, if the terminal is running then."),
                    Level::Warning);
    } else if (exits_at_work(now) && !exits_at_work(before)) {
        told_.remove(id);
        tries_.remove(id);
        const QString how = now.method == ExitMethod::Trigger
                                ? tr("Trigger order at the broker; it stays there when the terminal is closed.")
                            : now.target > 0 && now.stop > 0
                                ? tr("Stop order in the market; the target is watched while the terminal is open.")
                                : tr("Order in the market.");
        exit_notify((outcome.why.isEmpty() ? tr("Protected: %1 %2") : tr("Protected again: %1 %2"))
                        .arg(fmt::quantity(now.covered), now.symbol),
                    (QStringList{outcome.why, exit_words(now), how}).join(QLatin1Char('\n')).trimmed(), Level::Info);
    } else if (outcome.move == Move::ByUser &&
               (now.stop != before.stop || now.target != before.target || now.trail != before.trail)) {
        exit_notify(tr("Stop and target changed: %1").arg(now.symbol), exit_words(now), Level::Info);
    }
    look_again(now.account_id); // more may have filled meanwhile
}

void ExitPlans::not_changed(const Outcome& outcome) {
    const ExitPlan& now = outcome.plan;
    if (outcome.move == Move::ByUser) {
        exit_notify(tr("Stop and target not changed: %1").arg(now.symbol),
                    tr("Still in place: %1. %2").arg(exit_words(now), outcome.unchanged), Level::Alert);
        return;
    }
    if (outcome.move == Move::Trail && now.trail <= 0) {
        exit_notify(tr("The stop no longer follows the price: %1").arg(now.symbol),
                    tr("Still in place: %1. %2").arg(exit_words(now), outcome.unchanged), Level::Alert);
        return;
    }
    pause_until_.insert(now.id, now_ms() + (outcome.move == Move::ToTarget ? kExitTargetPauseMs : kExitPauseMs));
    if (outcome.move == Move::ToTarget && first_time(now.id, "target"))
        exit_notify(tr("Target reached, but not taken: %1").arg(now.symbol),
                    tr("Its stop order could not be moved there: %1. The stop is still in place. Sell yourself if you "
                       "want the profit.")
                        .arg(outcome.unchanged),
                    Level::Alert);
    else if (outcome.move == Move::BackToStop && first_time(now.id, "back"))
        exit_notify(tr("NOT PROTECTED for now: %1").arg(now.symbol),
                    tr("Its order rests at the target and could not be turned back into the stop: %1. The terminal "
                       "goes on trying.")
                        .arg(outcome.unchanged),
                    Level::Critical);
}

} // namespace fincept::trading
