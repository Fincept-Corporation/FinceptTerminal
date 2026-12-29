// The limit a market order goes out with at brokers that take none (MarketProtection.h).

#include "trading/brokers/MarketProtection.h"

#include <QTest>

#include <limits>

using namespace fincept::trading;

namespace {

double limit_of(OrderSide side, double reference, bool option = false, double tick = 0.05, double lower = 0.0,
                double upper = 0.0) {
    return protected_limit({side, reference, option, tick, lower, upper}).value_or(-1.0);
}

} // namespace

class TstMarketProtection : public QObject {
    Q_OBJECT

  private slots:
    void bands_follow_the_published_table() {
        // Shares and futures: 2 % below 100, 1 % up to 500, 0.5 % above.
        QCOMPARE(limit_of(OrderSide::Buy, 50.0), 51.0);
        QCOMPARE(limit_of(OrderSide::Buy, 99.95), 101.95); // 101.949
        QCOMPARE(limit_of(OrderSide::Buy, 100.0), 101.0);
        QCOMPARE(limit_of(OrderSide::Buy, 500.0), 505.0);
        QCOMPARE(limit_of(OrderSide::Buy, 1210.5), 1216.6); // 1216.5525
        QCOMPARE(limit_of(OrderSide::Sell, 50.0), 49.0);
        QCOMPARE(limit_of(OrderSide::Sell, 1210.5), 1204.4); // 1204.4475
        // Options: 5 % below 10, 3 % up to 100, 2 % up to 500, 1 % above.
        QCOMPARE(limit_of(OrderSide::Buy, 8.0, true), 8.4);
        QCOMPARE(limit_of(OrderSide::Buy, 10.0, true), 10.3);
        QCOMPARE(limit_of(OrderSide::Sell, 100.0, true), 97.0);
        QCOMPARE(limit_of(OrderSide::Buy, 500.0, true), 510.0);
        QCOMPARE(limit_of(OrderSide::Sell, 1000.0, true), 990.0);
    }

    void the_limit_is_a_price_the_exchange_takes() {
        // Rounded away from the market, to the instrument's own tick.
        QCOMPARE(limit_of(OrderSide::Buy, 82.5, false, 0.0025), 84.15);
        QCOMPARE(limit_of(OrderSide::Buy, 82.5025, false, 0.0025), 84.155); // 84.15255
        QCOMPARE(limit_of(OrderSide::Sell, 82.5025, false, 0.0025), 80.85); // 80.85245
        QCOMPARE(limit_of(OrderSide::Buy, 24500.0, false, 5.0), 24625.0);   // 24622.5
        QCOMPARE(limit_of(OrderSide::Sell, 24500.0, false, 5.0), 24375.0);  // 24377.5
        // The cheapest options: a buyer goes at least one tick up, a seller not below the first.
        QCOMPARE(limit_of(OrderSide::Buy, 0.05, true), 0.1);
        QCOMPARE(limit_of(OrderSide::Sell, 0.05, true), 0.05);
        QCOMPARE(limit_of(OrderSide::Sell, 0.1, true), 0.05);
        QCOMPARE(limit_of(OrderSide::Buy, 50.0, false, 0.0), 51.0); // an unknown tick
    }

    void it_stays_inside_the_days_band() {
        QCOMPARE(limit_of(OrderSide::Buy, 104.5, false, 0.05, 95.0, 105.0), 105.0); // 105.545
        QCOMPARE(limit_of(OrderSide::Buy, 105.0, false, 0.05, 95.0, 105.0), 105.0); // at the upper band
        QCOMPARE(limit_of(OrderSide::Sell, 95.5, false, 0.05, 95.0, 105.0), 95.0);  // 93.59
        QCOMPARE(limit_of(OrderSide::Buy, 104.5, false, 0.05, 95.02, 105.03), 105.0);
        QCOMPARE(limit_of(OrderSide::Sell, 95.5, false, 0.05, 95.02, 105.03), 95.05);
        QCOMPARE(limit_of(OrderSide::Sell, 100.0, false, 0.05, 0.0, 105.0), 99.0); // one side known
        // A reference outside it (yesterday's price of a share that has split): no order.
        QVERIFY(!protected_limit({OrderSide::Buy, 2000.0, false, 0.05, 900.0, 1100.0}));
        QVERIFY(!protected_limit({OrderSide::Sell, 2000.0, false, 0.05, 900.0, 1100.0}));
        QVERIFY(!protected_limit({OrderSide::Sell, 890.0, false, 0.05, 900.0, 1100.0}));
    }

    void without_a_price_there_is_no_order() {
        for (const double price :
             {0.0, -5.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
            QVERIFY(!protected_limit({OrderSide::Buy, price, false, 0.05, 0.0, 0.0}));
    }

    void prices_are_written_with_the_ticks_decimals() {
        QCOMPARE(tick_price_text(102.35, 0.05), QStringLiteral("102.35"));
        QCOMPARE(tick_price_text(102.0, 0.01), QStringLiteral("102.00"));
        QCOMPARE(tick_price_text(82.5025, 0.0025), QStringLiteral("82.5025"));
        QCOMPARE(tick_price_text(24625.0, 5.0), QStringLiteral("24625.00"));
        QCOMPARE(tick_price_text(1.5, 0.0), QStringLiteral("1.50"));
    }

    void the_note_says_what_went_out() {
        const QString market = protection_note(QStringLiteral("Shoonya"), QStringLiteral("102.35"), false);
        QVERIFY(market.startsWith(QStringLiteral("Sent as a limit order at 102.35: Shoonya ")));
        const QString stop = protection_note(QStringLiteral("Shoonya"), QStringLiteral("102.35"), true);
        QVERIFY(stop.startsWith(QStringLiteral("Sent as a stop-limit order with the limit 102.35: Shoonya ")));
    }
};

QTEST_APPLESS_MAIN(TstMarketProtection)
#include "tst_market_protection.moc"
