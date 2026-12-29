// Unit tests for src/algo_engine/BrokerFill.h: an order of a deployment that went out as several
// orders, because the exchange takes only so much in one, is still one order for the deployment.

#include "algo_engine/BrokerFill.h"

#include <QTest>

using namespace fincept::algo;

namespace {
FillCheck filled(double qty, double price) {
    return {FillOutcome::Filled, qty, price, qty, QStringLiteral("complete")};
}
FillCheck dead(double qty, double of, double price, const QString& detail) {
    return {FillOutcome::Dead, qty, price, of, detail};
}
FillCheck still_open(double qty, double of, double price) {
    return {FillOutcome::Unconfirmed, qty, price, of, QStringLiteral("still 'OPEN' at the broker")};
}
} // namespace

class TstAlgoBrokerFill : public QObject {
    Q_OBJECT
  private slots:
    void a_reference_names_every_order() {
        QCOMPARE(order_reference({"240101000000001"}), "240101000000001");
        QCOMPARE(orders_of_reference("240101000000001"), QStringList{"240101000000001"});
        const QStringList three{"A-1", "A-2", "A-3"};
        QCOMPARE(orders_of_reference(order_reference(three)), three);
        QCOMPARE(orders_of_reference(" A-1 , ,A-2,"), (QStringList{"A-1", "A-2"}));
        QVERIFY(orders_of_reference("").isEmpty());
        QVERIFY(orders_of_reference("  ").isEmpty());
        QCOMPARE(order_reference({}), "");
    }

    void one_order_stays_as_it_is() {
        const FillCheck one = combined_fill({dead(3, 10, 101.5, "rejected: margin")});
        QVERIFY(one.outcome == FillOutcome::Dead);
        QCOMPARE(one.filled_qty, 3.0);
        QCOMPARE(one.avg_price, 101.5);
        QCOMPARE(one.ordered_qty, 10.0);
        QCOMPARE(one.detail, "rejected: margin");
    }

    void all_filled_at_the_weighted_price() {
        const FillCheck all = combined_fill({filled(1755, 100), filled(1755, 101), filled(390, 105)});
        QVERIFY(all.outcome == FillOutcome::Filled);
        QCOMPARE(all.filled_qty, 3900.0);
        QCOMPARE(all.ordered_qty, 3900.0);
        QCOMPARE(all.avg_price, (1755 * 100.0 + 1755 * 101.0 + 390 * 105.0) / 3900);
    }

    void a_price_that_is_not_reported_does_not_count_as_zero() {
        QCOMPARE(combined_fill({filled(100, 50), filled(300, 0)}).avg_price, 50.0);
        QCOMPARE(combined_fill({filled(100, 0), filled(300, 0)}).avg_price, 0.0); // the caller's own then
        QCOMPARE(combined_fill({filled(100, 0), filled(300, 0)}).filled_qty, 400.0);
    }

    void one_unknown_order_leaves_the_whole_unknown() {
        for (const auto& parts : {QVector<FillCheck>{filled(1755, 100), still_open(0, 390, 0)},
                                  QVector<FillCheck>{still_open(0, 390, 0), filled(1755, 100)},
                                  QVector<FillCheck>{dead(0, 1755, 0, "rejected"), still_open(0, 390, 0)},
                                  QVector<FillCheck>{still_open(0, 390, 0), dead(0, 1755, 0, "rejected")}}) {
            const FillCheck all = combined_fill(parts);
            QVERIFY(all.outcome == FillOutcome::Unconfirmed);
            QVERIFY(all.detail.contains("still 'OPEN' at the broker"));
        }
        // Nothing was asked for, so nothing is known.
        QVERIFY(combined_fill({}).outcome == FillOutcome::Unconfirmed);
    }

    void a_dead_order_ends_it_with_what_has_filled() {
        const FillCheck part = combined_fill({filled(1755, 100), dead(45, 390, 102, "cancelled")});
        QVERIFY(part.outcome == FillOutcome::Dead);
        QCOMPARE(part.filled_qty, 1800.0);
        QCOMPARE(part.ordered_qty, 2145.0);
        QCOMPARE(part.avg_price, (1755 * 100.0 + 45 * 102.0) / 1800);
        QCOMPARE(part.detail, "cancelled");

        const FillCheck none =
            combined_fill({dead(0, 1755, 0, "rejected: margin"), dead(0, 390, 0, "rejected: margin")});
        QVERIFY(none.outcome == FillOutcome::Dead);
        QCOMPARE(none.filled_qty, 0.0);
        QCOMPARE(none.detail, "rejected: margin"); // said once
        QCOMPARE(combined_fill({dead(0, 1, 0, "a"), dead(0, 1, 0, "b")}).detail, "a; b");
    }
};

QTEST_APPLESS_MAIN(TstAlgoBrokerFill)
#include "tst_algo_broker_fill.moc"
