// ExitPlans with a scripted broker (exit_stubs/) and with the real paper engine on a temporary
// database: a stop and target must protect exactly what an order has opened, and survive a restart.

#include "core/market/MarketSessions.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/ExitPlanRepository.h"
#include "storage/repositories/PaperTradingRepository.h"
#include "storage/sqlite/migrations/MigrationRunner.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/DataStreamManager.h"
#include "trading/ExitPlans.h"
#include "trading/OrderMatcher.h"
#include "trading/OrderWatch.h"
#include "trading/PaperTrading.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/InstrumentService.h"

#include <QTemporaryDir>
#include <QTest>

#include <thread>

namespace fincept::trading {

namespace {

const QString kAccount = QStringLiteral("A1");

UnifiedTrading& hub() {
    return UnifiedTrading::instance();
}

QStringList& told() {
    return notifications::NotificationService::instance().titles;
}

const notifications::NotificationRequest& notice() {
    return notifications::NotificationService::instance().last;
}

BrokerOrderInfo order(const QString& id, const QString& status, double quantity, double filled,
                      const QString& side = "buy") {
    BrokerOrderInfo o;
    o.order_id = id;
    o.symbol = "RELIANCE";
    o.exchange = "NSE";
    o.side = side;
    o.status = status;
    o.quantity = quantity;
    o.filled_qty = filled;
    return o;
}

ExitPlan live_plan(const QString& product, double stop = 95, double target = 110) {
    ExitPlan plan;
    plan.account_id = kAccount;
    plan.entry_order_id = "E1";
    plan.ordered = 50;
    plan.symbol = "RELIANCE";
    plan.exchange = "NSE";
    plan.product = product;
    plan.stop = stop;
    plan.target = target;
    plan.method = exit_method(ExitPlans::means_for(kAccount, product), stop, target);
    return plan;
}

void book(const QVector<BrokerOrderInfo>& orders) {
    emit OrderWatch::instance().book_read(kAccount, orders);
}

void price_is(double price) {
    hub().last = price;
    DataStreamManager::instance().price(price);
}

/// An order of somebody else has sold.
void sold(const QString& id, double quantity, const QString& product) {
    OrderEvent event;
    event.kind = OrderEventKind::Filled;
    event.order = order(id, "filled", quantity, quantity, "sell");
    event.order.product_type = product;
    event.filled_now = quantity;
    emit OrderWatch::instance().order_changed(kAccount, event);
}

GttOrder resting(const QString& id, double quantity) {
    GttTrigger leg;
    leg.trigger_price = 95;
    leg.quantity = quantity;
    leg.side = OrderSide::Sell;
    GttOrder gtt;
    gtt.gtt_id = id;
    gtt.symbol = "RELIANCE";
    gtt.status = "active";
    gtt.triggers = {leg};
    return gtt;
}

double held(const QString& portfolio, const QString& symbol, const QString& side, const QString& product = {}) {
    const auto p = PaperTradingRepository::instance().find_position(portfolio, symbol, side, product);
    return p ? p->quantity : 0;
}

} // namespace

class TstExitPlans : public QObject {
    Q_OBJECT

    ExitPlans& plans_ = ExitPlans::instance();
    QTemporaryDir dir_;
    QString book_;  // the paper portfolio of a test
    QDateTime now_; // as the service sees it

    static QDateTime ist(int december, int hour, int minute) {
        return QDateTime(QDate(2026, 12, december), QTime(hour, minute), QTimeZone("Asia/Kolkata")).toUTC();
    }

    QVector<ExitPlan> open() const { return plans_.plans_of(kAccount); }
    // As after a restart: only what the database holds is known.
    void restart() {
        for (QThreadPool* pool : std::as_const(plans_.pools_))
            pool->waitForDone();
        QCoreApplication::sendPostedEvents(&plans_);
        const auto stored = ExitPlanRepository::instance().open_plans();
        QMutexLocker lock(&plans_.mutex_);
        plans_.plans_.clear();
        for (const ExitPlan& plan : stored.value())
            plans_.plans_.insert(plan.id, plan);
    }
    PtOrder paper(const char* side, const char* type, double quantity, double price, const char* product = "MIS",
                  const char* symbol = "RELIANCE", const char* exchange = "NSE") {
        const auto limit = QLatin1String(type) == QLatin1String("stop") ? std::nullopt : std::optional(price);
        const auto stop = QLatin1String(type) == QLatin1String("stop") ? std::optional(price) : std::nullopt;
        const PtOrder placed =
            pt_place_order(book_, symbol, side, type, quantity, limit, stop, false, exchange, product);
        if (QLatin1String(type) == QLatin1String("market"))
            pt_fill_order(placed.id, price);
        else
            OrderMatcher::instance().add_order(placed);
        return placed;
    }
    void price(double last, const char* symbol = "RELIANCE") {
        PriceData tick;
        tick.last = last;
        OrderMatcher::instance().check_orders(symbol, tick, book_);
        OrderMatcher::instance().check_sl_tp_triggers(book_, symbol, last);
        pt_update_position_price(book_, symbol, last);
    }

  private slots:
    void initTestCase() {
        register_migration_v001();
        register_migration_v013();
        register_migration_v016();
        register_migration_v040();
        register_migration_v068();
        register_migration_v075();
        const auto opened = Database::instance().open(dir_.filePath("t.db"));
        QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());
        Instrument reliance;
        reliance.symbol = reliance.brsymbol = "RELIANCE";
        reliance.exchange = reliance.brexchange = "NSE";
        reliance.tick_size = 0.05;
        InstrumentService::instance().rows.push_back(reliance);
        plans_.clock_ = [this] { return now_; };
        plans_.delays_ = {5, {20, 40}, 3'600'000, 3'600'000};
        plans_.start();
    }

    void init() {
        AccountManager::instance().live = true;
        hub().held_up = false;
        for (const ExitPlan& plan : open())
            plans_.drop(plan.id, {});
        for (QThreadPool* pool : std::as_const(plans_.pools_))
            pool->waitForDone();
        QCoreApplication::sendPostedEvents();
        hub().reset();
        told().clear();
        plans_.books_.clear();
        plans_.sold_.clear();
        plans_.looked_ms_.clear();
        now_ = ist(28, 11, 30);
        auto& stream = DataStreamManager::instance().stream;
        stream.quote.ltp = 100;
        stream.positions.clear();
        auto& can = BrokerRegistry::instance().broker.can;
        can.trigger_orders = can.trigger_orders_oco = true;
        can.trigger_orders_intraday = false;
        book_ =
            pt_create_portfolio(QString::fromLatin1(QTest::currentTestFunction()), 1'000'000, "INR", 1, "cross", 0).id;
    }

    void cleanupTestCase() { Database::instance().close(); }

    // ── At a broker ──────────────────────────────────────────────────────────

