// src/screens/dashboard/widgets/{WorkingOrderPrice,DashboardFormat}.h — what the working-orders tile
// says a resting order waits for, whichever way its broker fills the price fields.

#include "screens/dashboard/widgets/DashboardFormat.h"
#include "screens/dashboard/widgets/WorkingOrderPrice.h"

#include <QTest>

#include <cmath>
#include <limits>

using namespace fincept::screens::widgets;
using fincept::trading::BrokerOrderInfo;

class TstWorkingOrderPrice : public QObject {
    Q_OBJECT

  private slots:
    void prices_data();
    void prices();
    void levels_data();
    void levels();
    void separators_follow_the_settings();
};

void TstWorkingOrderPrice::prices_data() {
    QTest::addColumn<QString>("type");
    QTest::addColumn<QString>("status");
    QTest::addColumn<double>("price");
    QTest::addColumn<double>("trigger");
    QTest::addColumn<double>("stop_price");
    QTest::addColumn<double>("stop");
    QTest::addColumn<double>("limit");
    QTest::addColumn<bool>("market");

    const auto row = [](const char* name, const char* type, const char* status, double price, double trigger,
                        double stop_price, double stop, double limit, bool market) {
        QTest::newRow(name) << QString::fromLatin1(type) << QString::fromLatin1(status) << price << trigger << stop_price
                            << stop << limit << market;
    };
    row("market", "market", "open", 0, 0, 0, 0, 0, true);
    row("limit", "limit", "open", 182.5, 0, 0, 0, 182.5, false);
    // A resting stop order is not a market order.
    row("stop, trigger only", "stop_loss", "trigger_pending", 0, 95, 95, 95, 0, true);
    row("stop, in stop_price only", "stop", "open", 0, 0, 95, 95, 0, true);        // Tradier
    row("stop, in price only", "STP", "open", 95, 0, 0, 95, 0, true);              // IBKR
    row("stop, price repeats it", "stop", "open", 95, 95, 0, 95, 0, true);         // TickerAll
    row("SL-M", "SL-M", "trigger pending", 0, 95, 0, 95, 0, true);                 // Upstox
    row("STOP_LOSS_MARKET", "STOP_LOSS_MARKET", "pending", 0, 95, 0, 95, 0, true); // Dhan
    row("stop limit", "stop_loss_limit", "trigger_pending", 94.5, 95, 95, 95, 94.5, false);
    row("SL", "SL", "trigger pending", 94.5, 95, 0, 95, 94.5, false);
    row("STOPLIMIT", "STOPLIMIT", "open", 94.5, 95, 0, 95, 94.5, false); // Fyers
    // What follows the trigger, not what the order does now.
    row("market once triggered", "MARKET", "trigger_pending", 0, 95, 0, 95, 0, true);
    row("limit once triggered", "LIMIT", "TRIGGER PENDING", 94.5, 95, 0, 95, 94.5, false);
    // TickerAll repeats a limit as a trigger.
    row("limit repeated as trigger", "limit", "open", 182.5, 182.5, 0, 0, 182.5, false);
    // Kinds this app has no form for.
    row("trailing stop", "trailing_stop", "open", 0, 95, 95, 95, 0, false);
    row("trailing stop, price repeats it", "TrailingStopIfTraded", "open", 95, 95, 95, 95, 0, false);
    row("trailing stop limit", "TRAILLMT", "open", 94.5, 0, 95, 95, 94.5, false);
    row("unnamed, with a price", "", "open", 182.5, 0, 0, 0, 182.5, false);
    // Nothing known: never "market".
    row("unnamed, without a price", "", "open", 0, 0, 0, 0, 0, false);
    row("limit without its price", "limit", "open", 0, 0, 0, 0, 0, false);
    row("stop without its price", "stop", "open", 0, 0, 0, 0, 0, false);
    row("negative means none", "limit", "open", -1, -1, -1, 0, 0, false);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    row("not a number means none", "stop", "open", nan, nan, nan, 0, 0, false);
}

void TstWorkingOrderPrice::prices() {
    QFETCH(QString, type);
    QFETCH(QString, status);
    QFETCH(double, price);
    QFETCH(double, trigger);
    QFETCH(double, stop_price);
    BrokerOrderInfo order;
    order.order_type = type;
    order.status = status;
    order.price = price;
    order.trigger_price = trigger;
    order.stop_price = stop_price;

    const WorkingOrderPrice got = working_order_price(order);
    QTEST(got.stop, "stop");
    QTEST(got.limit, "limit");
    QTEST(got.market, "market");
    QCOMPARE(got.unknown(), got.stop <= 0 && got.limit <= 0 && !got.market);
}

void TstWorkingOrderPrice::levels_data() {
    QTest::addColumn<double>("value");
    QTest::addColumn<QString>("text");
    QTest::newRow("whole") << 95.0 << "95.00";
    QTest::newRow("cents") << 1234.5 << "1,234.50";
    QTest::newRow("noise of a double") << 182.35000000000002 << "182.35";
    QTest::newRow("half a pip") << 1.08505 << "1.08505";
    QTest::newRow("three decimals") << 151.235 << "151.235";
    QTest::newRow("sub-unit") << 0.0123 << "0.0123";
    QTest::newRow("satoshi") << 0.00000123 << "0.00000123";
    QTest::newRow("large") << 9876543210.12 << "9,876,543,210.12";
    QTest::newRow("none") << 0.0 << "--";
    QTest::newRow("negative") << -5.0 << "--";
    QTest::newRow("not a number") << std::numeric_limits<double>::quiet_NaN() << "--";
}

void TstWorkingOrderPrice::levels() {
    QFETCH(double, value);
    QTEST(dash_fmt::level(value), "text");
}

// The settings' separators, and always groups of three, whatever the country's own grouping is.
void TstWorkingOrderPrice::separators_follow_the_settings() {
    auto& settings = fincept::ui::formatting::FormatSettings::instance();
    const QLocale before = settings.locale();
    const auto shown = [&settings](QLocale::Language language, QLocale::Territory territory) {
        settings.set_locale(QLocale(language, territory));
        return dash_fmt::price(1234567.5);
    };
    QCOMPARE(shown(QLocale::English, QLocale::UnitedStates), QStringLiteral("1,234,567.50"));
    QCOMPARE(shown(QLocale::English, QLocale::India), QStringLiteral("1,234,567.50"));
    QCOMPARE(shown(QLocale::Indonesian, QLocale::Indonesia), QStringLiteral("1.234.567,50"));
    QCOMPARE(shown(QLocale::German, QLocale::Germany), QStringLiteral("1.234.567,50"));
    QCOMPARE(shown(QLocale::Chinese, QLocale::China), QStringLiteral("1,234,567.50"));
    settings.set_locale(before);
}

QTEST_GUILESS_MAIN(TstWorkingOrderPrice)
#include "tst_working_order_price.moc"
