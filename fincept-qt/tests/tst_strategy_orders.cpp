// The legs of an option strategy as orders (services/options/StrategyOrders).

#include "services/options/StrategyOrders.h"
#include "trading/instruments/InstrumentService.h"

#include <QTest>

using namespace fincept::services::options;
using namespace fincept::trading;
using State = LegOutcome::State;

namespace {

/// Answers margin and funds requests; everything else is not asked here.
class MarginBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Zerodha; }
    const char* name() const override { return "Fake"; }
    const char* base_url() const override { return ""; }
    BrokerProfile profile() const override { return {}; }
    TokenExchangeResponse exchange_token(const QString&, const QString&, const QString&) override { return {}; }
    OrderPlaceResponse place_order(const BrokerCredentials&, const UnifiedOrder&) override { return {}; }
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials&, const QString&) override { return {}; }
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials&) override { return {}; }
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials&) override {
        if (!funds)
            return {false, std::nullopt, "no funds"};
        BrokerFunds f;
        f.available_balance = *funds;
        return {true, f, {}};
    }
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials&, const QVector<QString>&) override {
        return {};
    }
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials&, const QString&, const QString&,
                                                   const QString&, const QString&) override {
        return {};
    }
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials&,
                                                 const QVector<UnifiedOrder>& orders) override {
        asked = orders;
        if (!basket)
            return {false, std::nullopt, "Basket margin not supported for this broker"};
        return {true, basket, {}};
    }
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials&, const UnifiedOrder& order) override {
        ++single_requests;
        if (!per_unit)
            return {false, std::nullopt, "Margin calculator not supported for this broker"};
        OrderMargin m;
        m.total = order.quantity * (order.side == OrderSide::Buy ? order.price : *per_unit);
        if (order.symbol == bad_symbol)
            m.error = "contract not allowed";
        return {true, m, {}};
    }

    std::optional<BasketMargin> basket;
    std::optional<double> per_unit; ///< what a sold unit blocks
    std::optional<double> funds;
    QString bad_symbol;
    QVector<UnifiedOrder> asked;
    int single_requests = 0;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials&) const override { return {}; }
};

StrategyOrderLeg leg(const QString& symbol, bool buy, int lots, double last, double bid = 0, double ask = 0) {
    StrategyOrderLeg l;
    l.contract = {symbol, "NFO", 75, 0.05};
    l.buy = buy;
    l.lots = lots;
    l.lot_size = 75;
    l.last = last;
    l.bid = bid;
    l.ask = ask;
    l.token = 42;
    l.most = 1800;
    return l;
}

/// A sold call spread: the bought cover stands second, as a user may have put it.
QVector<StrategyOrderLeg> call_spread(int lots = 1) {
    return {leg("NIFTY29DEC2624000CE", false, lots, 100, 99.95, 100.10),
            leg("NIFTY29DEC2624200CE", true, lots, 40, 39.90, 40.05)};
}

BrokerOrderInfo row(const QString& id, const QString& status, double quantity, double filled, double price = 0) {
    BrokerOrderInfo o;
    o.order_id = id;
    o.status = status;
    o.quantity = quantity;
    o.filled_qty = filled;
    o.avg_price = price;
    return o;
}

BasketOrderResult answers(const QVector<BasketOrderResult::OrderResult>& rows) {
    BasketOrderResult r;
    r.results = rows;
    r.total = int(rows.size());
    return r;
}

} // namespace

class TstStrategyOrders : public QObject {
    Q_OBJECT
  private slots:
    void a_contract_goes_by_the_apps_name();
    void bought_legs_go_first();
    void a_leg_too_large_is_cut();
    void market_orders_carry_no_price();
    void limits_are_at_the_quotes();
    void margin_of_the_whole_strategy();
    void margin_leg_by_leg();
    void no_margin_figure();
    void outcomes_before_and_after_the_order_book();
    void outcome_of_a_paper_strategy();
    void a_lost_answer_is_not_a_refusal();
    void orders_to_take_back();
};

