// src/algo_engine/fno/FnoLegResolver + FnoExecution: which contracts a strategy's leg rules
// name, the entry basket built from them, and which broker answer belongs to which leg.
// A rule that no contract fits must refuse the whole basket: live orders come out of this.

#include "algo_engine/fno/FnoExecution.h"
#include "algo_engine/fno/FnoLegResolver.h"

#include <QTest>

using namespace fincept::algo::fno;
using fincept::algo::AlgoLegPosition;
using fincept::algo::AlgoOrderLeg;
using fincept::services::options::OptionChain;
using fincept::services::options::OptionChainRow;
using LegResult = fincept::trading::BasketOrderResult::OrderResult;

namespace {

// 22800..23600 in steps of 100, spot 23187, lots of 75. Call deltas 0.90 .. 0.15.
OptionChain nifty_chain() {
    OptionChain c;
    c.broker_id = "zerodha";
    c.underlying = "NIFTY";
    c.expiry = "26-JUN-25";
    c.spot = 23187;
    c.atm_strike = 23200;
    const QVector<double> call_delta = {0.90, 0.82, 0.72, 0.61, 0.50, 0.40, 0.30, 0.22, 0.15};
    for (int i = 0; i < call_delta.size(); ++i) {
        OptionChainRow r;
        r.strike = 22800 + 100 * i;
        r.lot_size = 75;
        r.ce_token = 1000 + i;
        r.pe_token = 2000 + i;
        r.ce_symbol = QStringLiteral("NIFTY25JUN%1CE").arg(int(r.strike));
        r.pe_symbol = QStringLiteral("NIFTY25JUN%1PE").arg(int(r.strike));
        r.ce_quote.ltp = 500 - 50 * i;
        r.pe_quote.ltp = 60 + 40 * i;
        r.ce_greeks.delta = call_delta[i];
        r.ce_greeks.valid = true;
        r.pe_greeks.delta = call_delta[i] - 1.0;
        r.pe_greeks.valid = true;
        c.rows.append(r);
    }
    return c;
}

AlgoFnoLeg rule(const QString& kind, const QString& side, const QString& mode, double value = 0, int lots = 1) {
    AlgoFnoLeg l;
    l.kind = kind;
    l.side = side;
    l.strike_mode = mode;
    l.strike_value = value;
    l.lots = lots;
    return l;
}

AlgoOrderLeg order_leg(const QString& symbol, const QString& side, double qty = 75) {
    AlgoOrderLeg l;
    l.symbol = symbol;
    l.side = side;
    l.quantity = qty;
    return l;
}

} // namespace

class TstAlgoFnoLegs : public QObject {
    Q_OBJECT
  private slots:
    void strike_rules_data();
    void strike_rules();
    void unknown_underlying_price_has_no_atm();
    void delta_needs_greeks();
    void entry_basket();
    void entry_basket_merges_one_contract();
    void entry_basket_refusals_data();
    void entry_basket_refusals();
    void expiry_rules_data();
    void expiry_rules();
    void exit_legs_close_what_is_open();
    void basket_request();
    void a_leg_larger_than_the_exchange_takes_goes_out_in_several_orders();
    void answers_find_their_leg();
    void marks_come_from_the_leg_itself();
};

