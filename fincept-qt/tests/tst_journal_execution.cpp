// Slippage: what orders were filled at against where the market stood when they went out
// (JournalExecution).

#include "services/trade_journal/JournalExecution.h"
#include "services/trade_journal/JournalTrades.h"

#include <QTest>

using namespace fincept::services::journal;

namespace {

constexpr int kIst = 19800;
const qint64 kStart =
    QDateTime(QDate(2026, 12, 1), QTime(9, 20), QTimeZone::fromSecondsAheadOfUtc(kIst)).toMSecsSinceEpoch();

/// `at_s`: seconds after 9:20.
Fill fill(const char* order, char side, double quantity, double price, int at_s, const char* symbol = "TCS") {
    static int number = 0;
    Fill f;
    f.account_id = QStringLiteral("a1");
    f.order_id = QString::fromLatin1(order);
    f.fill_id = QString::number(++number);
    f.key = f.fill_id;
    f.symbol = QString::fromLatin1(symbol);
    f.exchange = QStringLiteral("NSE");
    f.product = QStringLiteral("CNC");
    f.buy = side == 'B';
    f.quantity = quantity;
    f.price = price;
    f.currency = QStringLiteral("INR");
    f.time_ms = kStart + at_s * 1000LL;
    f.utc_offset_s = kIst;
    f.source = kFromBroker;
    return f;
}

void sent(SentOrders& orders, const char* order, double arrival, int at_s = 0, double limit = 0) {
    orders.insert({QStringLiteral("a1"), QString::fromLatin1(order)}, {kStart + at_s * 1000LL, arrival, limit});
}

QVector<Trade> trades_of(const QVector<Fill>& fills) {
    return build_trades(fills, QVector<FillCost>(fills.size()), kStart + 86'400'000LL * 30);
}

} // namespace

class TstJournalExecution : public QObject {
    Q_OBJECT

  private slots:
    void a_cost_is_negative() {
        const QVector<Fill> f{fill("o1", 'B', 100, 100.5, 1), fill("o2", 'S', 100, 109, 3600)};
        SentOrders orders;
        sent(orders, "o1", 100);
        sent(orders, "o2", 110, 3599);
        const auto s = slippages(f, orders);
        QCOMPARE(s[0].money, -50.0);  // bought above
        QCOMPARE(s[1].money, -100.0); // sold below
        QVERIFY(s[0].kind == OrderKind::Market);
        const auto t = trades_of(f);
        const ExecutionStats e = execution_statistics(t, f, s);
        QCOMPARE(e.executions, 2);
        QCOMPARE(e.measured, 2);
        QCOMPARE(e.orders, 2);
        QCOMPARE(e.money, -150.0);
        QCOMPARE(e.worst, -100.0);
        QCOMPARE(e.per_order(), -75.0);
        QCOMPARE(e.basis_points(), -150.0 / 21000.0 * 10000.0);
    }

    void a_better_price_is_a_gain() {
        SentOrders orders;
        sent(orders, "o1", 100, 0, 99);
        const auto s = slippages({fill("o1", 'B', 10, 98.9, 900)}, orders);
        QVERIFY(s[0].kind == OrderKind::Limit); // it may wait: that is what a limit is for
        QVERIFY(std::abs(s[0].money - 11.0) < 1e-9);
    }

    // A stop with a limit looks like a limit order that could have been filled at once, and was not.
    void a_stop_with_a_limit() {
        SentOrders orders;
        sent(orders, "stop", 100, 0, 94.5);
        sent(orders, "marketable", 100, 0, 101);
        sent(orders, "resting", 100, 0, 100);
        QVERIFY(slippages({fill("stop", 'S', 10, 95, 3600)}, orders)[0].kind == OrderKind::Waited);
        const auto s = slippages({fill("marketable", 'B', 10, 100.2, 1), fill("resting", 'B', 10, 100, 900)}, orders);
        QVERIFY(s[0].kind == OrderKind::Limit && s[1].kind == OrderKind::Limit);
        QVERIFY(std::abs(s[0].money + 2.0) < 1e-9);
        QCOMPARE(s[1].money, 0.0);
    }

    // A stop sent at 100 that sold at 95 an hour later did not slip by five.
    void orders_that_waited_are_in_no_average() {
        const QVector<Fill> f{fill("o1", 'B', 10, 100.1, 2), fill("stop", 'S', 10, 95, 3600)};
        SentOrders orders;
        sent(orders, "o1", 100);
        sent(orders, "stop", 100, 5);
        const auto s = slippages(f, orders);
        QVERIFY(s[1].kind == OrderKind::Waited && !s[1].is_measured());
        const ExecutionStats e = execution_statistics(trades_of(f), f, s);
        QCOMPARE(e.measured, 1);
        QCOMPARE(e.waited, 1);
        QVERIFY(std::abs(e.money + 1.0) < 1e-9);
        // A large market order goes on filling for longer than a minute: its first fill decides.
        const auto large = slippages({fill("o1", 'B', 10, 100.1, 2), fill("o1", 'B', 10, 100.4, 95)}, orders);
        QVERIFY(large[0].kind == OrderKind::Market && large[1].kind == OrderKind::Market);
        // Without a time of day nobody can say which it was.
        Fill day_only = fill("o1", 'B', 10, 100.1, 0);
        day_only.time_known = false;
        day_only.time_ms -= (9 * 60 + 20) * 60'000;
        QVERIFY(slippages({day_only}, orders)[0].kind == OrderKind::Waited);
    }