void TstStrategyOrders::a_contract_goes_by_the_apps_name() {
    auto& rows = InstrumentService::instance().rows;
    rows.clear();
    Instrument inst;
    inst.symbol = "NIFTY29DEC2624000CE";
    inst.exchange = "NFO";
    inst.brsymbol = "NIFTY26D2924000CE";
    inst.brexchange = "NSE_FO";
    inst.instrument_type = InstrumentType::CE;
    inst.lot_size = 75;
    inst.tick_size = 0.05;
    rows.push_back(inst);
    for (const QString& spelling :
         {QString("NIFTY29DEC2624000CE"), QString("NSE:NIFTY26D2924000CE"), QString("NIFTY26D2924000CE")}) {
        const OrderContract c = order_contract("fake", spelling, "NFO");
        QCOMPARE(c.symbol, QString("NIFTY29DEC2624000CE"));
        QCOMPARE(c.exchange, QString("NFO"));
        QCOMPARE(c.lot_size, 75);
    }
    // Not in the list: its own name, no lot size.
    const OrderContract other = order_contract("fake", "NSE:NIFTY27JAN2624000CE", "NFO");
    QCOMPARE(other.symbol, QString("NIFTY27JAN2624000CE"));
    QCOMPARE(other.exchange, QString("NFO"));
    QCOMPARE(other.lot_size, 0);

    rows.clear();
}

void TstStrategyOrders::bought_legs_go_first() {
    StrategyTerms terms;
    terms.product = ProductType::Intraday;
    terms.source = "basket";
    const auto orders = strategy_orders(call_spread(2), terms);
    QCOMPARE(orders.size(), 2);
    QCOMPARE(orders[0].side, OrderSide::Buy);
    QCOMPARE(orders[0].symbol, QString("NIFTY29DEC2624200CE"));
    QCOMPARE(orders[1].side, OrderSide::Sell);
    QCOMPARE(orders[1].quantity, 150.0);
    QCOMPARE(orders[1].product_type, ProductType::Intraday);
    QCOMPARE(orders[1].source, QString("basket"));
    QCOMPARE(orders[1].instrument_token, QString("42"));
}

void TstStrategyOrders::a_leg_too_large_is_cut() {
    StrategyTerms terms;
    terms.paper = false;
    const auto orders = strategy_orders(call_spread(50), terms); // 3750 of each leg
    QCOMPARE(orders.size(), 6);
    double bought = 0;
    for (int i = 0; i < 3; ++i) { // every piece of the cover before the first sold one
        QCOMPARE(orders[i].side, OrderSide::Buy);
        QVERIFY(orders[i].quantity <= 1800.0);
        bought += orders[i].quantity;
    }
    QCOMPARE(bought, 3750.0);
    QCOMPARE(orders[3].side, OrderSide::Sell);
    QCOMPARE(orders[5].quantity, 150.0);
    // The simulator has no such limit.
    terms.paper = true;
    QCOMPARE(strategy_orders(call_spread(50), terms).size(), 2);
    // No limit known: one order, and the exchange has the last word.
    terms.paper = false;
    auto legs = call_spread(50);
    legs[0].most = legs[1].most = 0;
    QCOMPARE(strategy_orders(legs, terms).size(), 2);
}

void TstStrategyOrders::market_orders_carry_no_price() {
    StrategyTerms terms;
    terms.paper = false;
    const auto live = strategy_orders(call_spread(), terms);
    QCOMPARE(live[0].order_type, OrderType::Market);
    QCOMPARE(live[0].price, 0.0);
    // On paper the price is the one it fills at.
    terms.paper = true;
    const auto paper = strategy_orders(call_spread(), terms);
    QCOMPARE(paper[0].order_type, OrderType::Market);
    QCOMPARE(paper[0].price, 40.0);
}

