// An order on a prediction market has three outcomes. The one without an answer blocks the next order
// until it has been looked up or the user has looked himself.

#include "services/prediction/OrderReply.h"
#include "services/prediction/PendingOrderText.h"
#include "services/prediction/PredictionExchangeAdapter.h"
#include "services/prediction/TicketMoney.h"

#include <QSignalSpy>
#include <QTest>

#include <cmath>

using namespace fincept::services::prediction;
using Phase = PendingOrder::Phase;
using State = OrderLookup::State;

namespace {

/// An exchange that answers what the test tells it to.
class FakeExchange : public PredictionExchangeAdapter {
  public:
    FakeExchange() { lookup_delays_ms_ = {0, 0, 0}; }

    QString id() const override { return QStringLiteral("fake"); }
    QString display_name() const override { return QStringLiteral("Fake"); }
    ExchangeCapabilities capabilities() const override { return {}; }
    void list_markets(const QString&, const QString&, int, int) override {}
    void list_events(const QString&, const QString&, int, int) override {}
    void search(const QString&, int) override {}
    void list_tags() override {}
    void fetch_market(const MarketKey&) override {}
    void fetch_event(const MarketKey&) override {}
    void fetch_order_book(const QString&) override {}
    void fetch_price_history(const QString&, const QString&, int) override {}
    void fetch_recent_trades(const MarketKey&, int) override {}
    void subscribe_market(const QStringList&) override {}
    void unsubscribe_market(const QStringList&) override {}
    bool is_ws_connected() const override { return false; }
    bool has_credentials() const override { return true; }
    QString account_label() const override { return {}; }
    void fetch_balance() override {}
    void fetch_positions() override {}
    void fetch_open_orders() override {}
    void fetch_user_activity(int) override {}
    void cancel_order(const QString&) override {}
    void cancel_all_for_market(const MarketKey&, const QString&) override {}
    void ensure_registered_with_hub() override {}

    void answer(OrderOutcome outcome, const QString& order_id = {}) {
        OrderResult r;
        r.outcome = outcome;
        r.order_id = order_id;
        r.error_message = QStringLiteral("said");
        finish_order(r);
    }

    QVector<OrderRequest> sent;
    QVector<OrderLookup> lookups; ///< the answers to come; the last one repeats
    QVector<PendingOrder> asked;
    QString account = QStringLiteral("a");

  protected:
    void send_order(const OrderRequest& req) override { sent.append(req); }
    void find_order(const PendingOrder& order, std::function<void(const OrderLookup&)> done) override {
        asked.append(order);
        done(lookups.size() > 1 ? lookups.takeFirst() : lookups.value(0));
    }
    QString account_key() const override { return account; }
};

OrderRequest order() {
    OrderRequest r;
    r.asset_id = QStringLiteral("KXT-1:yes");
    r.side = QStringLiteral("BUY");
    r.price = 0.52;
    r.size = 10;
    return r;
}

OrderLookup lookup(State state) {
    OrderLookup got;
    got.state = state;
    got.order_id = state == State::Found ? QStringLiteral("o1") : QString();
    got.filled = 4;
    got.remaining = 6;
    got.error = state == State::Failed ? QStringLiteral("offline") : QString();
    return got;
}

QJsonObject json(const char* text) {
    return QJsonDocument::fromJson(text).object();
}

} // namespace

class TestPredictionOrders : public QObject {
    Q_OBJECT

    /// The results the exchange told the screen, in order.
    static QVector<OrderResult> results(const QSignalSpy& spy) {
        QVector<OrderResult> out;
        for (const auto& call : spy)
            out.append(call.first().value<OrderResult>());
        return out;
    }

