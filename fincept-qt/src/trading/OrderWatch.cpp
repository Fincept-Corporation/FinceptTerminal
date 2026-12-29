#include "trading/OrderWatch.h"

#include "core/events/EventBus.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "services/notifications/NotificationService.h"
#include "trading/AccountManager.h"
#include "trading/BrokerTopic.h"
#include "trading/DataStreamManager.h"
#include "trading/OrderMatcher.h"
#include "trading/TradingEvents.h"
#include "trading/UnifiedTrading.h"
#include "trading/websocket/BrokerWebSocketBase.h"
#include "ui/formatting/NumberFormat.h"

#include <QDateTime>

namespace fincept::trading {

namespace {

constexpr const char* kOrderWatchTag = "OrderWatch";
constexpr int kReviewMs = 30'000;
constexpr int kFirstLookMs = 700;
constexpr int kSecondLookMs = 5'000;
constexpr qint64 kFreshMs = 120'000; // an order just sent may take this long to show up in the book
constexpr int kSingleNotices = 4;    // more changes than this at once become one notification

QString order_words(const BrokerOrderInfo& order) {
    namespace fmt = fincept::ui::formatting;
    return QStringLiteral("%1 %2 %3").arg(order.side.toUpper(), fmt::quantity(order.quantity), order.symbol);
}

QString event_title(const OrderEvent& event) {
    switch (event.kind) {
        case OrderEventKind::Filled:
            return OrderWatch::tr("Filled: %1").arg(order_words(event.order));
        case OrderEventKind::PartlyFilled:
            return OrderWatch::tr("Partly filled: %1").arg(order_words(event.order));
        case OrderEventKind::Refused:
            return OrderWatch::tr("Refused: %1").arg(order_words(event.order));
        case OrderEventKind::Cancelled:
            return OrderWatch::tr("Cancelled: %1").arg(order_words(event.order));
        case OrderEventKind::Expired:
            return OrderWatch::tr("Expired: %1").arg(order_words(event.order));
        case OrderEventKind::Triggered:
            return OrderWatch::tr("Stop triggered: %1").arg(order_words(event.order));
    }
    return {};
}

QString event_text(const OrderEvent& event) {
    namespace fmt = fincept::ui::formatting;
    const BrokerOrderInfo& order = event.order;
    QStringList parts;
    if (event.kind == OrderEventKind::PartlyFilled || (event.kind == OrderEventKind::Cancelled && order.filled_qty > 0))
        parts << OrderWatch::tr("%1 of %2 filled").arg(fmt::quantity(order.filled_qty), fmt::quantity(order.quantity));
    if (order.avg_price > 0 && event.kind != OrderEventKind::Refused)
        parts << OrderWatch::tr("average price %1").arg(fmt::price(order.avg_price));
    if (!order.message.trimmed().isEmpty() && event.kind != OrderEventKind::Filled)
        parts << order.message.trimmed();
    return parts.join(QStringLiteral(" · "));
}

void notify(const QString& title, const QString& message, bool bad) {
    notifications::NotificationRequest request;
    request.title = title;
    request.message = message;
    request.level = bad ? notifications::NotifLevel::Alert : notifications::NotifLevel::Info;
    request.trigger = notifications::NotifTrigger::OrderFill;
    notifications::NotificationService::instance().send(request);
}

} // namespace

OrderWatch& OrderWatch::instance() {
    static OrderWatch watch;
    return watch;
}

OrderWatch::OrderWatch() {
    review_timer_.setInterval(kReviewMs);
    connect(&review_timer_, &QTimer::timeout, this, &OrderWatch::review);
}

void OrderWatch::start() {
    if (started_)
        return;
    started_ = true;
    auto& accounts = AccountManager::instance();
    connect(&accounts, &AccountManager::connection_state_changed, this,
            [this](const QString& account_id, ConnectionState state) {
                if (state == ConnectionState::Connected)
                    watch(account_id);
            });
    connect(&accounts, &AccountManager::account_removed, this, [this](const QString& account_id) {
        if (auto it = watched_.find(account_id); it != watched_.end()) {
            delete it->subscription;
            watched_.erase(it);
        }
    });
    // Published on whichever thread placed the order.
    EventBus::instance().subscribe(this, QString::fromLatin1(kOrdersSentEvent), [this](const QVariantMap& order) {
        const QString account_id = order.value("account_id").toString();
        QMetaObject::invokeMethod(
            this,
            [this, account_id]() {
                watch(account_id);
                read_again(account_id);
            },
            Qt::QueuedConnection);
    });
    EventBus::instance().subscribe(this, QStringLiteral("paper_trading.liquidated"), [this](const QVariantMap& closed) {
        QMetaObject::invokeMethod(
            this,
            [closed]() {
                namespace fmt = fincept::ui::formatting;
                notify(tr("Paper position liquidated: %1").arg(closed.value("symbol").toString()),
                       tr("%1 closed at %2: the loss had used up its margin.")
                           .arg(fmt::quantity(closed.value("quantity").toDouble()),
                                fmt::price(closed.value("price").toDouble())),
                       true);
            },
            Qt::QueuedConnection);
    });
    OrderMatcher::instance().on_order_fill([this](const OrderFillEvent& fill) {
        QMetaObject::invokeMethod(
            this,
            [fill]() {
                namespace fmt = fincept::ui::formatting;
                notify(tr("Paper order filled: %1 %2 %3")
                           .arg(fill.side.toUpper(), fmt::quantity(fill.quantity), fill.symbol),
                       tr("average price %1").arg(fmt::price(fill.fill_price)), false);
            },
            Qt::QueuedConnection);
    });
    for (const BrokerAccount& account : accounts.list_accounts()) {
        if (account.state == ConnectionState::Connected)
            watch(account.account_id);
    }
}

void OrderWatch::watch(const QString& account_id) {
    const BrokerAccount account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty() ||
        (account.trading_mode == QLatin1String("paper") && !UnifiedTrading::instance().uses_native_paper(account_id)))
        return;
    Watched& watched = watched_[account_id];
    watched.asked_at_ms = QDateTime::currentMSecsSinceEpoch();
    listen(account_id, watched, true);
    if (!review_timer_.isActive())
        review_timer_.start();
}