    void orders_from_elsewhere() {
        const QVector<Fill> f{fill("o1", 'B', 10, 101, 2), fill("app", 'S', 10, 103, 60), fill("", 'B', 10, 103, 70)};
        SentOrders orders;
        sent(orders, "o1", 100);
        sent(orders, "", 100);
        const auto s = slippages(f, orders);
        QVERIFY(!s[1].kind && !s[2].kind);
        const ExecutionStats e = execution_statistics(trades_of(f), f, s);
        QCOMPARE(e.executions, 3);
        QCOMPARE(e.measured, 1);
        // Another account's order of the same number, one without a price, and one sent after the fill.
        SentOrders others;
        others.insert({QStringLiteral("a2"), QStringLiteral("o1")}, {kStart, 100, 0});
        QVERIFY(!slippages({f[0]}, others)[0].kind);
        others.clear();
        sent(others, "o1", 0);
        QVERIFY(!slippages({f[0]}, others)[0].kind);
        others.clear();
        sent(others, "o1", 100, 86400);
        QVERIFY(!slippages({f[0]}, others)[0].kind);
        others.clear();
        sent(others, "o1", 100, 60); // the clocks differ by a minute
        QVERIFY(slippages({f[0]}, others)[0].kind == OrderKind::Market);
    }

    void contracts_count_their_size() {
        Fill gold = fill("o1", 'B', 100, 135010, 1, "GOLDM05FEB27FUT");
        gold.exchange = QStringLiteral("MCX");
        gold.multiplier = 0.1;
        SentOrders orders;
        sent(orders, "o1", 135000);
        QCOMPARE(slippages({gold}, orders)[0].money, -100.0);
        gold.multiplier = 0; // no money without a size
        QVERIFY(!slippages({gold}, orders)[0].kind);
    }

    void of_a_trade() {
        const QVector<Fill> f{fill("o1", 'B', 100, 100.5, 1), fill("app", 'S', 60, 109, 60),
                              fill("o3", 'S', 40, 109, 3600)};
        SentOrders orders;
        sent(orders, "o1", 100);
        sent(orders, "o3", 109.25, 3599);
        const auto s = slippages(f, orders);
        auto t = trades_of(f);
        attach_slippage(t, f, s);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].slippage, -60.0);
        QCOMPARE(t[0].slippage_fills, 2); // of three
        auto none = trades_of(f);
        attach_slippage(none, f, slippages(f, {}));
        QVERIFY(std::isnan(none[0].slippage));
        QCOMPARE(none[0].slippage_fills, 0);
    }

    // One fill that closes a trade and opens the next is one execution, and its money is divided.
    void a_fill_in_two_trades() {
        QVector<Fill> f{fill("o1", 'S', 50, 200, 1, "NIFTY29DEC26FUT"),
                        fill("o2", 'B', 125, 190, 60, "NIFTY29DEC26FUT")};
        for (Fill& one : f) {
            one.exchange = QStringLiteral("NFO");
            one.product = QStringLiteral("NRML");
        }
        SentOrders orders;
        sent(orders, "o2", 189, 59);
        const auto s = slippages(f, orders);
        auto t = trades_of(f);
        QCOMPARE(t.size(), 2);
        attach_slippage(t, f, s);
        QCOMPARE(t[0].slippage, -50.0);
        QCOMPARE(t[1].slippage, -75.0);
        const ExecutionStats e = execution_statistics(t, f, s);
        QCOMPARE(e.executions, 2);
        QCOMPARE(e.measured, 1);
        QCOMPARE(e.money, -125.0);
        QCOMPARE(execution_statistics({t[0]}, f, s).money, -50.0);
    }

    void groups() {
        const QVector<Fill> f{fill("o1", 'B', 10, 101, 1), fill("o1", 'B', 10, 102, 2), fill("o2", 'S', 20, 110, 7200),
                              fill("o3", 'B', 10, 50, 10, "INFY"), fill("app", 'S', 10, 50, 20, "INFY")};
        SentOrders orders;
        sent(orders, "o1", 100);
        sent(orders, "o2", 109, 3600, 110);
        sent(orders, "o3", 49, 9);
        const auto s = slippages(f, orders);
        const auto t = trades_of(f);
        const auto kinds = execution_by(t, f, s, ExecutionBy::Kind);
        QCOMPARE(kinds.size(), 2);
        QCOMPARE(kinds[0].key, QString("limit"));
        QCOMPARE(kinds[0].stats.money, 20.0);
        QCOMPARE(kinds[1].stats.money, -40.0);
        QCOMPARE(kinds[1].stats.orders, 2); // the two fills of the first order are one
        const auto symbols = execution_by(t, f, s, ExecutionBy::Symbol);
        QCOMPARE(symbols.size(), 2);
        QVERIFY(symbols[0].stats.money <= symbols[1].stats.money);
        const auto hours = execution_by(t, f, s, ExecutionBy::Hour);
        QCOMPARE(hours[0].key, QString("09"));
        QCOMPARE(hours[1].key, QString("11"));
        for (const ExecutionBy by : {ExecutionBy::Kind, ExecutionBy::Symbol, ExecutionBy::Hour}) {
            double money = 0;
            for (const ExecutionGroup& g : execution_by(t, f, s, by))
                money += g.stats.money;
            QCOMPARE(money, execution_statistics(t, f, s).money);
        }
        QVERIFY(std::isnan(execution_statistics({}, {}, {}).basis_points()));
    }
};

QTEST_APPLESS_MAIN(TstJournalExecution)
#include "tst_journal_execution.moc"
