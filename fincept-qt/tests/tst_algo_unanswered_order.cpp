// Unit tests for src/algo_engine/UnansweredOrder.h: an order the broker never answered. A wrong
// "it is not there" sends it a second time, with real money.

#include "algo_engine/UnansweredOrder.h"

#include <QTest>

using namespace fincept::algo;
using fincept::trading::BrokerOrderInfo;

namespace {

BrokerOrderInfo uo_order(const QString& id, const QString& side, const QString& status,
                         const QString& symbol = QStringLiteral("SBIN-EQ"), double filled = 0) {
    BrokerOrderInfo o;
    o.order_id = id;
    o.side = side;
    o.status = status;
    o.symbol = symbol;
    o.quantity = 10;
    o.filled_qty = filled;
    return o;
}

// The instrument list knows INFY and TCS, so they are certainly not SBIN.
bool uo_other(const BrokerOrderInfo& o) {
    return o.symbol.startsWith(QLatin1String("INFY")) || o.symbol.startsWith(QLatin1String("TCS"));
}

QString uo_find(const QVector<BrokerOrderInfo>& book, const QString& side, const QSet<QString>& known = {}) {
    const auto* found = unanswered::candidate(book, side, known, uo_other);
    return found ? found->order_id : QString();
}

} // namespace

class TstAlgoUnansweredOrder : public QObject {
    Q_OBJECT

  private slots:
    void a_refusal_is_an_answer_data() {
        QTest::addColumn<QString>("error");
        QTest::addColumn<bool>("open");
        // BrokerHttp's own text for a time-out.
        QTest::newRow("time-out") << QStringLiteral(
                                         "Request timed out after 8000 ms — outcome unknown, the request may "
                                         "have been accepted; verify before retrying")
                                  << true;
        QTest::newRow("connection") << QStringLiteral("Connection closed") << true;
        QTest::newRow("gateway") << QStringLiteral("HTTP 504") << true;
        QTest::newRow("bad gateway") << QStringLiteral("HTTP 502") << true;
        QTest::newRow("unreadable answer")
            << QStringLiteral("Malformed JSON response (HTTP 200): unterminated at offset 9") << true;
        QTest::newRow("no id, Alpaca") << QStringLiteral(
                                              "place_order: broker returned no order id — order not confirmed placed")
                                       << true;
        QTest::newRow("no id, AliceBlue") << QStringLiteral("No brokerOrderId in response") << true;
        QTest::newRow("no ticket, MT5") << QStringLiteral("MT5 accepted the request but returned no ticket.") << true;
        QTest::newRow("approved, then an exception")
            << QStringLiteral("Execution failed: unexpected error — check the broker order book before re-placing")
            << true;

        QTest::newRow("margin") << QStringLiteral("Insufficient funds. Required margin is 12500.00") << false;
        QTest::newRow("closed") << QStringLiteral("Markets are closed right now") << false;
        QTest::newRow("token") << QStringLiteral("[TOKEN_EXPIRED] Invalid or missing session token") << false;
        QTest::newRow("throttled") << QStringLiteral("Rate limited by the broker (HTTP 429) — wait a moment and retry")
                                   << false;
        QTest::newRow("refused by the server") << QStringLiteral("HTTP 400") << false;
        QTest::newRow("no connection") << QStringLiteral("Host api.kite.trade not found") << false;
        QTest::newRow("IBKR question") << QStringLiteral(
                                              "place_order requires confirmation and was NOT transmitted: price cap")
                                       << false;
        QTest::newRow("no text") << QString() << false;
    }
    void a_refusal_is_an_answer() {
        QFETCH(QString, error);
        QFETCH(bool, open);
        QCOMPARE(unanswered::no_answer(error), open);
    }

    void an_empty_book_has_nothing() { QCOMPARE(uo_find({}, "BUY"), QString()); }

    void an_order_on_the_same_side_could_be_it() {
        QCOMPARE(uo_find({uo_order("1", "buy", "complete")}, "BUY"), QString("1"));
        QCOMPARE(uo_find({uo_order("1", "BUY", "open")}, "BUY"), QString("1"));
        QCOMPARE(uo_find({uo_order("1", "B", "pending")}, "BUY"), QString("1"));
        // Whatever its quantity: some brokers count lots.
        auto lots = uo_order("1", "buy", "open");
        lots.quantity = 1;
        QCOMPARE(uo_find({lots}, "BUY"), QString("1"));
    }

    void the_other_side_is_not() {
        QCOMPARE(uo_find({uo_order("1", "sell", "complete")}, "BUY"), QString());
        QCOMPARE(uo_find({uo_order("1", "buy", "complete")}, "SELL"), QString());
        // A side nobody can read may be ours.
        QCOMPARE(uo_find({uo_order("1", "", "complete")}, "BUY"), QString("1"));
        QCOMPARE(uo_find({uo_order("1", "sell", "complete")}, ""), QString("1"));
    }

    void orders_this_terminal_knows_are_not() {
        const QVector<BrokerOrderInfo> book{uo_order("1", "buy", "complete"), uo_order("2", "buy", "complete")};
        QCOMPARE(uo_find(book, "BUY", {"1"}), QString("2"));
        QCOMPARE(uo_find(book, "BUY", {"1", "2"}), QString());
        auto both_ids = uo_order("9", "buy", "complete");
        both_ids.exchange_order_id = "X9"; // recorded under the exchange's number
        QCOMPARE(uo_find({both_ids}, "BUY", {"X9"}), QString());
    }

    void a_refused_order_left_nothing_behind() {
        QCOMPARE(uo_find({uo_order("1", "buy", "rejected"), uo_order("2", "buy", "Cancelled ")}, "BUY"), QString());
        // Cancelled after a part was filled: that part is real.
        QCOMPARE(uo_find({uo_order("1", "buy", "cancelled", "SBIN-EQ", 4)}, "BUY"), QString("1"));
    }

    void only_a_certain_difference_of_the_contract_counts() {
        QCOMPARE(uo_find({uo_order("1", "buy", "complete", "INFY-EQ"), uo_order("2", "buy", "open", "TCS")}, "BUY"),
                 QString());
        // Paytm lists the company's name; nothing says that this is another share.
        QCOMPARE(uo_find({uo_order("1", "buy", "complete", "State Bank of India")}, "BUY"), QString("1"));
    }

    void silence_needs_time_and_several_readings() {
        QVERIFY(!unanswered::never_accepted(0, 600000));
        QVERIFY(!unanswered::never_accepted(2, 600000));
        QVERIFY(!unanswered::never_accepted(9, 24999));
        QVERIFY(unanswered::never_accepted(3, 25000));
    }

    void status_words() {
        for (const char* s : {"filled", "COMPLETE", " Executed ", "traded", "completed"})
            QVERIFY2(order_status_filled(s) && !order_status_dead(s), s);
        for (const char* s : {"rejected", "Cancelled", "canceled", "expired", "lapsed", "failed", "CANCELLED AMO",
                              "cancelled after market order"})
            QVERIFY2(order_status_dead(s) && !order_status_filled(s), s);
        for (const char* s : {"open", "pending", "partially_filled", "trigger pending", "cancel pending", ""})
            QVERIFY2(!order_status_dead(s) && !order_status_filled(s), s);
    }
};

QTEST_APPLESS_MAIN(TstAlgoUnansweredOrder)
#include "tst_algo_unanswered_order.moc"
