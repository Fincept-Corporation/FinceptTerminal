// Quantity from risk, and what a trade risks and can make (TradeSizing.h).

#include "trading/OrderTemplate.h"
#include "trading/TradeSizing.h"

#include <QTest>

using namespace fincept::trading;

class TstTradeSizing : public QObject {
    Q_OBJECT

  private slots:
    void the_quantity_that_loses_the_risk() {
        QCOMPARE(quantity_for_risk(2500, 100, 98, 1), 1250.0);
        QCOMPARE(quantity_for_risk(2500, 98, 100, 1), 1250.0);  // a short: the stop is above
        QCOMPARE(quantity_for_risk(2500, 100, 97, 1), 833.0);   // never more than the risk
        QCOMPARE(quantity_for_risk(2500, 100, 98, 75), 1200.0); // whole lots of 75
        QCOMPARE(quantity_for_risk(100, 100, 98, 75), 0.0);     // not even one
        QCOMPARE(quantity_for_risk(0.3, 1.1, 1.0, 1), 3.0);     // 2.9999999999999996 is 3
        QCOMPARE(quantity_for_risk(100, 50000, 49000, 0), 0.1); // crypto: fractions
    }

    void nothing_to_go_by() {
        QCOMPARE(quantity_for_risk(2500, 100, 100, 1), 0.0);
        QCOMPARE(quantity_for_risk(2500, 0, 98, 1), 0.0);
        QCOMPARE(quantity_for_risk(2500, 100, 0, 1), 0.0);
        QCOMPARE(quantity_for_risk(-5, 100, 98, 1), 0.0);
    }

    void option_contracts_count_a_hundredfold() {
        QCOMPARE(value_per_point("AAPL  270115C00190000"), 100.0);
        QCOMPARE(value_per_point("SPXW270115P05800000"), 100.0);
        QCOMPARE(value_per_point("AAPL"), 1.0);
        QCOMPARE(value_per_point("NIFTY28DEC2624000CE"), 1.0);
        QCOMPARE(quantity_for_risk(500, 4.2, 3.2, 1, 100), 5.0);
    }

    void too_large_for_one_order() {
        QCOMPARE(limit_in_lots(1800, 65), 1755);
        QCOMPARE(limit_in_lots(1801, 65), 1755);
        QCOMPARE(limit_in_lots(601, 30), 600);
        QCOMPARE(limit_in_lots(0, 65), 0);
        QCOMPARE(order_pieces(5000, 1755), QVector<double>({1755, 1755, 1490}));
        QCOMPARE(order_pieces(3510, 1755), QVector<double>({1755, 1755}));
        QCOMPARE(order_pieces(1755, 1755), QVector<double>({1755}));
        QCOMPARE(order_pieces(0.5, 0), QVector<double>({0.5}));
    }

    void levels_in_percent() {
        QCOMPARE(level_from_percent(OrderSide::Buy, 100, 1, true, 0.05), 99.0);
        QCOMPARE(level_from_percent(OrderSide::Buy, 100, 2, false, 0.05), 102.0);
        QCOMPARE(level_from_percent(OrderSide::Sell, 100, 1, true, 0.05), 101.0);
        QCOMPARE(level_from_percent(OrderSide::Sell, 100, 2, false, 0.05), 98.0);
        QCOMPARE(level_from_percent(OrderSide::Buy, 1234.55, 1, true, 0.05), 1222.2);
        QCOMPARE(level_from_percent(OrderSide::Buy, 0, 1, true, 0.05), 0.0); // no price yet
        QCOMPARE(percent_from_level(200, 197), 1.5);
    }

    void templates_survive_being_stored() {
        OrderTemplate scalp;
        scalp.name = "Scalp";
        scalp.type = OrderType::Limit;
        scalp.product = ProductType::Margin;
        scalp.stop_percent = 0.5;
        scalp.target_percent = 1;
        scalp.trail = true;
        scalp.risk = "1%";
        OrderTemplate plain;
        plain.name = "10 shares";
        plain.quantity = 10;
        QCOMPARE(templates_from_json(templates_to_json({scalp, plain})), QVector<OrderTemplate>({scalp, plain}));
        QVERIFY(templates_from_json("not json").isEmpty());
        QVERIFY(templates_from_json("[{\"type\":\"limit\"}]").isEmpty()); // no name
    }

    void risk_and_reward() {
        const TradeOutlook trade = trade_outlook(OrderSide::Buy, 100, 100, 98, 105);
        QCOMPARE(trade.risk, 200.0);
        QCOMPARE(trade.reward, 500.0);
        QCOMPARE(*trade.ratio(), 2.5);
        const TradeOutlook sold = trade_outlook(OrderSide::Sell, 100, 100, 102, 95);
        QCOMPARE(sold.risk, 200.0);
        QCOMPARE(sold.reward, 500.0);
        QVERIFY(!trade_outlook(OrderSide::Buy, 100, 100, 98, 0).ratio());
        QCOMPARE(trade_outlook(OrderSide::Buy, 100, 100, 103, 0).risk, 0.0); // wrong side
        QCOMPARE(trade_outlook(OrderSide::Buy, 0, 100, 98, 105).risk, 0.0);
    }
};

QTEST_GUILESS_MAIN(TstTradeSizing)
#include "tst_trade_sizing.moc"