    void nothing_goes_out_before_the_entry_fills() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "open", 50, 0)});
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
        book({order("E1", "cancelled", 50, 0)});
        QVERIFY(open().isEmpty()); // nothing bought, nothing to protect
        QVERIFY(told().isEmpty());
    }

    void a_filled_entry_gets_a_trigger_order() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told(), QStringList{"Protected: 50 RELIANCE"});
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 95 or sell 50 at 110"});
        QCOMPARE(open().value(0).covered, 50.0);
        QCOMPARE(open().value(0).orders, QStringList{"G1"});
        book({order("E1", "filled", 50, 50)}); // the same book again changes nothing
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
    }

    void partial_fills_are_covered_as_they_come() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "partial", 50, 20)});
        QTRY_COMPARE(open().value(0).covered, 20.0);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QCOMPARE(hub().asked(),
                 QStringList({"gtt sell 20 at 95 or sell 20 at 110", "gtt sell 30 at 95 or sell 30 at 110"}));
    }

    void a_fill_reported_before_the_plan_was_there() {
        book({order("E1", "filled", 50, 50)});
        plans_.add(live_plan("CNC"));
        QTRY_COMPARE(open().value(0).covered, 50.0);
    }

    void a_refused_trigger_order_becomes_a_stop_order() {
        hub().gtts_refused = "Trigger too close to the last price";
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QCOMPARE(hub().asked(), QStringList({"gtt sell 50 at 95 or sell 50 at 110",
                                             "place sell stop_loss_limit 50 @93.1 trigger 95"}));
        QCOMPARE(open().value(0).method, ExitMethod::Resting);
    }

    void the_user_hears_when_nothing_worked() {
        hub().gtts_refused = "no";
        hub().orders_refused = "Insufficient margin";
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told(), QStringList{"NOT PROTECTED: RELIANCE"});
        QCOMPARE(notice().level, notifications::NotifLevel::Critical);
        QVERIFY(notice().message.contains("Insufficient margin"));
        QVERIFY(open().isEmpty());
    }

    // The price comes from the broker, also when no screen has asked for one yet.
    void a_fill_beyond_the_stop_is_sold_at_once() {
        hub().last = 94;
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told(), QStringList{"Beyond its stop: RELIANCE"});
        QCOMPARE(hub().asked(), QStringList{"place sell market 50 @0 trigger 0"});
        QCOMPARE(open().value(0).state, ExitState::Closing); // the broker has taken it, no more than that
        book({order("E1", "filled", 50, 50), order("S1", "filled", 50, 50, "sell")});
        QVERIFY(open().isEmpty());
    }

    void a_sale_that_is_refused_later_is_no_sale() {
        hub().last = 94;
        hub().held = 50;
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).state, ExitState::Closing);
        hub().asked();
        hub().last = 97; // the price has come back
        book({order("E1", "filled", 50, 50), order("S1", "rejected", 50, 0, "sell")});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 95 or sell 50 at 110"});
        QTRY_COMPARE(told().last(), "Protected again: 50 RELIANCE");
        // It does not go on for ever.
        hub().last = 94;
        now_ = now_.addSecs(1);
        QVector<BrokerOrderInfo> all{order("E1", "filled", 50, 50)};
        plans_.explain(open().value(0), 50, {}, "gone");
        QTRY_VERIFY(open().isEmpty());
    }

    void three_refused_sales_and_the_user_is_asked() {
        hub().last = 94;
        hub().held = 50;
        plans_.add(live_plan("CNC"));
        QVector<BrokerOrderInfo> all{order("E1", "filled", 50, 50)};
        for (int sale = 1; sale <= 3; ++sale) {
            book(all);
            const QString id = "S" + QString::number(sale);
            QTRY_COMPARE(open().value(0).orders, QStringList{id});
            QTRY_COMPARE(plans_.tries_.value(open().value(0).id), sale);
            all << order(id, "rejected", 50, 0, "sell");
        }
        book(all);
        QCOMPARE(told().last(), "NOT PROTECTED: RELIANCE");
        QCOMPARE(notice().level, notifications::NotifLevel::Critical);
        QVERIFY(open().isEmpty());
    }

    void intraday_rests_a_stop_and_moves_it_to_the_target() {
        plans_.add(live_plan("MIS"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QCOMPARE(hub().asked(), QStringList{"place sell stop_loss_limit 50 @93.1 trigger 95"});
        auto& stream = DataStreamManager::instance();
        QTRY_COMPARE(stream.feeds.size(), 1);
        price_is(109);
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
        price_is(110);
        QTRY_COMPARE(open().value(0).state, ExitState::Taking);
        QCOMPARE(hub().asked(), QStringList{"change S1 to limit 50 @110"});
        QCOMPARE(stream.feeds.size(), 1); // the price may turn
        book({order("E1", "filled", 50, 50), order("S1", "filled", 50, 50, "sell")});
        QVERIFY(open().isEmpty());
        QVERIFY(stream.feeds.isEmpty());
    }

    void a_target_that_was_only_touched_leaves_the_stop_in_place() {
        plans_.add(live_plan("MIS"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(DataStreamManager::instance().feeds.size(), 1);
        price_is(110);
        QTRY_COMPARE(open().value(0).state, ExitState::Taking);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        hub().asked();
        price_is(107); // not filled, and the price goes the other way
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
        price_is(104.9);
        QTRY_COMPARE(open().value(0).state, ExitState::Active);
        QCOMPARE(hub().asked(), QStringList{"change S1 to stop_loss_limit 50 @93.1"});
        price_is(110);
        QTRY_COMPARE(open().value(0).state, ExitState::Taking);
    }

    void a_stop_that_cannot_become_a_limit_order_is_replaced() {
        hub().changes_refused = "The order type cannot be changed";
        plans_.add(live_plan("MIS"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(DataStreamManager::instance().feeds.size(), 1);
        hub().asked();
        price_is(111);
        QTRY_COMPARE(open().value(0).orders, QStringList{"S2"});
        QCOMPARE(hub().asked(),
                 QStringList({"change S1 to limit 50 @110", "cancel S1", "place sell limit 50 @110 trigger 0"}));
    }

    void a_cancelled_stop_is_said() {
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        told().clear();
        book({order("E1", "filled", 50, 50), order("S1", "expired", 50, 0, "sell")});
        QVERIFY(open().isEmpty());
        QCOMPARE(told(), QStringList{"No longer protected: RELIANCE"});
    }

    // The rest of the entry fills while its stop is being hit.
    void a_stop_that_has_worked_does_not_stand_for_the_rest() {
        hub().gtts_refused = "no";
        plans_.add(live_plan("CNC", 95, 0));
        book({order("E1", "partial", 50, 20)});
        QTRY_COMPARE(open().value(0).covered, 20.0);
        hub().asked();
        book({order("E1", "filled", 50, 50), order("S1", "filled", 20, 20, "sell")});
        QTRY_COMPARE(open().value(0).orders, QStringList{"S2"});
        QCOMPARE(open().value(0).covered, 30.0);
        QCOMPARE(hub().asked(), QStringList{"place sell stop_loss_limit 30 @93.1 trigger 95"});
        book({order("E1", "filled", 50, 50), order("S1", "filled", 20, 20, "sell"),
              order("S2", "filled", 30, 30, "sell")});
        QVERIFY(open().isEmpty());
    }

    // A stop order that has triggered is a limit order, and the price can fall through its limit.
    void a_stop_nobody_takes_follows_the_price_down() {
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50), order("S1", "trigger_pending", 50, 0, "sell")});
        QTRY_COMPARE(told().size(), 1);
        const qint64 id = open().value(0).id;
        hub().asked();
        book({order("E1", "filled", 50, 50), order("S1", "open", 50, 0, "sell")});
        hub().last = 90;
        plans_.chase(id);
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"change S1 to limit -1 @88.2"});
        for (int again = 0; again < 3; ++again) {
            QTRY_VERIFY(!plans_.busy(id));
            plans_.chase(id);
        }
        QCOMPARE(told().last(), "Beyond its stop and not sold: RELIANCE");
        QCOMPARE(notice().level, notifications::NotifLevel::Critical);
    }

    // Of 50 to sell 20 are sold when the order has to be replaced: 30 are left, not 50.
    void a_stop_that_filled_in_part_is_replaced_for_the_rest() {
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50), order("S1", "trigger_pending", 50, 0, "sell")});
        QTRY_COMPARE(told().size(), 1);
        const qint64 id = open().value(0).id;
        hub().asked();
        const auto partly = order("S1", "cancelled", 50, 20, "sell");
        hub().book = {partly};
        hub().held = 30;
        hub().last = 90;
        hub().changes_refused = "A partly filled order cannot be changed";
        book({order("E1", "filled", 50, 50), order("S1", "partial", 50, 20, "sell")});
        plans_.chase(id);
        QTRY_COMPARE(open().value(0).orders, QStringList{"S2"});
        QCOMPARE(hub().asked(),
                 QStringList({"change S1 to limit -1 @88.2", "cancel S1", "place sell market 30 @0 trigger 0"}));
        QCOMPARE(open().value(0).covered, 30.0);
    }

    // Its order is gone and the broker does not say what is held: the plan must not claim a cover.
    void without_an_order_the_position_is_asked_for_again() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        hub().changes_refused = hub().cancels_refused = "No such order";
        hub().position_unreadable = "timeout";
        QVERIFY(plans_.change(open().value(0).id, 96, 110, 0));
        QTRY_COMPARE(open().value(0).state, ExitState::Closing);
        QCOMPARE(open().value(0).orders, QStringList{kNoCloseAnswer});
        hub().position_unreadable.clear();
        hub().held = 50;
        hub().asked();
        now_ = now_.addSecs(600);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).state, ExitState::Active);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 96 or sell 50 at 110"});
    }

    void an_exit_nobody_confirmed_goes_with_the_position() {
        hub().unanswered = "timed out";
        hub().book_unreadable = "gateway timeout";
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().value(0), "No answer from the broker: RELIANCE");
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        hub().book_unreadable.clear();
        hub().asked();
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "MIS"), {"C1"});
        QCOMPARE(hub().asked(), QStringList{"cancel S1"});
    }

    void no_second_exit_beside_one_that_cannot_be_cancelled() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        hub().gtts = {resting("G1", 50)};
        hub().cancels_refused = "Try again later";
        hub().asked();
        const auto plans = plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC");
        QVERIFY(plans.isEmpty());
        plans_.put_back(plans, "refused");
        QTest::qWait(50);
        QCOMPARE(hub().asked(), QStringList{"cancel G1"});
        QCOMPARE(open().value(0).orders, QStringList{"G1"});
        QCOMPARE(open().value(0).state, ExitState::Active);
        QVERIFY(!plans_.at_broker(kAccount));
    }

    void a_trigger_that_fired_into_nothing_is_noticed_by_the_price() {
        plans_.add(live_plan("CNC", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_COMPARE(told().size(), 1);
        plans_.looked_ms_[kAccount] = now_.toMSecsSinceEpoch();
        hub().held = 50;
        hub().last = DataStreamManager::instance().stream.quote.ltp = 91;
        plans_.upkeep();
        QTest::qWait(50);
        QCOMPARE(told().size(), 1);
        plans_.upkeep();
        QTRY_COMPARE(told().last(), "Beyond its stop and not sold: RELIANCE");
    }

    void selling_by_hand_takes_the_trigger_order_back() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        hub().asked();
        hub().gtts = {resting("G1", 50)};
        // 20 of the 50 are sold: a trigger order for the other 30 takes the place of the first.
        BrokerPosition position;
        position.symbol = "RELIANCE";
        position.exchange = "NSE";
        position.product_type = "CNC";
        position.quantity = 30;
        DataStreamManager::instance().stream.positions = {position};
        // Shares of the same name sold for the day are another position.
        sold("X8", 10, "MIS");
        QVERIFY(plans_.sold_.isEmpty());
        sold("X9", 20, "CNC");
        QTRY_COMPARE(open().value(0).orders, QStringList{"G2"});
        QCOMPARE(open().value(0).covered, 30.0);
        book({order("E1", "filled", 50, 50)}); // the entry still says 50
        QTest::qWait(50);
        QCOMPARE(hub().asked(), QStringList({"cancel G1", "gtt sell 30 at 95 or sell 30 at 110"}));
    }

    // ── A position that another order closes ────────────────────────────────

    void closing_makes_way_first() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        QCOMPARE(plans_.make_way(kAccount, "RELIANCE", "NSE", "MIS").size(), 0);
        const auto taken = plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC");
        QCOMPARE(hub().asked(), QStringList{"cancel G1"});
        QCOMPARE(taken.size(), 1);
        QCOMPARE(open().value(0).state, ExitState::Closing);
        plans_.closing_by(taken, {"C1"});
        // Accepted is not filled.
        book({order("E1", "filled", 50, 50), order("C1", "open", 50, 10, "sell")});
        QCOMPARE(open().size(), 1);
        book({order("E1", "filled", 50, 50), order("C1", "filled", 50, 50, "sell")});
        QVERIFY(open().isEmpty());
        QVERIFY(hub().asked().isEmpty());
        QCOMPARE(told().size(), 1);
    }

    void a_close_that_is_refused_brings_the_stop_back() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        hub().held = 50;
        hub().asked();
        plans_.put_back(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), "Market closed");
        QTRY_COMPARE(open().value(0).state, ExitState::Active);
        QCOMPARE(hub().asked(), QStringList({"cancel G1", "gtt sell 50 at 95 or sell 50 at 110"}));
        QTRY_VERIFY(notice().message.startsWith("Market closed"));
    }

    void so_does_one_that_is_refused_later_or_fills_in_part() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), {"C1"});
        hub().asked();
        restart(); // and whatever happens in between
        hub().held = 30;
        BrokerOrderInfo cancelled = order("C1", "cancelled", 50, 20, "sell");
        cancelled.message = "Circuit limit";
        book({order("E1", "filled", 50, 50), cancelled});
        QTRY_COMPARE(open().value(0).covered, 30.0);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 30 at 95 or sell 30 at 110"});
        QTRY_COMPARE(told().last(), "Protected again: 30 RELIANCE");
    }

    void selling_a_part_covers_the_rest_again() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), {"C1"}, ExitPlans::Closes::Part);
        hub().asked();
        hub().held = 20;
        book({order("E1", "filled", 50, 50), order("C1", "open", 30, 0, "sell")});
        QCOMPARE(open().value(0).state, ExitState::Closing);
        book({order("E1", "filled", 50, 50), order("C1", "filled", 30, 30, "sell")});
        QTRY_COMPARE(open().value(0).covered, 20.0);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 20 at 95 or sell 20 at 110"});
        QTRY_COMPARE(told().last(), "Protected again: 20 RELIANCE");
    }

    void a_close_nobody_answered() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), {"C1"}, ExitPlans::Closes::Unanswered);
        hub().asked();
        hub().held = 20;
        const QVector<BrokerOrderInfo> now{order("E1", "filled", 50, 50), order("C1", "filled", 30, 30, "sell")};
        book(now);
        QCOMPARE(open().value(0).state, ExitState::Closing); // one more may be on its way
        now_ = now_.addSecs(21);
        book(now);
        QTRY_COMPARE(open().value(0).covered, 20.0);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 20 at 95 or sell 20 at 110"});
    }

    void there_was_nothing_left_to_close() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        hub().cancels_refused = "Trigger already executed"; // the stop has just filled
        const auto taken = plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC");
        QCOMPARE(told().size(), 1); // no alarm: the broker does not list it any more
        plans_.closed_already(taken);
        QVERIFY(open().isEmpty());
    }

    void an_exit_order_that_stays_is_said() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().gtts = {resting("G1", 50)};
        hub().cancels_refused = "Try again later";
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), {"C1"});
        QCOMPARE(told().last(), "Exit order still there: RELIANCE");
        QCOMPARE(notice().level, notifications::NotifLevel::Critical);
    }

    void the_rest_of_an_entry_is_covered_after_a_close() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "partial", 50, 20)});
        QTRY_COMPARE(open().value(0).covered, 20.0);
        plans_.closing_by(plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC"), {"C1"});
        hub().asked();
        book({order("E1", "partial", 50, 20), order("C1", "filled", 20, 20, "sell")});
        QCOMPARE(open().value(0).state, ExitState::Waiting);
        book({order("E1", "filled", 50, 50), order("C1", "filled", 20, 20, "sell")});
        QTRY_COMPARE(open().value(0).covered, 30.0);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 30 at 95 or sell 30 at 110"});
    }

    // The user closes in the very moment in which its first stop goes out.
    void a_stop_that_is_on_its_way_is_taken_back_too() {
        hub().gtts_refused = "no";
        hub().held_up = true;
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 95 or sell 50 at 110"});
        std::thread release([] {
            QThread::msleep(100);
            hub().held_up = false;
        });
        const auto taken = plans_.make_way(kAccount, "RELIANCE", "NSE", "CNC");
        release.join();
        QCOMPARE(taken.size(), 1);
        QCOMPARE(hub().asked(), QStringList({"place sell stop_loss_limit 50 @93.1 trigger 95", "cancel S1"}));
        plans_.closed_already(taken);
        QVERIFY(open().isEmpty());
    }

    // ── Changes ──────────────────────────────────────────────────────────────

    void a_stop_follows_the_price() {
        ExitPlan plan = live_plan("CNC", 95, 0);
        plan.trail = 5;
        plans_.add(plan);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(DataStreamManager::instance().feeds.size(), 1);
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        told().clear();
        price_is(102.02);
        QTRY_COMPARE(open().value(0).stop, 97.0);
        QCOMPARE(hub().asked(), QStringList{"move G1: sell 50 at 97"});
        price_is(99);
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
        QVERIFY(told().isEmpty()); // the price moving a stop is no news
        restart();
        QCOMPARE(open().value(0).stop, 97.0);
    }

    void a_broker_that_will_not_move_it_is_asked_once() {
        hub().changes_refused = "Maximum number of modifications reached";
        hub().gtts_refused = "no";
        ExitPlan plan = live_plan("MIS", 95, 0);
        plan.trail = 5;
        plans_.add(plan);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(DataStreamManager::instance().feeds.size(), 1);
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        told().clear();
        hub().orders_refused = "Trigger price too close";
        hub().cancels_refused = "not cancellable";
        hub().book = {order("S1", "trigger_pending", 50, 0, "sell")};
        price_is(102);
        QTRY_COMPARE(told(), QStringList{"The stop no longer follows the price: RELIANCE"});
        QCOMPARE(open().value(0).stop, 95.0);
        QCOMPARE(open().value(0).orders, QStringList{"S1"});
        hub().asked();
        price_is(110);
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
    }

    void the_user_moves_the_stop() {
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        const qint64 id = open().value(0).id;
        QVERIFY(plans_.change(id, 97, 0, 0));
        QVERIFY(!plans_.change(id, 98, 0, 0)); // one at a time
        QTRY_COMPARE(told().last(), "Stop and target changed: RELIANCE");
        QCOMPARE(open().value(0).stop, 97.0);
        QCOMPARE(hub().asked(), QStringList{"change S1 to stop_loss_limit 50 @95.05"});
        // A target joins it: the stop order stays, and the price is watched.
        QVERIFY(plans_.change(id, 97, 110, 0));
        QTRY_COMPARE(open().value(0).target, 110.0);
        QTRY_COMPARE(DataStreamManager::instance().feeds.size(), 1);
        // A stop the price has passed would sell at once.
        QTRY_VERIFY(!plans_.busy(id));
        QVERIFY(plans_.change(id, 101, 110, 0));
        QTRY_COMPARE(told().last(), "Stop and target not changed: RELIANCE");
        QCOMPARE(open().value(0).stop, 97.0);
    }

    void a_refused_change_brings_the_old_stop_back() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        hub().changes_refused = "no";
        hub().refuse_gtt_at = 99.5;
        hub().orders_refused = "Trigger price too close";
        QVERIFY(plans_.change(open().value(0).id, 99.5, 110, 0));
        QTRY_COMPARE(told().last(), "Stop and target not changed: RELIANCE");
        QCOMPARE(open().value(0).stop, 95.0);
        QCOMPARE(open().value(0).covered, 50.0);
        QCOMPARE(open().value(0).orders, QStringList{"G2"});
        QCOMPARE(hub().asked().last(), "gtt sell 50 at 95 or sell 50 at 110");
    }

    // The stop fills while the user moves it: no new one for shares that are gone.
    void a_change_that_comes_too_late() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        hub().changes_refused = "Trigger already executed";
        hub().cancels_refused = "Trigger already executed";
        hub().held = 0;
        QVERIFY(plans_.change(open().value(0).id, 96, 110, 0));
        QTRY_COMPARE(plans_.unseen_.size(), 1);
        QCOMPARE(hub().asked(), QStringList({"move G1: sell 50 at 96 or sell 50 at 110", "cancel G1"}));
    }

    void a_position_that_is_held_is_protected_at_once() {
        ExitPlan plan = live_plan("CNC");
        plan.entry_order_id.clear();
        plans_.add(plan, 50);
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 95 or sell 50 at 110"});
        book({}); // it has no entry order to look for
        QCOMPARE(open().size(), 1);
        plans_.cancel(open().value(0).id);
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"cancel G1"});
        QVERIFY(open().isEmpty());
    }

    void a_position_too_large_for_one_order_gets_several() {
        ExitPlan plan = live_plan("NRML", 95, 0);
        plan.entry_order_id.clear();
        hub().most = 20;
        plans_.add(plan, 50);
        QTRY_COMPARE(hub().waiting(), 3);
        QCOMPARE(hub().asked(), QStringList({"gtt sell 20 at 95", "gtt sell 20 at 95", "gtt sell 10 at 95"}));
        QTRY_COMPARE(open().size(), 3);
    }

    // ── Requests that nobody answers, and a terminal that ends in between ────

    void a_trigger_order_without_an_answer_is_looked_for() {
        hub().unanswered = "Order outcome unknown: timed out";
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).orders, QStringList{"G1"});
        QCOMPARE(hub().asked(), QStringList{"gtt sell 50 at 95 or sell 50 at 110"}); // one, not two
        QCOMPARE(open().value(0).asked, 0.0);
        QTRY_COMPARE(told(), QStringList{"Protected: 50 RELIANCE"});
    }

    void one_that_never_arrived_goes_out_again() {
        hub().lost = "timed out";
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).orders, QStringList{"G2"});
        QCOMPARE(hub().asked().size(), 2);
    }

    void while_nobody_can_say_nothing_more_goes_out() {
        hub().unanswered = "timed out";
        hub().book_unreadable = "gateway timeout";
        plans_.add(live_plan("CNC"));
        const QVector<BrokerOrderInfo> now{order("E1", "filled", 50, 50)};
        book(now);
        QTRY_COMPARE(told(), QStringList{"No answer from the broker: RELIANCE"});
        QCOMPARE(hub().asked().size(), 1);
        restart(); // the question is written down
        QCOMPARE(open().value(0).asked, 50.0);
        book(now);
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());
        hub().book_unreadable.clear();
        now_ = now_.addSecs(31);
        plans_.upkeep();
        QTRY_COMPARE(open().value(0).orders, QStringList{"G1"});
        QVERIFY(hub().asked().isEmpty()); // found, not placed again
        QTRY_COMPARE(told().last(), "Protected: 50 RELIANCE");
    }

    void an_entry_is_stored_before_it_goes_out() {
        ExitPlan plan = live_plan("CNC");
        plan.entry_order_id.clear();
        plan.ordered = 50;
        const qint64 id = plans_.expect(plan);
        QVERIFY(id > 0);
        restart();
        QCOMPARE(open().value(0).state, ExitState::Sending);
        book({order("E7", "filled", 50, 50)}); // the answer is still to come
        QCOMPARE(open().value(0).state, ExitState::Sending);
        plans_.entry_accepted(id, "E7");
        QTRY_COMPARE(open().value(0).covered, 50.0);
        // The same order sent again after a timeout is answered with the first one's number.
        const qint64 again = plans_.expect(plan);
        plans_.entry_accepted(again, "E7");
        QCOMPARE(open().size(), 1);
        plans_.entry_refused(plans_.expect(plan));
        QCOMPARE(open().size(), 1);
    }

    void an_entry_without_an_answer_is_looked_for() {
        ExitPlan plan = live_plan("CNC");
        plan.entry_order_id.clear();
        plan.ordered = 50;
        book({order("E1", "open", 50, 0)}); // an older one just like it
        const qint64 id = plans_.expect(plan);
        plans_.entry_unanswered(id);
        QCOMPARE(open().value(0).state, ExitState::Sending);
        book({order("E1", "open", 50, 0), order("E2", "filled", 50, 50)});
        QCOMPARE(open().value(0).entry_order_id, "E2");
        QTRY_COMPARE(open().value(0).covered, 50.0);
        // One that is not there after two minutes never arrived.
        plan.symbol = "TCS";
        plans_.entry_unanswered(plans_.expect(plan));
        QCOMPARE(open().size(), 2);
        now_ = now_.addSecs(130);
        book({order("E1", "open", 50, 0), order("E2", "filled", 50, 50)});
        QCOMPARE(open().size(), 1);
        QCOMPARE(told().last(), "TCS");
    }

    void an_older_order_is_not_the_one_that_got_no_answer() {
        ExitPlan sent = live_plan("MIS", 95, 0);
        sent.entry_order_id.clear();
        const qint64 id = plans_.expect(sent);
        restart(); // the order book of before is not known any more
        plans_.entry_unanswered(id);
        auto first = order("E0", "filled", 50, 50);
        first.timestamp = now_.addSecs(-3600).toString(Qt::ISODate);
        book({first});
        QVERIFY(open().value(0).entry_order_id.isEmpty());
        auto second = order("E1", "filled", 50, 50);
        second.timestamp = now_.toString(Qt::ISODate);
        book({first, second});
        QCOMPARE(open().value(0).entry_order_id, "E1");
    }

    void a_changed_entry_has_a_new_number() {
        plans_.add(live_plan("CNC"));
        plans_.order_replaced(kAccount, "E1", "E2");
        book({order("E1", "cancelled", 50, 0), order("E2", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
    }

    void a_live_plan_is_kept_over_a_restart() {
        plans_.add(live_plan("CNC"));
        restart();
        QCOMPARE(open().size(), 1);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        restart();
        QCOMPARE(open().value(0).covered, 50.0);
        QCOMPARE(open().value(0).orders, QStringList{"G1"});
        QCOMPARE(open().value(0).stop, 95.0);
    }

    void on_paper_the_live_stops_rest() {
        plans_.add(live_plan("CNC", 95, 0));
        QCOMPARE(plans_.needs_terminal(), QStringList{"RELIANCE · stop 95.00 goes in when the order has filled"});
        AccountManager::instance().live = false;
        QVERIFY(open().isEmpty());
        QCOMPARE(plans_.needs_terminal(kAccount).size(), 1); // and the user is asked before they do
        book({order("E1", "filled", 50, 50)});
        plans_.upkeep();
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty()); // nothing of it reaches the paper engine
        AccountManager::instance().live = true;
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QVERIFY(plans_.needs_terminal().isEmpty()); // a trigger order lives at the broker
    }

    // ── From day to day ──────────────────────────────────────────────────────

    void a_day_order_goes_in_again_the_next_morning() {
        plans_.add(live_plan("NRML", 95, 0));
        BrokerRegistry::instance().broker.can.trigger_orders = false;
        plans_.change(open().value(0).id, 95, 0, 0); // now it can only rest in the book
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        QCOMPARE(open().value(0).orders, QStringList{"S1"});
        told().clear();
        hub().asked();

        now_ = ist(28, 15, 45); // the exchange has closed and dropped the order
        book({order("E1", "filled", 50, 50), order("S1", "cancelled", 50, 0, "sell")});
        QCOMPARE(open().value(0).state, ExitState::Overnight);
        QCOMPARE(told(), QStringList{"Stop order ended with the day: RELIANCE"});
        plans_.upkeep();
        restart(); // the terminal is closed for the night
        now_ = ist(29, 9, 5);
        plans_.upkeep(); // not open yet
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty());

        now_ = ist(29, 9, 16);
        hub().held = 30; // 20 were sold elsewhere
        plans_.upkeep();
        QTRY_COMPARE(open().value(0).state, ExitState::Active);
        QCOMPARE(hub().asked(), QStringList{"place sell stop_loss_limit 30 @93.1 trigger 95"});
        QCOMPARE(open().value(0).covered, 30.0);
        QTRY_COMPARE(told().last(), "Protected: 30 RELIANCE");
        book({order("S2", "trigger_pending", 30, 0, "sell")}); // yesterday's orders are no longer listed
        QCOMPARE(open().value(0).covered, 30.0);
    }

    void an_order_the_book_forgot_overnight_goes_in_again() {
        BrokerRegistry::instance().broker.can.trigger_orders = false;
        plans_.add(live_plan("NRML", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        book({order("E1", "filled", 50, 50)}); // the book may be a moment behind
        QCOMPARE(open().value(0).state, ExitState::Active);
        now_ = ist(29, 9, 20);
        book({});
        QCOMPARE(open().value(0).state, ExitState::Overnight);
        hub().held = 0; // and the position was closed in the meantime
        plans_.upkeep();
        QTRY_COMPARE(plans_.unseen_.size(), 1);
        QCOMPARE(open().size(), 1); // lists have gaps in the morning
        now_ = now_.addSecs(31);
        plans_.upkeep();
        QTRY_VERIFY(open().isEmpty());
        QCOMPARE(told().last(), "RELIANCE");
    }

    void a_morning_without_an_answer_is_said() {
        BrokerRegistry::instance().broker.can.trigger_orders = false;
        plans_.add(live_plan("NRML", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        now_ = ist(29, 9, 16);
        book({});
        told().clear();
        hub().asked();
        hub().position_unreadable = "Not signed in";
        const qint64 id = open().value(0).id;
        for (int look = 1; look <= 4; ++look) {
            plans_.upkeep();
            QTRY_COMPARE(plans_.unread_.value(id), look);
            now_ = now_.addSecs(31);
        }
        QCOMPARE(told(), QStringList{"NOT PROTECTED for now: RELIANCE"}); // once
        QCOMPARE(notice().level, notifications::NotifLevel::Critical);
        hub().position_unreadable.clear();
        hub().held = 50;
        plans_.upkeep();
        QTRY_COMPARE(told().last(), "Protected: 50 RELIANCE");
        QTest::qWait(50);
        QCOMPARE(told().last(), "Protected: 50 RELIANCE"); // the new order is not looked for since yesterday
    }

    void a_gap_beyond_the_stop_is_sold_at_the_open() {
        BrokerRegistry::instance().broker.can.trigger_orders = false;
        plans_.add(live_plan("NRML", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        now_ = ist(29, 9, 16);
        book({});
        hub().asked();
        hub().held = 50;
        hub().last = 91;
        plans_.upkeep();
        QTRY_COMPARE(open().value(0).state, ExitState::Closing);
        QCOMPARE(hub().asked(), QStringList{"place sell market 50 @0 trigger 0"});
    }

    void a_stop_set_in_the_evening_waits_for_the_market() {
        BrokerRegistry::instance().broker.can.trigger_orders = false;
        now_ = ist(28, 20, 0);
        ExitPlan plan = live_plan("NRML", 95, 0);
        plan.entry_order_id.clear();
        plans_.add(plan, 50);
        QTRY_COMPARE(told(), QStringList{"Waits for the market: RELIANCE"});
        QVERIFY(hub().asked().isEmpty());
        now_ = ist(29, 9, 16);
        hub().held = 50;
        plans_.upkeep();
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"place sell stop_loss_limit 50 @93.1 trigger 95"});
    }

    void an_intraday_stop_ends_quietly_with_the_day() {
        plans_.add(live_plan("MIS", 95, 0));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        told().clear();
        now_ = ist(28, 15, 45);
        book({order("E1", "filled", 50, 50), order("S1", "cancelled", 50, 0, "sell")});
        QVERIFY(open().isEmpty());
        QVERIFY(told().isEmpty());
    }

    // ── Trigger orders and positions, looked at from time to time ────────────

    void a_trigger_order_that_did_its_work() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        told().clear();
        hub().asked();
        // It fired: the broker lists it no longer, and its order has filled.
        sold("X1", 50, "CNC");
        plans_.check_triggers(kAccount);
        QTRY_VERIFY(open().isEmpty());
        QVERIFY(told().isEmpty());
        QVERIFY(hub().asked().isEmpty()); // nothing to take back
    }

    // It fired while the terminal was closed: nobody saw the sale.
    void a_trigger_order_that_worked_unseen_is_no_alarm() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        told().clear();
        hub().held = 0;
        plans_.on_triggers(kAccount, {});
        QCOMPARE(plans_.suspects_.size(), 1);
        plans_.on_triggers(kAccount, {});
        QTRY_VERIFY(open().isEmpty());
        QVERIFY(told().isEmpty());
    }

    void a_trigger_order_removed_at_the_broker_is_said() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        told().clear();
        hub().held = 50;
        now_ = now_.addSecs(600);
        plans_.upkeep(); // looks at the trigger orders every few minutes
        QTRY_COMPARE(plans_.suspects_.size(), 1);
        QCOMPARE(OrderWatch::instance().watched, kAccount); // is there an order that explains it?
        QVERIFY(told().isEmpty());
        plans_.on_triggers(kAccount, {});
        QTRY_COMPARE(told(), QStringList{"No longer protected: RELIANCE"});
        QVERIFY(notice().message.contains("does not list"));
        QVERIFY(open().isEmpty());
    }

    void one_of_two_trigger_orders_removed() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "partial", 50, 20)});
        QTRY_COMPARE(open().value(0).covered, 20.0);
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        hub().held = 50;
        hub().asked();
        plans_.on_triggers(kAccount, {resting("G2", 30)});
        plans_.on_triggers(kAccount, {resting("G2", 30)});
        QTRY_COMPARE(told().last(), "Only partly protected: RELIANCE");
        QCOMPARE(open().value(0).covered, 30.0);
        QCOMPARE(open().value(0).orders, QStringList{"G2"});
        book({order("E1", "filled", 50, 50)});
        QTest::qWait(50);
        QVERIFY(hub().asked().isEmpty()); // somebody wanted it that way
    }

    void a_trigger_order_that_fired_without_filling_is_said() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(open().value(0).covered, 50.0);
        QTRY_VERIFY(!plans_.busy(open().value(0).id));
        hub().held = 50;
        GttOrder fired = resting("G1", 50);
        fired.status = "triggered";
        plans_.on_triggers(kAccount, {fired});
        book({order("E1", "filled", 50, 50), order("X1", "open", 50, 0, "sell")});
        plans_.on_triggers(kAccount, {fired});
        QTRY_COMPARE(told().last(), "No longer protected: RELIANCE");
        QVERIFY(notice().message.contains("has not filled"));
    }

    // Closed in the broker's own app: its trigger order would open a new position.
    void a_position_closed_elsewhere_takes_its_stop_along() {
        plans_.add(live_plan("NRML"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        hub().held = 0;
        plans_.look_for_closed(kAccount);
        QTRY_COMPARE(plans_.unseen_.size(), 1);
        QVERIFY(hub().asked().isEmpty()); // once may be a gap in the list
        plans_.look_for_closed(kAccount);
        QTRY_VERIFY(open().isEmpty());
        QTRY_COMPARE(hub().waiting(), 1);
        QCOMPARE(hub().asked(), QStringList{"cancel G1"});
        QVERIFY(notice().message.contains("was closed"));
    }

    void shares_that_are_in_no_list_keep_theirs() {
        plans_.add(live_plan("CNC"));
        book({order("E1", "filled", 50, 50)});
        QTRY_COMPARE(told().size(), 1);
        hub().asked();
        hub().held = 0;
        const qint64 id = open().value(0).id;
        for (int look = 1; look <= 3; ++look) {
            plans_.look_for_closed(kAccount);
            QTRY_COMPARE(plans_.unseen_.value(id), look);
        }
        QCOMPARE(open().size(), 1);
        QVERIFY(hub().asked().isEmpty());
        QCOMPARE(told().last(), "Not held any more? RELIANCE");
        QCOMPARE(told().size(), 2); // said once
    }

    // ── In the paper engine ──────────────────────────────────────────────────

    void a_paper_stop_waits_for_its_entry() {
        const PtOrder entry = paper("buy", "limit", 10, 95);
        plans_.add_paper(book_, entry.id, 90, 99);
        price(99.5); // the target's price, but nothing has been bought
        price(89);   // fills the limit order, and is beyond the stop: out again at the next look
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
        QCOMPARE(pt_get_trades(book_).size(), 2);
        QVERIFY(plans_.plans_of(book_).isEmpty());
        price(89);
        QCOMPARE(held(book_, "RELIANCE", "short"), 0.0); // and never the other way round
    }

    void a_paper_short_has_its_stop_above() {
        const PtOrder entry = paper("sell", "market", 10, 100);
        plans_.add_paper(book_, entry.id, 104, 92);
        price(97);
        QCOMPARE(held(book_, "RELIANCE", "short"), 10.0);
        price(104.5);
        QCOMPARE(held(book_, "RELIANCE", "short"), 0.0);
        QCOMPARE(pt_get_trades(book_).first().price, 104.5); // the latest: a stop fills where the market is
    }

    void a_paper_stop_follows_the_price() {
        const PtOrder entry = paper("buy", "market", 10, 100);
        plans_.add_paper(book_, entry.id, 95, 0, 5);
        price(103);
        QCOMPARE(plans_.plans_of(book_).value(0).stop, 98.0);
        price(99);
        QCOMPARE(held(book_, "RELIANCE", "long"), 10.0);
        price(97.9);
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
    }

    void each_entry_has_its_own_stop() {
        const PtOrder first = paper("buy", "market", 10, 100);
        plans_.add_paper(book_, first.id, 90, 0);
        const PtOrder second = paper("buy", "market", 5, 100);
        plans_.add_paper(book_, second.id, 97, 0);
        price(96);
        QCOMPARE(held(book_, "RELIANCE", "long"), 10.0);
        price(89);
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
    }

    void a_closed_position_takes_its_stop_along() {
        const PtOrder entry = paper("buy", "market", 10, 100);
        plans_.add_paper(book_, entry.id, 90, 110);
        paper("sell", "market", 10, 101);
        QVERIFY(plans_.plans_of(book_).isEmpty());
        paper("sell", "market", 10, 101); // a new position, the other way
        price(89);
        QCOMPARE(held(book_, "RELIANCE", "short"), 10.0);
    }

    void only_the_opening_part_of_a_reversal_is_protected() {
        paper("sell", "market", 10, 100);
        const PtOrder reversal = paper("buy", "limit", 15, 100);
        plans_.add_paper(book_, reversal.id, 95, 0);
        price(99);
        QCOMPARE(plans_.plans_of(book_).value(0).covered, 5.0);
        price(94);
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
        QCOMPARE(held(book_, "RELIANCE", "short"), 0.0);
    }

    void changing_the_entry_keeps_its_stop() {
        const PtOrder entry = paper("buy", "limit", 10, 95);
        plans_.add_paper(book_, entry.id, 90, 0);
        const PtOrder changed = pt_modify_order(entry.id, 20, 96);
        QCOMPARE(plans_.plans_of(book_).value(0).entry_order_id, changed.id);
        price(95.5);
        QCOMPARE(plans_.plans_of(book_).value(0).covered, 20.0);
        pt_cancel_order(paper("buy", "limit", 1, 50).id);
        const PtOrder other = paper("buy", "limit", 10, 80);
        plans_.add_paper(book_, other.id, 70, 0);
        QCOMPARE(plans_.plans_of(book_).size(), 2);
        pt_cancel_order(other.id);
        QCOMPARE(plans_.plans_of(book_).size(), 1);
    }

    void a_paper_stop_survives_a_restart() {
        const PtOrder entry = paper("buy", "market", 10, 100);
        plans_.add_paper(book_, entry.id, 90, 0);
        restart();
        price(89);
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
        restart();
        QVERIFY(plans_.plans_of(book_).isEmpty());
    }

    // ── The paper engine's own rules ─────────────────────────────────────────

    void products_are_separate_positions() {
        paper("buy", "market", 10, 100, "CNC");
        paper("sell", "market", 4, 100, "MIS"); // an intraday short, the holding stays
        QCOMPARE(held(book_, "RELIANCE", "long", "CNC"), 10.0);
        QCOMPARE(held(book_, "RELIANCE", "short", "MIS"), 4.0);
        paper("buy", "market", 6, 110, "MIS");
        QCOMPARE(held(book_, "RELIANCE", "long", "MIS"), 2.0);
        const auto intraday = PaperTradingRepository::instance().find_position(book_, "RELIANCE", "long", "MIS");
        pt_convert_position_product(intraday->id, "CNC"); // joins the holding: 10 at 100 and 2 at 110
        const auto all = PaperTradingRepository::instance().find_position(book_, "RELIANCE", "long", "CNC");
        QCOMPARE(all->quantity, 12.0);
        QVERIFY(std::abs(all->entry_price - (1000 + 220) / 12.0) < 1e-9);
        QCOMPARE(held(book_, "RELIANCE", "long", "MIS"), 0.0);
        paper("sell", "market", 1, 100, "MIS");
        const auto sold = PaperTradingRepository::instance().find_position(book_, "RELIANCE", "short", "MIS");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pt_convert_position_product(sold->id, "CNC"));
    }

    void intraday_ends_with_its_exchange() {
        namespace mk = fincept::core::market;
        paper("buy", "market", 10, 100, "MIS", "RELIANCE", "NSE");
        paper("buy", "market", 10, 100, "MIS", "CRUDEOIL19JAN27FUT", "MCX");
        paper("buy", "market", 10, 100, "NRML", "NIFTY28JAN27FUT", "NFO");
        // As if the day of the trades were 28 December 2026 at 11:30 in India.
        const QDateTime traded(QDate(2026, 12, 28), QTime(6, 0), QTimeZone::UTC);
        const PtCloseAfter close = [&](const QString&, const QString& exchange, const QDateTime&) {
            return mk::session_close_utc(*mk::venue_by_code(exchange),
                                         mk::trading_date(*mk::venue_by_code(exchange), traded));
        };
        const auto at = [](int hour, int minute) {
            return QDateTime(QDate(2026, 12, 28), QTime(hour, minute), QTimeZone::UTC);
        };
        QCOMPARE(pt_settle_sessions(book_, close, at(9, 59)), 0);
        QCOMPARE(pt_settle_sessions(book_, close, at(10, 1)), 1); // NSE closes 15:30 IST
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
        QCOMPARE(held(book_, "CRUDEOIL19JAN27FUT", "long"), 10.0);
        QCOMPARE(pt_settle_sessions(book_, close, at(18, 26)), 1); // MCX 23:55 IST
        QCOMPARE(held(book_, "NIFTY28JAN27FUT", "long"), 10.0);    // carried overnight
    }

    void shares_that_end_like_options_are_shares() {
        QVERIFY(!pt_is_option("RELIANCE"));
        QVERIFY(!pt_is_option("BAJFINANCE"));
        QVERIFY(pt_is_option("NIFTY28DEC2624000CE"));
        QVERIFY(pt_is_option("RELIANCE28DEC261320PE"));
    }

    void leverage_and_liquidation() {
        const double cash = pt_get_portfolio(book_).balance;
        const PtOrder entry =
            pt_place_order(book_, "BTC/USDT", "buy", "limit", 2, 50'000, std::nullopt, false, "", "", "", 10);
        QCOMPARE(cash - pt_get_portfolio(book_).balance, 10'000.0);
        OrderMatcher::instance().add_order(entry);
        price(50'000, "BTC/USDT");
        const auto position = PaperTradingRepository::instance().find_position(book_, "BTC/USDT", "long", {});
        QCOMPARE(position->leverage, 10.0);
        QCOMPARE(*position->liquidation_price, 45'250.0); // 10% of margin, but for 0.5%
        QCOMPARE(pt_liquidate(book_, "BTC/USDT", 45'300), 0);
        QCOMPARE(pt_liquidate(book_, "BTC/USDT", 45'000), 1);
        QCOMPARE(held(book_, "BTC/USDT", "long"), 0.0);
        QCOMPARE(cash - pt_get_portfolio(book_).balance, 9'500.0); // never more than the margin
    }

    void a_contract_counts_with_its_size() {
        const char* call = "AAPL  270115C00190000";
        const double cash = pt_get_portfolio(book_).balance;
        paper("buy", "market", 2, 4.20, "CNC", call, "NASDAQ");
        const auto position = PaperTradingRepository::instance().find_position(book_, call, "long", {});
        QCOMPARE(position->worth, 100.0);
        QCOMPARE(position->cost(), 840.0);
        QCOMPARE(position->held_margin, 840.0);
        price(5, call);
        QCOMPARE(PaperTradingRepository::instance().find_position(book_, call, "long", {})->unrealized_pnl, 160.0);
        paper("sell", "market", 2, 5, "CNC", call, "NASDAQ");
        const double fees = (840 + 1000) * pt_get_portfolio(book_).fee_rate;
        QVERIFY(std::abs(pt_get_portfolio(book_).balance - (cash + 160 - fees)) < 1e-6);
        const PtStats stats = pt_get_stats(book_);
        QCOMPARE(stats.turnover, 1840.0);
        QCOMPARE(stats.today_pnl, 160.0);
        QCOMPARE(stats.profit_factor, 0.0); // nothing was lost: there is no factor

        // A lot where the broker counts lots. The position keeps the size it was opened with.
        pt_set_contract_worth(book_, "CRUDEOIL", 100);
        paper("buy", "market", 1, 5'000, "NRML", "CRUDEOIL", "MCX");
        pt_set_contract_worth(book_, "CRUDEOIL", 10);
        paper("sell", "market", 1, 5'010, "NRML", "CRUDEOIL", "MCX");
        QCOMPARE(pt_get_trades(book_).first().pnl, 1'000.0);
    }

    void a_fill_that_could_not_be_saved_is_tried_again() {
        const PtOrder entry = paper("buy", "limit", 10, 95);
        QVERIFY(Database::instance().begin_transaction().is_ok()); // the engine cannot begin its own
        price(94);
        QCOMPARE(held(book_, "RELIANCE", "long"), 0.0);
        QVERIFY(Database::instance().rollback().is_ok());
        price(94);
        QCOMPARE(held(book_, "RELIANCE", "long"), 10.0);
    }
};

} // namespace fincept::trading

QTEST_GUILESS_MAIN(fincept::trading::TstExitPlans)
#include "tst_exit_plans.moc"
