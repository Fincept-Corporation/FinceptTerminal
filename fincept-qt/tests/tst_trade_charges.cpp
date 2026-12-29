// What an order costs: src/trading/charges. Expected figures are worked out by hand from the
// published rates (percent of the order's value), not with the code under test.

#include "trading/charges/ContractName.h"
#include "trading/charges/TradeCharges.h"

#include <QTest>

using namespace fincept::trading;
using namespace fincept::trading::charges;

namespace {

const QDate kToday(2026, 12, 28);

Order make_order(const char* exchange, const char* symbol, bool buy, double quantity, double price,
                 const QDate& day = kToday, double intraday = 0) {
    Order o;
    o.exchange = QString::fromLatin1(exchange);
    o.symbol = QString::fromLatin1(symbol);
    o.buy = buy;
    o.quantity = quantity;
    o.price = price;
    o.day = day;
    o.intraday_quantity = intraday;
    return o;
}

Charges both(Order order, double exit_price, const BrokeragePlan& plan = indian_plan()) {
    Charges sum = order_charges(order, plan).value();
    order.buy = !order.buy;
    order.price = exit_price;
    sum += order_charges(order, plan).value();
    return sum;
}

/// Percent of a value of 100,000 that goes to `item` in an order.
double percent(const Order& order, double Charges::*item) {
    const auto c = order_charges(order, {});
    return c ? *c.*item / (order.quantity * order.price * order.multiplier) * 100.0 : -1;
}

bool near(double a, double b, double by = 1e-9) {
    return std::abs(a - b) <= by;
}

} // namespace

#define NEAR(a, b) QVERIFY2(near((a), (b), 0.005), qPrintable(QString("%1 is not %2").arg((a), 0, 'f', 6).arg(b)))

class TstTradeCharges : public QObject {
    Q_OBJECT

  private slots:
    // The worked examples of the public calculator: bought at 1000 (100), sold at 1100 (110), 400 pieces.
    void intraday_shares() {
        const Charges c = both(make_order("NSE", "RELIANCE", true, 400, 1000, kToday, 400), 1100);
        NEAR(c.brokerage, 40);
        NEAR(c.stt, 110);
        NEAR(c.exchange, 25.79);
        NEAR(c.regulator, 0.84);
        NEAR(c.gst, 11.99);
        NEAR(c.stamp, 12);
        NEAR(c.total(), 200.62);
    }

    void delivered_shares() {
        const Charges c = both(make_order("NSE", "RELIANCE", true, 400, 1000), 1100);
        NEAR(c.brokerage, 0);
        NEAR(c.stt, 840);
        NEAR(c.exchange, 25.79);
        NEAR(c.gst, 4.79);
        NEAR(c.stamp, 60);
        NEAR(c.total(), 931.42);
    }

    void futures() {
        const Charges c = both(make_order("NFO", "NIFTY29DEC26FUT", true, 400, 1000), 1100);
        NEAR(c.brokerage, 40);
        NEAR(c.stt, 220);
        NEAR(c.exchange, 15.37);
        NEAR(c.stamp, 8);
        NEAR(c.gst, 10.12);
        NEAR(c.total(), 294.33);
    }

    void options() {
        const Charges c = both(make_order("NFO", "NIFTY29DEC2625000CE", true, 400, 100), 110);
        NEAR(c.brokerage, 40);
        NEAR(c.stt, 66);
        NEAR(c.exchange, 29.85);
        NEAR(c.stamp, 1.2);
        NEAR(c.gst, 12.59);
        NEAR(c.total(), 149.72);
    }

    // An order that is partly closed the same day pays both rates.
    void partly_intraday() {
        const Order o = make_order("NSE", "RELIANCE", false, 100, 1000, kToday, 40);
        const Charges c = order_charges(o, indian_plan()).value();
        NEAR(c.stt, 40000 * 0.00025 + 60000 * 0.001);
        NEAR(c.brokerage, 40000 * 0.0003);
        const Charges bought =
            order_charges(make_order("NSE", "RELIANCE", true, 100, 1000, kToday, 40), indian_plan()).value();
        NEAR(bought.stamp, 40000 * 0.00003 + 60000 * 0.00015);
        NEAR(bought.stt, 60);
        // More than the order cannot be intraday.
        NEAR(order_charges(make_order("NSE", "RELIANCE", false, 100, 1000, kToday, 250), {})->stt, 25);
    }