  private slots:
    void answered_orders_free_the_ticket() {
        for (OrderOutcome outcome : {OrderOutcome::Accepted, OrderOutcome::Rejected}) {
            FakeExchange x;
            QSignalSpy placed(&x, &PredictionExchangeAdapter::order_placed);
            x.place_order(order());
            QVERIFY(x.pending_order() && x.pending_order()->phase == Phase::Sending);
            QVERIFY(!x.sent.first().client_order_id.isEmpty());
            x.answer(outcome);
            QVERIFY(!x.pending_order());
            QCOMPARE(results(placed).size(), 1);
            QCOMPARE(results(placed).first().outcome, outcome);
            QCOMPARE(results(placed).first().client_order_id, x.sent.first().client_order_id);
            QCOMPARE(results(placed).first().size, 10.0);
            x.answer(OrderOutcome::Accepted); // a second answer to the same order
            QCOMPARE(results(placed).size(), 1);
        }
    }

    void nothing_else_leaves_while_one_is_open() {
        FakeExchange x;
        x.lookups = {lookup(State::Failed)};
        QSignalSpy placed(&x, &PredictionExchangeAdapter::order_placed);
        x.place_order(order());
        x.place_order(order());
        QCOMPARE(x.sent.size(), 1);
        QCOMPARE(results(placed).last().outcome, OrderOutcome::Rejected);
        QVERIFY(x.pending_order()); // the refusal is the second one's, not the first one's
        x.answer(OrderOutcome::Unknown);
        x.place_order(order()); // looking up
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        x.place_order(order());
        QCOMPARE(x.sent.size(), 1);
    }

    void an_unanswered_order_is_found() {
        FakeExchange x;
        x.lookups = {lookup(State::NotThere), lookup(State::Failed), lookup(State::Found)};
        QSignalSpy placed(&x, &PredictionExchangeAdapter::order_placed);
        x.place_order(order());
        x.answer(OrderOutcome::Unknown, QStringLiteral("hash"));
        QCOMPARE(x.pending_order()->phase, Phase::LookingUp);
        QCOMPARE(x.pending_order()->reason, QStringLiteral("said"));
        QTRY_VERIFY(!x.pending_order());
        QCOMPARE(x.asked.size(), 3);
        QCOMPARE(x.asked.first().order_id, QStringLiteral("hash"));
        QCOMPARE(x.asked.first().request.client_order_id, x.sent.first().client_order_id);
        const auto got = results(placed);
        QCOMPARE(got.size(), 2);
        QCOMPARE(got[0].outcome, OrderOutcome::Unknown);
        QVERIFY(got[1].accepted() && got[1].looked_up);
        QCOMPARE(got[1].order_id, QStringLiteral("o1"));
        QCOMPARE(got[1].filled, 4.0);
        QCOMPARE(got[1].remaining, 6.0);
        QCOMPARE(got[1].size, 10.0);
        QCOMPARE(got[1].client_order_id, got[0].client_order_id);
    }

    void or_it_is_not_there() {
        FakeExchange x;
        x.lookups = {lookup(State::NotThere)};
        QSignalSpy placed(&x, &PredictionExchangeAdapter::order_placed);
        x.place_order(order());
        x.answer(OrderOutcome::Unknown);
        QTRY_VERIFY(!x.pending_order());
        QCOMPARE(x.asked.size(), 3); // an exchange may list an order late: not after the first look
        const OrderResult got = results(placed).last();
        QVERIFY(got.outcome == OrderOutcome::Rejected && got.looked_up);
        QVERIFY(got.error_message.contains(QStringLiteral("Fake")));
        x.place_order(order());
        QCOMPARE(x.sent.size(), 2);
        QVERIFY(x.sent[0].client_order_id != x.sent[1].client_order_id);
    }

    void or_nobody_can_say() {
        FakeExchange x;
        x.lookups = {lookup(State::Failed)};
        x.place_order(order());
        x.answer(OrderOutcome::Unknown);
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        QCOMPARE(x.pending_order()->reason, QStringLiteral("offline"));
        x.check_pending_order();
        QCOMPARE(x.pending_order()->phase, Phase::LookingUp);
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        QCOMPARE(x.asked.size(), 4); // three on its own, one asked for
        x.lookups = {lookup(State::Found)};
        x.check_pending_order();
        QTRY_VERIFY(!x.pending_order());
    }