void TstStrategyOrders::limits_are_at_the_quotes() {
    StrategyTerms terms;
    terms.paper = false;
    terms.at_quotes = true;
    const auto orders = strategy_orders(call_spread(), terms);
    QCOMPARE(orders[0].order_type, OrderType::Limit);
    QCOMPARE(orders[0].price, 40.05); // bought at the ask
    QCOMPARE(orders[1].price, 99.95); // sold at the bid
    // A quote between two ticks: the next price that still trades against it.
    QCOMPARE(quoted_limit(leg("X", true, 1, 10, 9.93, 10.02)), 10.05);
    QCOMPARE(quoted_limit(leg("X", false, 1, 10, 9.93, 10.02)), 9.90);
    QCOMPARE(quoted_limit(leg("X", true, 1, 10, 9.93, 0)), 0.0); // nobody sells
}

void TstStrategyOrders::margin_of_the_whole_strategy() {
    MarginBroker broker;
    BasketMargin m;
    m.initial_margin = 150000;
    m.final_margin = 42000;
    broker.basket = m;
    broker.funds = 50000;
    const StrategyMargin got = strategy_margin(broker, {}, call_spread(50), {});
    QCOMPARE(got.basis, StrategyMargin::Basis::Basket);
    QCOMPARE(got.required, 42000.0);
    QCOMPARE(got.without_savings, 150000.0);
    QCOMPARE(got.available.value_or(-1), 50000.0);
    QCOMPARE(broker.single_requests, 0);
    // Whole legs with their price, and nothing cut up.
    QCOMPARE(broker.asked.size(), 2);
    QCOMPARE(broker.asked[0].quantity, 3750.0);
    QCOMPARE(broker.asked[0].order_type, OrderType::Limit);
    QCOMPARE(broker.asked[0].price, 100.0);

    // A broker that says only what is needed after netting.
    m.initial_margin = 0;
    broker.basket = m;
    QCOMPARE(strategy_margin(broker, {}, call_spread(), {}).required, 42000.0);
    // Or only the sum before it.
    m.initial_margin = 150000;
    m.final_margin = 0;
    broker.basket = m;
    QCOMPARE(strategy_margin(broker, {}, call_spread(), {}).required, 150000.0);
}

void TstStrategyOrders::margin_leg_by_leg() {
    MarginBroker broker;
    broker.per_unit = 1500;
    const StrategyMargin got = strategy_margin(broker, {}, call_spread(), {});
    QCOMPARE(got.basis, StrategyMargin::Basis::SumOfLegs);
    QCOMPARE(got.required, 75 * 1500.0 + 75 * 40.0);
    QVERIFY(!got.available); // the funds request failed: not known, not zero
    // One leg without a figure: a sum of the others would be too little.
    broker.bad_symbol = "NIFTY29DEC2624000CE";
    const StrategyMargin part = strategy_margin(broker, {}, call_spread(), {});
    QCOMPARE(part.basis, StrategyMargin::Basis::None);
    QCOMPARE(part.reason, QString("contract not allowed"));
}

void TstStrategyOrders::no_margin_figure() {
    MarginBroker broker;
    const StrategyMargin got = strategy_margin(broker, {}, call_spread(), {});
    QCOMPARE(got.basis, StrategyMargin::Basis::None);
    QCOMPARE(got.required, 0.0);
    QVERIFY(!got.reason.isEmpty());
}