    void the_rate_of_the_day_data() {
        QTest::addColumn<QString>("exchange");
        QTest::addColumn<QString>("symbol");
        QTest::addColumn<QDate>("day");
        QTest::addColumn<double>("tax"); // of a sale
        QTest::addColumn<double>("exchange_fee");
        const auto row = [](const char* name, const char* ex, const char* symbol, QDate day, double tax, double fee) {
            QTest::newRow(name) << QString(ex) << QString(symbol) << day << tax << fee;
        };
        row("options, last day of the old tax", "NFO", "NIFTY30MAR2317000CE", {2023, 3, 31}, 0.05, 0.0530001);
        row("options, April 2023", "NFO", "NIFTY27APR2317000CE", {2023, 4, 1}, 0.0625, 0.0505);
        row("options, April 2024", "NFO", "NIFTY25APR2422000PE", {2024, 4, 1}, 0.0625, 0.05);
        row("options, September 2024", "NFO", "NIFTY31OCT2425000PE", {2024, 9, 30}, 0.0625, 0.05);
        row("options, October 2024", "NFO", "NIFTY31OCT2425000PE", {2024, 10, 1}, 0.1, 0.03553);
        row("options, March 2026", "NFO", "NIFTY28APR2625000PE", {2026, 3, 31}, 0.1, 0.03553);
        row("options, April 2026", "NFO", "NIFTY28APR2625000PE", {2026, 4, 1}, 0.15, 0.03553);
        row("futures, 2022", "NFO", "NIFTY29DEC22FUT", {2022, 12, 1}, 0.01, 0.0020001);
        row("futures, 2023", "NFO", "NIFTY28DEC23FUT", {2023, 12, 1}, 0.0125, 0.002);
        row("futures, April 2024", "NFO", "NIFTY28NOV24FUT", {2024, 4, 1}, 0.0125, 0.00198);
        row("futures, October 2024", "NFO", "NIFTY28NOV24FUT", {2024, 10, 1}, 0.02, 0.00183);
        row("futures, now", "NFO", "NIFTY29DEC26FUT", {2026, 12, 28}, 0.05, 0.00183);
        row("shares, 2020", "NSE", "TCS", {2020, 7, 1}, 0.1, 0.0032501);
        row("shares, 2021", "NSE", "TCS", {2021, 1, 1}, 0.1, 0.0034501);
        row("shares, April 2023", "NSE", "TCS", {2023, 4, 1}, 0.1, 0.00335);
        row("shares, April 2024", "NSE", "TCS", {2024, 4, 1}, 0.1, 0.00332);
        row("shares, October 2024", "NSE", "TCS", {2024, 10, 1}, 0.1, 0.00307);
        row("shares, now", "NSE", "TCS", {2026, 12, 28}, 0.1, 0.00307);
        row("BSE, 2026", "BSE", "TCS", {2026, 12, 31}, 0.1, 0.00375);
        row("BSE, 2027", "BSE", "TCS", {2027, 1, 1}, 0.1, 0.003);
        row("SENSEX options, 2026", "BFO", "SENSEX07JAN2777000CE", {2026, 12, 31}, 0.15, 0.0325);
        row("SENSEX options, 2027", "BFO", "SENSEX07JAN2777000CE", {2027, 1, 1}, 0.15, 0.0355);
        row("other BSE options", "BFO", "SENSEX5007JAN2777000CE", {2027, 1, 1}, 0.15, 0.005);
        row("BSE futures", "BFO", "SENSEX28JAN27FUT", {2027, 1, 1}, 0.05, 0);
        row("new contracts are free", "NFO", "NIFTYFPI28JAN27FUT", {2027, 1, 4}, 0.05, 0.0000001);
        row("and after that not", "NFO", "NIFTYFPI25MAR27FUT", {2027, 3, 1}, 0.05, 0.00183);
        row("crude oil", "MCX", "CRUDEOIL19JAN27FUT", {2026, 12, 28}, 0.01, 0.0021);
        row("crude oil option", "MCX", "CRUDEOIL14JAN276000CE", {2026, 12, 28}, 0.05, 0.0418);
        row("farm goods pay no tax", "MCX", "CARDAMOM29JAN27FUT", {2026, 12, 28}, 0, 0.0021);
        row("currency", "CDS", "USDINR29DEC26FUT", {2026, 12, 28}, 0, 0.0004);
        row("currency option", "CDS", "USDINR29DEC2690CE", {2024, 9, 30}, 0, 0.037);
    }
    void the_rate_of_the_day() {
        QFETCH(QString, exchange);
        QFETCH(QString, symbol);
        QFETCH(QDate, day);
        QFETCH(double, tax);
        QFETCH(double, exchange_fee);
        Order o = make_order("", "", false, 100, 1000, day);
        o.exchange = exchange;
        o.symbol = symbol;
        QVERIFY(order_charges(o, {}).has_value());
        QVERIFY2(near(percent(o, &Charges::stt), tax, 1e-9), qPrintable(QString::number(percent(o, &Charges::stt))));
        QVERIFY2(near(percent(o, &Charges::exchange), exchange_fee, 1e-9),
                 qPrintable(QString::number(percent(o, &Charges::exchange), 'g', 9)));
        QCOMPARE(percent(o, &Charges::stamp), 0.0); // the buyer pays it
    }