    void the_user_may_say_it() {
        FakeExchange x;
        x.lookups = {lookup(State::Failed)};
        x.place_order(order());
        x.dismiss_pending_order(); // not while it may still be answered
        QVERIFY(x.pending_order());
        x.answer(OrderOutcome::Unknown);
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        x.dismiss_pending_order();
        QVERIFY(!x.pending_order());
        x.place_order(order());
        QCOMPARE(x.sent.size(), 2);
    }

    void another_account_does_not_know_the_order() {
        FakeExchange x;
        x.lookups = {lookup(State::NotThere)};
        x.place_order(order());
        x.account = QStringLiteral("b");
        x.answer(OrderOutcome::Unknown);
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        QCOMPARE(x.asked.size(), 0);
        x.account = QStringLiteral("a");
        x.check_pending_order();
        QTRY_VERIFY(!x.pending_order());
    }

    void it_is_remembered_over_a_restart() {
        QString kept;
        const PredictionExchangeAdapter::OrderMemory memory{[&kept]() { return kept; },
                                                            [&kept](const QString& text) { kept = text; }};
        OrderRequest sent;
        {
            FakeExchange x;
            x.account = QStringLiteral("key-4711");
            x.use_memory(memory);
            QVERIFY(!x.pending_order());
            x.place_order(order());
            QVERIFY(!kept.isEmpty()); // before the answer: the terminal may die now
            QVERIFY(!kept.contains(x.account));
            x.answer(OrderOutcome::Accepted);
            QVERIFY(kept.isEmpty());
            x.lookups = {lookup(State::Failed)};
            x.place_order(order());
            sent = x.sent.last();
            x.answer(OrderOutcome::Unknown, QStringLiteral("hash"));
        } // closed here
        FakeExchange x;
        x.use_memory(memory);
        QVERIFY(x.pending_order() && x.pending_order()->from_last_run);
        QCOMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        QCOMPARE(x.pending_order()->order_id, QStringLiteral("hash"));
        QCOMPARE(x.pending_order()->request.client_order_id, sent.client_order_id);
        QCOMPARE(x.pending_order()->request.asset_id, sent.asset_id);
        QCOMPARE(x.pending_order()->request.side, sent.side);
        QCOMPARE(x.pending_order()->request.price, 0.52);
        QCOMPARE(x.pending_order()->request.size, 10.0);
        QVERIFY(x.pending_order()->sent_at.secsTo(QDateTime::currentDateTimeUtc()) < 60);
        x.place_order(order()); // nothing leaves before it is settled
        QVERIFY(x.sent.isEmpty());

        // Another account cannot tell, and does not forget it either.
        x.account = QStringLiteral("b");
        x.check_pending_order();
        QVERIFY(!x.pending_order()->from_last_run);
        QTRY_COMPARE(x.pending_order()->phase, Phase::Unconfirmed);
        QVERIFY(x.asked.isEmpty() && !kept.isEmpty());

        x.account = QStringLiteral("key-4711");
        x.lookups = {lookup(State::Found)};
        x.check_pending_order();
        QTRY_VERIFY(!x.pending_order());
        QCOMPARE(x.asked.first().request.client_order_id, sent.client_order_id);
        QVERIFY(kept.isEmpty());
    }

    void unreadable_memory_is_no_order() {
        for (const char* text : {"", "{", "[]", R"({"side":"BUY","size":10})"}) {
            QString account;
            QVERIFY(!pending_order_from_text(QString::fromLatin1(text), &account));
        }
    }