void OrderWatch::read_again(const QString& account_id) {
    // Whatever the answer was: also a request that timed out may have gone through. The second look
    // is for brokers whose books lag behind. A burst of orders is one.
    if (!watched_.contains(account_id) || to_read_.contains(account_id))
        return;
    to_read_.insert(account_id);
    QTimer::singleShot(kFirstLookMs, this, [this, account_id]() {
        to_read_.remove(account_id);
        DataStreamManager::instance().refresh_portfolio(account_id);
        QTimer::singleShot(kSecondLookMs, this,
                           [account_id]() { DataStreamManager::instance().refresh_portfolio(account_id); });
    });
}

void OrderWatch::listen(const QString& account_id, Watched& watched, bool on) {
    if (on == (watched.subscription != nullptr))
        return;
    if (!on) {
        delete watched.subscription;
        watched.subscription = nullptr;
        return;
    }
    watched.subscription = new QObject(this);
    const QString broker_id = AccountManager::instance().get_account(account_id).broker_id;
    datahub::DataHub::instance().subscribe<QVector<BrokerOrderInfo>>(
        watched.subscription, broker_topic(broker_id, account_id, QStringLiteral("orders")),
        [this, account_id](const QVector<BrokerOrderInfo>& orders) { on_orders(account_id, orders); });
}

void OrderWatch::on_orders(const QString& account_id, const QVector<BrokerOrderInfo>& orders) {
    const auto it = watched_.find(account_id);
    if (it == watched_.end())
        return;
    // The first look only says how things stand: what happened before is not news.
    const QVector<OrderEvent> events = it->seen ? order_events(it->orders, orders) : QVector<OrderEvent>{};
    it->orders = orders;
    it->seen = true;
    emit book_read(account_id, orders);
    if (events.isEmpty())
        return;
    LOG_INFO(kOrderWatchTag, logf("Orders changed", {{"account", log_mask(account_id)}, {"count", events.size()}}));
    announce(account_id, events);
    bool traded = false;
    for (const OrderEvent& event : events) {
        traded = traded || event.filled_now > 0 || event.kind == OrderEventKind::Filled;
        emit order_changed(account_id, event);
    }
    if (traded)
        DataStreamManager::instance().refresh_portfolio(account_id);
}

void OrderWatch::review() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QDateTime utc = QDateTime::currentDateTimeUtc();
    bool any = false;
    for (auto it = watched_.begin(); it != watched_.end(); ++it) {
        bool working = false;
        bool can_change = false;
        for (const BrokerOrderInfo& order : std::as_const(it->orders)) {
            if (order_is_done(order.status))
                continue;
            working = true;
            can_change = can_change || broker_prices_move(order.exchange, utc);
        }
        const bool fresh = now - it->asked_at_ms < kFreshMs;
        // A resting order overnight is looked at again when its market opens.
        listen(it.key(), *it, fresh || !it->seen || can_change);
        any = any || fresh || !it->seen || working;
    }
    if (!any)
        review_timer_.stop();
}

void OrderWatch::announce(const QString& account_id, const QVector<OrderEvent>& events) {
    const QString account = AccountManager::instance().get_account(account_id).display_name;
    const auto with_account = [&account](const QString& text) {
        return text.isEmpty() ? account : text + QStringLiteral(" · ") + account;
    };
    if (events.size() <= kSingleNotices) {
        for (const OrderEvent& event : events)
            notify(event_title(event), with_account(event_text(event)), event.kind == OrderEventKind::Refused);
        return;
    }
    int refused = 0;
    QStringList lines;
    for (const OrderEvent& event : events) {
        refused += event.kind == OrderEventKind::Refused ? 1 : 0;
        lines << event_title(event);
    }
    const QString title = refused > 0 ? tr("%1 orders changed, %2 refused").arg(events.size()).arg(refused)
                                      : tr("%1 orders changed").arg(events.size());
    notify(title, with_account(lines.join(QLatin1Char('\n'))), refused > 0);
}

} // namespace fincept::trading