    // SEBI's fee was halved for a year, and has been taxed since July 2022.
    void regulator_and_its_tax() {
        const auto at = [](const QDate& day) { return make_order("NSE", "TCS", true, 100, 100000, day); };
        QVERIFY(near(percent(at({2021, 3, 31}), &Charges::regulator), 0.00005));
        QVERIFY(near(percent(at({2021, 4, 1}), &Charges::regulator), 0.0001));
        const Charges before = order_charges(at({2022, 7, 17}), {}).value();
        const Charges after = order_charges(at({2022, 7, 18}), {}).value();
        QVERIFY(near(before.gst, before.exchange * 0.18));
        QVERIFY(near(after.gst, (after.exchange + after.regulator) * 0.18));
        // A tenth of it for farm goods.
        QVERIFY(near(percent(make_order("MCX", "KAPAS30APR27FUT", true, 10, 1000), &Charges::regulator), 0.00001));
    }

    void nothing_where_no_rate_is_known() {
        const BrokeragePlan plan = indian_plan();
        QVERIFY(!order_charges(make_order("NSE", "TCS", true, 1, 100, {2020, 6, 30}), plan)); // before the table
        QVERIFY(order_charges(make_order("NSE", "TCS", true, 1, 100, {2020, 7, 1}), plan));
        QVERIFY(!order_charges(make_order("NCO", "GOLD05FEB24FUT", true, 1, 100, {2024, 3, 28}), plan));
        QVERIFY(!order_charges(make_order("NCDEX", "GUARSEED20JAN27FUT", true, 1, 100), plan));
        QVERIFY(!order_charges(make_order("NFO", "NIFTY", true, 1, 100), plan)); // which contract?
        QVERIFY(!order_charges(make_order("NSE", "TCS", true, 0, 100), plan));
        QVERIFY(!order_charges(make_order("NSE", "TCS", true, -5, 100), plan));
        QVERIFY(!order_charges(make_order("NSE", "TCS", true, 5, qQNaN()), plan));
        QVERIFY(!order_charges(make_order("NSE", "TCS", true, 5, 100, {}), plan));
        Order unknown_size = make_order("MCX", "MCXBULLDEX27JAN27FUT", true, 1, 100);
        unknown_size.multiplier = 0;
        QVERIFY(!order_charges(unknown_size, plan));
    }

    // Held to its last day: an option that is worth something is taxed on that, one that is worth
    // nothing is not. The broker charges for it either way.
    void settled_at_expiry() {
        Order o = make_order("NFO", "NIFTY29DEC2625000CE", false, 75, 200, {2026, 12, 29});
        o.settled_at_expiry = true;
        const Charges c = order_charges(o, indian_plan()).value();
        NEAR(c.stt, 15000 * 0.0015);
        NEAR(c.brokerage, 20);
        NEAR(c.exchange, 0);
        NEAR(c.gst, 3.6);
        o.price = 0;
        NEAR(order_charges(o, indian_plan())->total(), 23.6);
        o.price = 200;
        o.buy = true; // the writer
        NEAR(order_charges(o, indian_plan())->stt, 0);
        o.day = QDate(2026, 3, 30);
        o.buy = false;
        NEAR(order_charges(o, indian_plan())->stt, 15000 * 0.00125);
    }