void TstAlgoFnoLegs::strike_rules_data() {
    QTest::addColumn<QString>("kind");
    QTest::addColumn<QString>("mode");
    QTest::addColumn<double>("value");
    QTest::addColumn<double>("strike"); // 0 = refused
    QTest::addColumn<QString>("why");   // part of the reason

    QTest::newRow("atm call") << "CE" << "ATM" << 0.0 << 23200.0 << "";
    QTest::newRow("atm put") << "PE" << "ATM" << 0.0 << 23200.0 << "";
    QTest::newRow("atm ignores the value") << "CE" << "ATM" << 7.0 << 23200.0 << "";
    QTest::newRow("two up") << "CE" << "ATM_OFFSET" << 2.0 << 23400.0 << "";
    QTest::newRow("two down") << "PE" << "ATM_OFFSET" << -2.0 << 23000.0 << "";
    QTest::newRow("last strike of the chain") << "CE" << "ATM_OFFSET" << 4.0 << 23600.0 << "";
    QTest::newRow("first strike of the chain") << "PE" << "ATM_OFFSET" << -4.0 << 22800.0 << "";
    // It used to end on the last strike: a hedge five strikes out then met the short leg there.
    QTest::newRow("beyond the top") << "CE" << "ATM_OFFSET" << 5.0 << 0.0 << "22800 to 23600";
    QTest::newRow("beyond the bottom") << "PE" << "ATM_OFFSET" << -5.0 << 0.0 << "ATM -5";
    QTest::newRow("pinned") << "PE" << "ABSOLUTE" << 23000.0 << 23000.0 << "";
    QTest::newRow("pinned between two strikes") << "PE" << "ABSOLUTE" << 23050.0 << 0.0 << "strike 23050";
    QTest::newRow("pinned outside the chain") << "CE" << "ABSOLUTE" << 25000.0 << 0.0 << "strike 25000";
    QTest::newRow("pinned to nothing") << "CE" << "ABSOLUTE" << 0.0 << 0.0 << "strike 0";
    QTest::newRow("delta call") << "CE" << "DELTA" << 0.30 << 23400.0 << "";
    QTest::newRow("delta between two") << "CE" << "DELTA" << 0.34 << 23400.0 << "";
    QTest::newRow("delta put") << "PE" << "DELTA" << 0.28 << 23000.0 << "";
    QTest::newRow("delta with a sign") << "PE" << "DELTA" << -0.28 << 23000.0 << "";
    QTest::newRow("delta just outside") << "CE" << "DELTA" << 0.14 << 23600.0 << "";
    QTest::newRow("delta too far out") << "CE" << "DELTA" << 0.05 << 0.0 << "0.15 to 0.90";
    QTest::newRow("delta too deep") << "CE" << "DELTA" << 0.99 << 0.0 << "delta 0.99";
    QTest::newRow("delta in percent") << "CE" << "DELTA" << 30.0 << 0.0 << "delta 30";
    QTest::newRow("future") << "FUT" << "ATM" << 0.0 << 0.0 << "only option legs";
    QTest::newRow("unknown rule") << "CE" << "NEAREST" << 0.0 << 0.0 << "NEAREST";
}

void TstAlgoFnoLegs::strike_rules() {
    QFETCH(QString, kind);
    QFETCH(QString, mode);
    QFETCH(double, value);
    QFETCH(double, strike);
    QFETCH(QString, why);
    const auto leg = FnoLegResolver::resolve_one(rule(kind, "BUY", mode, value), nifty_chain());
    if (strike <= 0) {
        QVERIFY(!leg.valid);
        QVERIFY2(leg.error.contains(why), qPrintable(leg.error));
        return;
    }
    QVERIFY2(leg.valid, qPrintable(leg.error));
    QCOMPARE(leg.strike, strike);
    QCOMPARE(leg.symbol, QStringLiteral("NIFTY25JUN%1%2").arg(int(strike)).arg(kind));
}

void TstAlgoFnoLegs::unknown_underlying_price_has_no_atm() {
    auto chain = nifty_chain();
    chain.spot = 0;
    chain.atm_strike = 0;
    // The strike nearest to nothing is the lowest one of the chain, deep in the money.
    QVERIFY(!FnoLegResolver::resolve_one(rule("CE", "BUY", "ATM"), chain).valid);
    QVERIFY(!FnoLegResolver::resolve_one(rule("CE", "BUY", "ATM_OFFSET", 1), chain).valid);
    QVERIFY(FnoLegResolver::resolve_one(rule("CE", "BUY", "ABSOLUTE", 23000), chain).valid);
    QVERIFY(!FnoLegResolver::resolve_one(rule("CE", "BUY", "ATM"), OptionChain{}).valid);
}

