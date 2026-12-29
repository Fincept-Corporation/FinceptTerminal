// What two looks at an order book tell about its orders (OrderEvents.h, order_state()).

#include "trading/OrderEvents.h"

#include <QTest>

using namespace fincept::trading;

namespace {

BrokerOrderInfo order(const QString& id, const QString& status, double filled = 0) {
    BrokerOrderInfo o;
    o.order_id = id;
    o.symbol = "RELIANCE";
    o.quantity = 10;
    o.status = status;
    o.filled_qty = filled;
    return o;
}

} // namespace

class TstOrderEvents : public QObject {
    Q_OBJECT

  private slots:
    void broker_words_become_one_set() {
        QCOMPARE(order_state("COMPLETE"), "filled");
        QCOMPARE(order_state("TRIGGER PENDING"), "trigger_pending");
        QCOMPARE(order_state("PART_TRADED"), "partial");
        QCOMPARE(order_state("Canceled"), "cancelled");
        QCOMPARE(order_state("AMO REQ RECEIVED"), "open"); // unknown words count as working
        QVERIFY(order_is_done("rejected"));
        QVERIFY(!order_is_done("OPEN PENDING"));
        QVERIFY(!order_is_done(""));
    }

    void each_change_is_told_once() {
        const QVector<BrokerOrderInfo> before{order("1", "open"), order("2", "trigger_pending"), order("3", "open", 4),
                                              order("4", "open"), order("5", "filled", 10)};
        const QVector<BrokerOrderInfo> now{order("1", "filled", 10), order("2", "open"), order("3", "partial", 7),
                                           order("4", "rejected"), order("5", "filled", 10)};
        const auto events = order_events(before, now);
        QCOMPARE(events.size(), 4);
        QCOMPARE(events[0].kind, OrderEventKind::Filled);
        QCOMPARE(events[0].filled_now, 10.0);
        QCOMPARE(events[1].kind, OrderEventKind::Triggered);
        QCOMPARE(events[2].kind, OrderEventKind::PartlyFilled);
        QCOMPARE(events[2].filled_now, 3.0);
        QCOMPARE(events[3].kind, OrderEventKind::Refused);
        QVERIFY(order_events(now, now).isEmpty());
    }

    void an_order_first_seen_when_it_is_already_filled() {
        const auto events = order_events({}, {order("9", "filled", 10), order("10", "open"), order("11", "pending")});
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.first().order.order_id, "9");
    }

    void the_rest_of_a_partly_filled_order_can_be_cancelled() {
        const auto events = order_events({order("1", "partial", 4)}, {order("1", "cancelled", 6)});
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.first().kind, OrderEventKind::Cancelled);
        QCOMPARE(events.first().filled_now, 2.0);
    }
};

QTEST_GUILESS_MAIN(TstOrderEvents)
#include "tst_order_events.moc"