    void brokerage_plans() {
        // The cap is for the percentage; a small order pays less.
        NEAR(order_charges(make_order("NSE", "TCS", true, 1, 1000, kToday, 1), indian_plan())->brokerage, 0.3);
        NEAR(order_charges(make_order("NSE", "TCS", true, 1000, 1000, kToday, 1000), indian_plan())->brokerage, 20);
        BrokeragePlan full_service;
        full_service.percent = 0.05;
        full_service.delivery_percent = 0.5;
        full_service.min_per_order = 30;
        full_service.per_delivery_sale = 15.34;
        const Charges sold = order_charges(make_order("NSE", "TCS", false, 10, 1000), full_service).value();
        NEAR(sold.brokerage, 50);
        NEAR(sold.depository, 15.34);
        NEAR(order_charges(make_order("NSE", "TCS", false, 1, 1000), full_service)->brokerage, 30);
        NEAR(order_charges(make_order("NSE", "TCS", true, 10, 1000), full_service)->depository, 0);
        NEAR(order_charges(make_order("NSE", "TCS", false, 10, 1000, kToday, 10), full_service)->depository, 0);

        // Outside India: only what the plan says.
        BrokeragePlan per_share;
        per_share.per_unit = 0.005;
        per_share.min_per_order = 1;
        const Charges us = order_charges(make_order("NASDAQ", "AAPL", true, 100, 190), per_share).value();
        QCOMPARE(us.brokerage, 1.0);
        QCOMPARE(us.total(), 1.0);
        QCOMPARE(order_charges(make_order("NASDAQ", "AAPL", true, 1000, 190), per_share)->total(), 5.0);
        BrokeragePlan by_order;
        by_order.per_order = 2;
        by_order.percent = 0.1;
        by_order.max_per_order = 5;
        QCOMPARE(order_charges(make_order("", "BTC/USD", true, 1, 90000), by_order)->total(), 7.0);
    }

    void plans_are_kept_as_text() {
        BrokeragePlan p = indian_plan();
        p.per_delivery_sale = 15.34;
        p.per_unit = 0.0035;
        QCOMPARE(plan_from_json(plan_to_json(p)).value(), p);
        QVERIFY(plan_from_json(plan_to_json({}))->is_empty());
        QVERIFY(!plan_from_json(QString()));
        QVERIFY(!plan_from_json(QStringLiteral("[1]")));
        QCOMPARE(plan_from_json(QStringLiteral("{\"percent\":-3,\"per_order\":2}")).value().percent, 0.0);
    }

    // Selling at the break-even price leaves nothing, on either side and in every segment.
    void break_even() {
        QList<Order> orders{make_order("NSE", "TCS", true, 400, 1000, kToday, 400),
                            make_order("NSE", "TCS", true, 400, 1000),
                            make_order("NSE", "TCS", false, 400, 1000, kToday, 400),
                            make_order("NFO", "NIFTY29DEC2625000CE", true, 75, 120.5),
                            make_order("NFO", "NIFTY29DEC2625000CE", false, 75, 120.5),
                            make_order("NFO", "NIFTY29DEC26FUT", true, 75, 25100)};
        Order gold = make_order("MCX", "GOLDM05FEB27FUT", true, 100, 135000);
        gold.multiplier = 0.1;
        orders.append(gold);
        for (const Order& entry : std::as_const(orders)) {
            const double price = break_even_price(entry, indian_plan()).value();
            QVERIFY(entry.buy ? price > entry.price : price < entry.price);
            Order exit = entry;
            exit.buy = !entry.buy;
            exit.price = price;
            const double gross = (price - entry.price) * (entry.buy ? 1 : -1) * entry.quantity * entry.multiplier;
            const double costs =
                order_charges(entry, indian_plan())->total() + order_charges(exit, indian_plan())->total();
            QVERIFY2(near(gross, costs, 1e-6), qPrintable(QString("%1 against %2").arg(gross).arg(costs)));
        }
        // One lot of a nearly worthless option cannot be sold short for its costs.
        QVERIFY(!break_even_price(make_order("NFO", "NIFTY29DEC2625000CE", false, 75, 0.05), indian_plan()));
        QVERIFY(!break_even_price(make_order("NSE", "TCS", true, 1, 100, {2019, 1, 1}), indian_plan()));
    }