void TstAlgoFnoLegs::delta_needs_greeks() {
    auto chain = nifty_chain();
    for (auto& r : chain.rows)
        r.ce_greeks.valid = false;
    const auto call = FnoLegResolver::resolve_one(rule("CE", "BUY", "DELTA", 0.3), chain);
    QVERIFY(!call.valid);
    QVERIFY(call.error.contains("no deltas"));
    QVERIFY(FnoLegResolver::resolve_one(rule("PE", "BUY", "DELTA", 0.3), chain).valid);
}

void TstAlgoFnoLegs::entry_basket() {
    QString error;
    const auto legs = resolve_entry_legs(
        nifty_chain(), fno_legs_to_json({rule("CE", "SELL", "ATM_OFFSET", 1), rule("CE", "BUY", "ATM_OFFSET", 3, 2)}),
        &error);
    QVERIFY2(legs.size() == 2, qPrintable(error));
    QCOMPARE(legs[0].symbol, "NIFTY25JUN23300CE");
    QCOMPARE(legs[0].side, "SELL");
    QCOMPARE(legs[0].quantity, 75.0);
    QCOMPARE(legs[0].price, 250.0);
    QCOMPARE(legs[0].strike, 23300.0);
    QVERIFY(legs[0].is_call);
    QCOMPARE(legs[0].instrument_token, qint64(1005));
    QCOMPARE(legs[1].symbol, "NIFTY25JUN23500CE");
    QCOMPARE(legs[1].side, "BUY");
    QCOMPARE(legs[1].quantity, 150.0);
}

void TstAlgoFnoLegs::entry_basket_merges_one_contract() {
    QString error;
    // Delta 0.5 is the at-the-money call as well: one position, so one order.
    const auto legs = resolve_entry_legs(
        nifty_chain(),
        fno_legs_to_json({rule("CE", "BUY", "ATM"), rule("PE", "BUY", "ATM"), rule("CE", "BUY", "DELTA", 0.5, 2)}),
        &error);
    QVERIFY2(legs.size() == 2, qPrintable(error));
    QCOMPARE(legs[0].symbol, "NIFTY25JUN23200CE");
    QCOMPARE(legs[0].quantity, 225.0);
    QCOMPARE(legs[1].symbol, "NIFTY25JUN23200PE");
    QCOMPARE(legs[1].quantity, 75.0);
}

void TstAlgoFnoLegs::entry_basket_refusals_data() {
    QTest::addColumn<QJsonArray>("rules");
    QTest::addColumn<QString>("why");
    const auto rows = [](const QVector<AlgoFnoLeg>& legs) { return fno_legs_to_json(legs); };

    QTest::newRow("no legs") << QJsonArray{} << "no F&O legs";
    QTest::newRow("second leg is a future") << rows({rule("CE", "SELL", "ATM"), rule("FUT", "BUY", "ATM")}) << "leg 2";
    QTest::newRow("hedge beyond the chain")
        << rows({rule("CE", "SELL", "ATM_OFFSET", 3), rule("CE", "BUY", "ATM_OFFSET", 6)}) << "leg 2 (BUY CE";
    QTest::newRow("no lots") << rows({rule("CE", "BUY", "ATM", 0, 0)}) << "0 lots";
    QTest::newRow("negative lots") << rows({rule("CE", "BUY", "ATM", 0, -1)}) << "-1 lots";
    QTest::newRow("bought and sold") << rows({rule("CE", "BUY", "ATM"), rule("CE", "SELL", "ABSOLUTE", 23200)})
                                     << "the other way round";
    QTest::newRow("no price") << rows({rule("PE", "BUY", "ABSOLUTE", 22900)}) << "no price of NIFTY25JUN22900PE";
    QTest::newRow("no lot size") << rows({rule("PE", "BUY", "ABSOLUTE", 23600)}) << "lot size";
    QTest::newRow("no contract") << rows({rule("PE", "BUY", "ABSOLUTE", 22800)}) << "no contract";
}

void TstAlgoFnoLegs::entry_basket_refusals() {
    QFETCH(QJsonArray, rules);
    QFETCH(QString, why);
    auto chain = nifty_chain();
    chain.rows[0].pe_token = 0; // 22800 put: not listed
    chain.rows[0].pe_symbol.clear();
    chain.rows[1].pe_quote.ltp = 0; // 22900 put: never traded
    chain.rows[8].lot_size = 0;     // 23600
    QString error;
    QVERIFY(resolve_entry_legs(chain, rules, &error).isEmpty());
    QVERIFY2(error.contains(why), qPrintable(error));
    QVERIFY(resolve_entry_legs(chain, rules).isEmpty()); // the reason is optional
}