void TstStrategyOrders::outcomes_before_and_after_the_order_book() {
    StrategyTerms terms;
    terms.paper = false;
    QVector<StrategyOrderLeg> condor = call_spread();
    condor << leg("NIFTY29DEC2623800PE", false, 1, 90) << leg("NIFTY29DEC2623600PE", true, 1, 35);
    const auto orders = strategy_orders(condor, terms);
    const auto sent = answers({{"a", "NFO", true, "1", {}},
                               {"b", "NFO", true, "2", {}},
                               {"c", "NFO", true, "3", {}},
                               {"d", "NFO", true, "4", {}}});

    // Accepted, and nobody has looked yet.
    auto got = strategy_outcomes(orders, sent, false, std::nullopt);
    QCOMPARE(tally(got).waiting, 4);
    QVERIFY(!tally(got).whole());
    QVERIFY(!tally(got).torn());

    // Order 3 was taken and then refused for want of margin; order 2 is half filled.
    BrokerOrderInfo refused = row("3", "REJECTED", 75, 0);
    refused.message = "insufficient margin";
    got = strategy_outcomes(orders, sent, false,
                            QVector<BrokerOrderInfo>{row("1", "complete", 75, 75, 40.1), row("2", "open", 75, 25, 35),
                                                     refused, row("4", "filled", 75, 0, 90)});
    QCOMPARE(got[0].state, State::Filled);
    QCOMPARE(got[0].avg_price, 40.1);
    QCOMPARE(got[1].state, State::Open);
    QCOMPARE(got[1].filled, 25.0);
    QCOMPARE(got[2].state, State::Refused);
    QCOMPARE(got[2].message, QString("insufficient margin"));
    QCOMPARE(got[3].filled, 75.0); // done, but the broker did not say how much
    QVERIFY(tally(got).torn());

    // Cancelled after a part had filled: that part is there without the rest.
    got = strategy_outcomes(orders, sent, false, QVector<BrokerOrderInfo>{row("1", "cancelled", 75, 25, 40)});
    QCOMPARE(got[0].state, State::Cancelled);
    QVERIFY(tally(got).torn());

    // All of it.
    got = strategy_outcomes(orders, sent, false,
                            QVector<BrokerOrderInfo>{row("1", "filled", 75, 75), row("2", "filled", 75, 75),
                                                     row("3", "filled", 75, 75), row("4", "filled", 75, 75)});
    QVERIFY(tally(got).whole());
}

void TstStrategyOrders::outcome_of_a_paper_strategy() {
    const auto orders = strategy_orders(call_spread(), {});
    auto got = strategy_outcomes(orders, answers({{"a", "NFO", true, "1", {}}, {"b", "NFO", true, "2", {}}}), true, {});
    QVERIFY(tally(got).whole());
    QCOMPARE(got[0].avg_price, 40.0);
    // The first one refused: the rest was never sent, and nothing is left alone.
    got = strategy_outcomes(
        orders, answers({{"a", "NFO", false, {}, "no margin"}, {"b", "NFO", false, {}, "not sent"}}), true, {});
    QCOMPARE(got[0].state, State::Refused);
    QCOMPARE(got[1].state, State::NotSent);
    QVERIFY(!tally(got).torn());
    QCOMPARE(tally(got).missing, 2);
}

void TstStrategyOrders::a_lost_answer_is_not_a_refusal() {
    StrategyTerms terms;
    terms.paper = false;
    const auto orders = strategy_orders(call_spread(), terms);
    const auto got = strategy_outcomes(
        orders,
        answers({{"a", "NFO", false, {}, "Request timed out, outcome unknown"}, {"b", "NFO", false, {}, "not sent"}}),
        false, QVector<BrokerOrderInfo>{});
    QCOMPARE(got[0].state, State::Unknown);
    QCOMPARE(got[1].state, State::NotSent);
    QVERIFY(tally(got).torn()); // it may be there, without the other leg
}

void TstStrategyOrders::orders_to_take_back() {
    const auto orders = strategy_orders(call_spread(), {});
    const auto sent = answers({{"cover", "NFO", true, "1", {}}, {"sold", "NFO", false, {}, "refused"}});
    QCOMPARE(accepted_orders(orders, sent, OrderSide::Sell).size(), 0);
    const auto bought = accepted_orders(orders, sent, OrderSide::Buy);
    QCOMPARE(bought.size(), 1);
    QCOMPARE(bought[0].order_id, QString("1"));
}

QTEST_GUILESS_MAIN(TstStrategyOrders)
#include "tst_strategy_orders.moc"