    void what_a_point_is_worth() {
        const auto value = [](const char* exchange, const char* symbol, double lot) {
            return point_value(QString(exchange), QString(symbol), lot).value_or(-1);
        };
        QCOMPARE(value("NSE", "TCS", 1), 1.0);
        QCOMPARE(value("NFO", "NIFTY29DEC2625000CE", 75), 1.0);
        // One lot of crude oil is 100 barrels: one broker counts lots, another barrels.
        QCOMPARE(value("MCX", "CRUDEOIL19JAN27FUT", 1), 100.0);
        QCOMPARE(value("MCX", "CRUDEOIL19JAN27FUT", 100), 1.0);
        // Gold is priced for 10 grams, zinc per kilogram while the lot is 5 tonnes.
        QCOMPARE(value("MCX", "GOLDM05FEB27FUT", 100), 0.1);
        QCOMPARE(value("MCX", "GOLDGUINEA29JAN27FUT", 8), 0.125);
        QCOMPARE(value("MCX", "ZINC29JAN27FUT", 5), 1000.0);
        QCOMPARE(value("MCX", "SILVER10029JAN27FUT", 1), 10.0);
        QCOMPARE(value("NCO", "SILVER10029JAN27FUT", 1), 1.0);
        QCOMPARE(value("CDS", "USDINR29DEC26FUT", 1), 1000.0);
        QCOMPARE(value("NASDAQ", "AAPL  270115C00190000", 1), 100.0);
        QCOMPARE(value("", "AAPL", 1), 1.0);
        QCOMPARE(value("CRYPTO", "BTC/USD", 1), 1.0);
        // Not known: never 1.
        QCOMPARE(value("MCX", "CRUDEOIL19JAN27FUT", 0), -1.0);
        QCOMPARE(value("MCX", "MCXBULLDEX27JAN27FUT", 1), -1.0);
        QCOMPARE(value("CDS", "EURUSD29DEC26FUT", 1), -1.0);
        QCOMPARE(value("NASDAQ", "AAPL1 270115C00190000", 1), -1.0);
        QCOMPARE(value("FOREX", "EURUSD", 1), -1.0);
        QCOMPARE(value("CME", "ESH7", 1), -1.0);
    }

    void contract_names() {
        const auto nifty = contract_parts("NIFTY29DEC2625000CE").value();
        QCOMPARE(nifty.underlying, QString("NIFTY"));
        QCOMPARE(nifty.expiry, QDate(2026, 12, 29));
        QCOMPARE(nifty.strike, 25000.0);
        QVERIFY(nifty.kind == ContractParts::Kind::Call);
        const auto canbk = contract_parts("CANBK29DEC26137.5PE").value();
        QCOMPARE(canbk.strike, 137.5);
        QVERIFY(canbk.kind == ContractParts::Kind::Put);
        QCOMPARE(contract_parts("M&M29DEC26FUT")->underlying, QString("M&M"));
        QCOMPARE(contract_parts("SILVER10026FEB27FUT")->underlying, QString("SILVER100"));
        // A broker's own name: the month, not the day it expires.
        const auto monthly = contract_parts("NIFTY26DEC25000CE").value();
        QCOMPARE(monthly.underlying, QString("NIFTY"));
        QVERIFY(!monthly.expiry.isValid());
        const auto us = contract_parts("AAPL270115C00190000").value();
        QVERIFY(us.us_option);
        QCOMPARE(us.expiry, QDate(2027, 1, 15));
        QCOMPARE(us.strike, 190.0);
        for (const char* share :
             {"RELIANCE", "AAPL", "BTC/USDT", "BRK.B", "M&M", "BAJAJ-AUTO", "3MINDIA", "RELIANCE.NS", ""})
            QVERIFY2(!contract_parts(share), share);
    }

    void when_the_table_was_checked() { QVERIFY(rates_checked() >= QDate(2026, 12, 28)); }
};

QTEST_APPLESS_MAIN(TstTradeCharges)
#include "tst_trade_charges.moc"