void TstAlgoFnoLegs::expiry_rules_data() {
    QTest::addColumn<QString>("mode");
    QTest::addColumn<QString>("value");
    QTest::addColumn<QDate>("today");
    QTest::addColumn<QString>("expiry");
    const QDate thursday(2025, 6, 19);
    QTest::newRow("weekly") << "WEEKLY" << "" << thursday << "19-JUN-25"; // on the day itself
    QTest::newRow("weekly, the day after") << "WEEKLY" << "" << thursday.addDays(1) << "26-JUN-25";
    QTest::newRow("monthly") << "MONTHLY" << "" << thursday << "26-JUN-25";
    // The last one of July, not the next one.
    QTest::newRow("monthly, next month") << "MONTHLY" << "" << QDate(2025, 6, 27) << "31-JUL-25";
    QTest::newRow("8 days or more") << "NEAREST_DTE" << "8" << thursday << "10-JUL-25";
    QTest::newRow("7 days or more") << "NEAREST_DTE" << "7" << thursday << "26-JUN-25";
    QTest::newRow("pinned") << "ABSOLUTE" << "28-AUG-25" << thursday << "28-AUG-25";
    QTest::newRow("all expired") << "WEEKLY" << "" << QDate(2026, 1, 1) << "";
}

void TstAlgoFnoLegs::expiry_rules() {
    QFETCH(QString, mode);
    QFETCH(QString, value);
    QFETCH(QDate, today);
    QFETCH(QString, expiry);
    const QStringList listed = {"31-JUL-25", "19-JUN-25", "28-AUG-25", "26-JUN-25", "10-JUL-25"};
    QCOMPARE(resolve_expiry(mode, value, listed, today), expiry);
    QVERIFY(resolve_expiry(mode, value, {}, today).isEmpty() || mode == "ABSOLUTE");
    QCOMPARE(expiry_date("26-JUN-25"), QDate(2025, 6, 26));
    QVERIFY(!expiry_date("soon").isValid());
}

void TstAlgoFnoLegs::exit_legs_close_what_is_open() {
    AlgoLegPosition held;
    held.symbol = "NIFTY25JUN23200CE";
    held.instrument_token = 1004;
    held.side_sign = 1;
    held.quantity = 150;
    held.entry_price = 300;
    held.current_price = 320;
    AlgoLegPosition written = held;
    written.symbol = "NIFTY25JUN23400CE";
    written.side_sign = -1;
    written.quantity = 75;
    const auto legs = build_exit_legs({held, written});
    QCOMPARE(legs.size(), 2);
    QCOMPARE(legs[0].side, "SELL");
    QCOMPARE(legs[0].quantity, 150.0);
    QCOMPARE(legs[0].price, 320.0);
    QCOMPARE(legs[1].side, "BUY");
    QCOMPARE(legs[1].quantity, 75.0);
}

void TstAlgoFnoLegs::basket_request() {
    using namespace fincept::trading;
    const auto basket = build_basket_request({order_leg("A", "SELL"), order_leg("B", "BUY", 150)}, "NRML");
    const auto& orders = basket.request.orders;
    QCOMPARE(orders.size(), 2);
    QCOMPARE(basket.leg_of_order, (QVector<int>{0, 1}));
    QCOMPARE(orders[0].symbol, "A");
    QVERIFY(orders[0].side == OrderSide::Sell);
    QVERIFY(orders[1].side == OrderSide::Buy);
    QCOMPARE(orders[1].quantity, 150.0);
    for (const auto& o : orders) {
        QCOMPARE(o.exchange, "NFO");
        QVERIFY(o.order_type == OrderType::Market);
        QVERIFY(o.product_type == ProductType::Margin);
    }
    // Nothing more goes out behind a refused leg: a sold option would be left without its cover.
    QVERIFY(basket.request.legs_belong_together);
}

