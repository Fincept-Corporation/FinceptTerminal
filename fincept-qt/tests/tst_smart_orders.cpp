// Orders towards a target position (SmartOrderEngine) against a fake broker.

#include "trading/SmartOrderEngine.h"
#include "trading/instruments/InstrumentService.h"

#include <QTest>

using namespace fincept::trading;

namespace {

class FakeBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Zerodha; }
    const char* name() const override { return "Fake"; }
    const char* base_url() const override { return ""; }
    BrokerProfile profile() const override {
        BrokerProfile p;
        p.id = "fake";
        return p;
    }
    TokenExchangeResponse exchange_token(const QString&, const QString&, const QString&) override { return {}; }
    OrderPlaceResponse place_order(const BrokerCredentials&, const UnifiedOrder& order) override {
        sent.append(order);
        if (!refuse.isEmpty())
            return {false, {}, refuse};
        return {true, QString::number(sent.size()), {}};
    }
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials&, const QString&) override { return {}; }
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials&) override {
        if (!book_error.isEmpty())
            return {false, std::nullopt, book_error, 0};
        return {true, book, {}, 0};
    }
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials&) override { return {}; }
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials&, const QVector<QString>&) override {
        return {};
    }
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials&, const QString&, const QString&,
                                                   const QString&, const QString&) override {
        return {};
    }

    QVector<BrokerPosition> book;
    QString book_error;
    QString refuse;
    QVector<UnifiedOrder> sent;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials&) const override { return {}; }
};

BrokerPosition row(const QString& symbol, double quantity, const QString& side = {}, const QString& product = "MIS") {
    BrokerPosition p;
    p.symbol = symbol;
    p.exchange = "NSE";
    p.product_type = product;
    p.quantity = quantity;
    p.side = side;
    return p;
}

} // namespace

class TstSmartOrders : public QObject {
    Q_OBJECT

    FakeBroker broker_;
    BrokerCredentials creds_;
    int account_ = 0;

    ApiResponse<SmartOrderResult> go(double target, double quantity = 0, const QString& symbol = "RELIANCE") {
        SmartOrder order;
        order.symbol = symbol;
        order.exchange = "NSE";
        order.position_size = target;
        order.quantity = quantity;
        return SmartOrderEngine::instance().execute(&broker_, creds_, order);
    }

  private slots:
    void init() {
        broker_ = FakeBroker();
        creds_.access_token = QString("token%1").arg(++account_); // a fresh account: no memory of the last test
        auto& names = InstrumentService::instance();
        names.rows.clear();
        Instrument inst;
        inst.symbol = "RELIANCE";
        inst.exchange = "NSE";
        inst.brsymbol = "RELIANCE-EQ";
        inst.brexchange = "NSE";
        names.rows.push_back(inst);
    }

    void the_step_to_the_target() {
        const auto step = [](double current, double target) {
            const auto a = target_adjustment(current, target, OrderSide::Buy, 0);
            return !a ? 0.0 : a->side == OrderSide::Buy ? a->quantity : -a->quantity;
        };
        QCOMPARE(step(0, 10), 10.0);
        QCOMPARE(step(0, -10), -10.0);
        QCOMPARE(step(4, 10), 6.0);
        QCOMPARE(step(-10, 0), 10.0);
        QCOMPARE(step(-10, 5), 15.0);
        QCOMPARE(step(10, 10), 0.0);
        QVERIFY(!target_adjustment(0, 0, OrderSide::Sell, 0));
        QCOMPARE(target_adjustment(0, 0, OrderSide::Sell, 7)->quantity, 7.0);
    }

    void a_short_is_bought_back_once() {
        broker_.book = {row("RELIANCE", 10, "SELL")}; // unsigned, with a side
        QVERIFY(go(0).data->action_taken);
        QCOMPARE(broker_.sent.size(), 1);
        QCOMPARE(broker_.sent.first().side, OrderSide::Buy);
        QCOMPARE(broker_.sent.first().quantity, 10.0);

        // The book still shows the short: the order is on its way.
        const auto again = go(0);
        QVERIFY(again.success);
        QVERIFY(!again.data->action_taken);
        QCOMPARE(broker_.sent.size(), 1);
    }

    void other_products_and_symbols_do_not_count() {
        broker_.book = {row("RELIANCE", 10, "LONG", "CNC"), row("TCS", 5)};
        QVERIFY(go(3).data->action_taken);
        QCOMPARE(broker_.sent.first().quantity, 3.0);
    }

    void the_symbol_may_be_spelled_the_brokers_way() {
        broker_.book = {row("RELIANCE", 10)};
        QVERIFY(go(15, 0, "NSE:RELIANCE-EQ").data->action_taken);
        QCOMPARE(broker_.sent.first().symbol, "RELIANCE");
        QCOMPARE(broker_.sent.first().quantity, 5.0);
    }

    void a_refused_order_can_be_sent_again() {
        broker_.refuse = "Insufficient funds";
        QVERIFY(!go(10).success);
        broker_.refuse.clear();
        QVERIFY(go(10).data->action_taken);
        QCOMPARE(broker_.sent.size(), 2);
    }

    void an_unreadable_book_stops_everything() {
        broker_.book_error = "Service unavailable";
        const auto r = go(10);
        QVERIFY(!r.success);
        QVERIFY(broker_.sent.isEmpty());
    }

    void lots_of_one_instrument_are_one_position() {
        broker_.book = {row("RELIANCE", 10), row("RELIANCE", -4)};
        go(0);
        QCOMPARE(broker_.sent.first().side, OrderSide::Sell);
        QCOMPARE(broker_.sent.first().quantity, 6.0);
    }
};

QTEST_GUILESS_MAIN(TstSmartOrders)
#include "tst_smart_orders.moc"