    void what_a_bridge_says() {
        OrderResult r = order_result(json(R"({"ok":true,"outcome":"accepted","order_id":"o1","status":"RESTING",
                                              "filled":4,"remaining":6,"avg_price":0.45,"fees":0.07})"),
                                     true);
        QVERIFY(r.accepted());
        QCOMPARE(r.order_id, QStringLiteral("o1"));
        QCOMPARE(r.filled + r.remaining, 10.0);
        QCOMPARE(r.fees, 0.07);
        r = order_result(json(R"({"ok":true,"outcome":"accepted"})"), true);
        QVERIFY(r.filled < 0 && r.remaining < 0 && r.fees < 0); // not reported is not zero
        QCOMPARE(order_result(json(R"({"ok":false,"outcome":"rejected"})"), true).outcome, OrderOutcome::Rejected);
        QCOMPARE(order_result(json(R"({"ok":false,"outcome":"unknown"})"), true).outcome, OrderOutcome::Unknown);
        // The bridge died: before it sent the order, and after.
        QCOMPARE(order_result({}, false).outcome, OrderOutcome::Rejected);
        QCOMPARE(order_result({}, true).outcome, OrderOutcome::Unknown);
        QCOMPARE(order_result(json(R"({"ok":false,"error":"KeyError"})"), false).outcome, OrderOutcome::Rejected);
        QCOMPARE(order_result(json(R"({"ok":false,"error":"KeyError"})"), true).outcome, OrderOutcome::Unknown);
        // No verdict, no order: "ok" alone is not a promise.
        QCOMPARE(order_result(json(R"({"ok":true})"), true).outcome, OrderOutcome::Unknown);
    }

    void what_a_look_up_says() {
        OrderLookup got =
            order_lookup(json(R"({"ok":true,"found":true,"order":{"order_id":"o1","filled":4,"remaining":0}})"));
        QCOMPARE(got.state, State::Found);
        QCOMPARE(got.order_id, QStringLiteral("o1"));
        QCOMPARE(got.remaining, 0.0);
        QCOMPARE(order_lookup(json(R"({"ok":true,"found":false})")).state, State::NotThere);
        got = order_lookup(json(R"({"ok":false,"error":"HTTP 500"})"));
        QCOMPARE(got.state, State::Failed);
        QCOMPARE(got.error, QStringLiteral("HTTP 500"));
        QCOMPARE(order_lookup({}).state, State::Failed);
    }

    void kalshis_fee() {
        const TradingFee plain = kalshi_trading_fee(QStringLiteral("quadratic"), 1);
        // The worked example of Kalshi's own documentation, and the peak of the curve.
        QVERIFY(std::fabs(ticket_money(true, 0.055, 1, true, 0, plain).fee - 0.00363825) < 1e-12);
        QVERIFY(std::fabs(ticket_money(true, 0.50, 100, true, 0, plain).fee - 1.75) < 1e-9);
        QCOMPARE(ticket_money(true, 0.50, 100, true, 0, plain).resting_fee, 0.0);
        const TradingFee maker = kalshi_trading_fee(QStringLiteral("quadratic_with_maker_fees"), 0.5);
        QVERIFY(std::fabs(ticket_money(true, 0.50, 100, true, 0, maker).fee - 0.875) < 1e-9);
        QVERIFY(std::fabs(ticket_money(true, 0.50, 100, true, 0, maker).resting_fee - 0.21875) < 1e-9);
        QVERIFY(kalshi_trading_fee(QStringLiteral("quadratic"), 0).known); // free, and known to be
        for (const TradingFee& f : {kalshi_trading_fee(QStringLiteral("flat"), 1), kalshi_trading_fee(QString(), 1),
                                    kalshi_trading_fee(QStringLiteral("quadratic_new"), 1),
                                    kalshi_trading_fee(QStringLiteral("quadratic"), QJsonValue())})
            QVERIFY(!f.known && std::isnan(ticket_money(true, 0.5, 100, true, 0, f).fee));
    }

    void polymarkets_fee() {
        TradingFee f = polymarket_trading_fee(json(
            R"({"feesEnabled":true,"feeSchedule":{"exponent":1,"rate":0.05,"takerOnly":true,"rebateRate":0.25}})"));
        const TicketMoney m = ticket_money(true, 0.30, 100, false, 0, f);
        QVERIFY(std::fabs(m.fee - 1.05) < 1e-9 && std::fabs(m.pays - 30) < 1e-9); // their table: 30 cents, 100 shares
        QCOMPARE(m.resting_fee, 0.0);
        f = polymarket_trading_fee(json(R"({"feesEnabled":false,"feeSchedule":null})"));
        QVERIFY(f.known);
        QCOMPARE(ticket_money(true, 0.30, 100, false, 0, f).fee, 0.0);
        QVERIFY(!polymarket_trading_fee(json(R"({"feesEnabled":true,"feeSchedule":null})")).known);
        QVERIFY(!polymarket_trading_fee({}).known);
    }

    void what_a_sale_does() {
        const TradingFee free = kalshi_trading_fee(QStringLiteral("quadratic"), 0);
        // Kalshi: 4 held, 10 sold at 0.60. Four are closed for 2.40, six buy NO at 0.40.
        TicketMoney m = ticket_money(false, 0.60, 10, true, 4, free);
        QCOMPARE(m.closes, 4.0);
        QCOMPARE(m.opens, 6.0);
        QVERIFY(std::fabs(m.receives - 2.40) < 1e-9 && std::fabs(m.pays - 2.40) < 1e-9);
        m = ticket_money(false, 0.60, 10, true, 0, free);
        QVERIFY(m.receives == 0.0 && std::fabs(m.pays - 4.0) < 1e-9);
        m = ticket_money(false, 0.60, 10, true, 25, free);
        QVERIFY(std::fabs(m.receives - 6.0) < 1e-9 && m.pays == 0.0);
        // Two books, or a position nobody has told us: a sale is a sale.
        QCOMPARE(ticket_money(false, 0.60, 10, false, 0, free).opens, 0.0);
        QCOMPARE(ticket_money(false, 0.60, 10, true, -1, free).opens, 0.0);
    }

    void a_row_of_the_order_list() {
        const OpenOrder o = open_order(json(R"({"order_id":"a","market_id":"KXT-1","outcome":"NO","side":"SELL",
                                                "price":0.48,"size":10,"filled":4,"created_ms":1798470000123})"));
        QCOMPARE(o.side + o.outcome, QStringLiteral("SELLNO"));
        QCOMPARE(o.size - o.filled, 6.0);
        QCOMPARE(o.created_ms, qint64(1798470000123));
    }

    void positions_and_what_they_are_worth() {
        const auto held = read_positions(json(R"({"positions":[
            {"asset_id":"KXT-1:yes","market_id":"KXT-1","title":"Rain?","outcome":"YES","size":10,"avg_price":0.4,
             "price":0.52,"current_value":5.2,"unrealized_pnl":1.2,"realized_pnl":1.5,"fees":0.17,"ends_ms":1805392800000},
            {"asset_id":"KXT-2:no","market_id":"KXT-2","outcome":"NO","size":5,"avg_price":0.5,"price":null,
             "current_value":null,"unrealized_pnl":null,"decided":true}]})"));
        QCOMPARE(held.size(), 2);
        QVERIFY(held[0].title == QLatin1String("Rain?") && held[0].price == 0.52 && held[0].fees == 0.17);
        QCOMPARE(held[0].ends_ms, qint64(1805392800000));
        QVERIFY(std::isnan(held[1].price) && std::isnan(held[1].current_value) && held[1].decided); // not zero
        const PositionTotals t = position_totals(held);
        QVERIFY(t.value == 5.2 && t.profit == 1.2 && t.unpriced == 1);
        QVERIFY(read_positions({}).isEmpty() && position_totals({}).unpriced == 0);
    }
};

QTEST_GUILESS_MAIN(TestPredictionOrders)
#include "tst_prediction_orders.moc"