void TstAlgoFnoLegs::a_leg_larger_than_the_exchange_takes_goes_out_in_several_orders() {
    const auto largest = [](const QString& symbol) { return symbol == QLatin1String("A") ? 1755.0 : 0.0; };
    const auto basket = build_basket_request(
        {order_leg("A", "SELL", 3900), order_leg("B", "BUY", 3900), order_leg("A", "BUY", 1755)}, "NRML", largest);
    QVector<QPair<QString, double>> sent;
    for (const auto& o : basket.request.orders)
        sent.append({o.symbol, o.quantity});
    QCOMPARE(sent, (QVector<QPair<QString, double>>{
                       {"A", 1755.0}, {"A", 1755.0}, {"A", 390.0}, {"B", 3900.0}, {"A", 1755.0}}));
    QCOMPARE(basket.leg_of_order, (QVector<int>{0, 0, 0, 1, 2}));

    // The answers come back buys first: B, the last A, then the three of the sold A.
    const auto ok = [](const QString& symbol, const QString& id) { return LegResult{symbol, "NFO", true, id, {}}; };
    QCOMPARE(match_basket_results(basket.request.orders,
                                  {ok("B", "1"), ok("A", "2"), ok("A", "3"), ok("A", "4"), ok("A", "5")}),
             (QVector<int>{2, 3, 4, 0, 1}));
}

void TstAlgoFnoLegs::answers_find_their_leg() {
    const auto ok = [](const QString& symbol, const QString& id) { return LegResult{symbol, "NFO", true, id, {}}; };

    const auto orders = [](const QVector<AlgoOrderLeg>& legs) { return build_basket_request(legs, "").request.orders; };

    // The BUY legs were sent first.
    const auto spread = orders({order_leg("SHORT", "SELL"), order_leg("LONG", "BUY"), order_leg("WING", "BUY")});
    QCOMPARE(match_basket_results(spread, {ok("LONG", "1"), ok("WING", "2"), ok("SHORT", "3")}),
             (QVector<int>{2, 0, 1}));

    // Two legs of one contract: each has an answer of its own, in the order they were sent.
    const auto same = orders({order_leg("X", "SELL"), order_leg("X", "BUY"), order_leg("X", "SELL")});
    QCOMPARE(match_basket_results(same, {ok("X", "buy"), ok("X", "sell 1"), ok("X", "sell 2")}),
             (QVector<int>{1, 0, 2}));

    // No answer for a leg is no answer: it must not get another leg's.
    const auto three = orders({order_leg("X", "BUY"), order_leg("X", "BUY"), order_leg("Y", "SELL")});
    QCOMPARE(match_basket_results(three, {ok("X", "1")}), (QVector<int>{0, -1, -1}));
    QCOMPARE(match_basket_results(three, {}), (QVector<int>{-1, -1, -1}));
    QVERIFY(match_basket_results({}, {ok("X", "1")}).isEmpty());
}

void TstAlgoFnoLegs::marks_come_from_the_leg_itself() {
    AlgoLegPosition call;
    call.symbol = "NIFTY25JUN23200CE";
    call.instrument_token = 1004;
    AlgoLegPosition put; // saved by a version that forgot which side it was
    put.symbol = "NIFTY25JUN23200PE";
    put.instrument_token = 2004;
    put.is_call = true;
    AlgoLegPosition gone;
    gone.symbol = "NIFTY25JUN30000CE";
    gone.instrument_token = 9999;
    auto chain = nifty_chain();
    const auto marks = leg_marks_from_chain({call, put, gone}, chain);
    QCOMPARE(marks.size(), 2);
    QCOMPARE(marks.value(call.symbol), 300.0);
    QCOMPARE(marks.value(put.symbol), 220.0);
    chain.rows[4].ce_quote.ltp = 0; // no trade: the last mark stays
    QVERIFY(!leg_marks_from_chain({call}, chain).contains(call.symbol));
}

QTEST_APPLESS_MAIN(TstAlgoFnoLegs)
#include "tst_algo_fno_legs.moc"
