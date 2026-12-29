// BarsFetchQueue: chart data goes to the yfinance daemon in small requests, one at a time,
// so a slow history can hold back neither the quotes nor the other charts.

#include "services/markets/BarsFetchQueue.h"

#include <QTest>

using namespace fincept::services;

namespace {

BarsHistory tbf_history(const QString& symbol, const QString& period = QStringLiteral("1y")) {
    return {QStringLiteral("market:history:%1:%2:1d").arg(symbol, period), symbol, period, QStringLiteral("1d")};
}

QVector<BarsHistory> tbf_histories(const QString& prefix, int count) {
    QVector<BarsHistory> out;
    for (int i = 0; i < count; ++i)
        out.append(tbf_history(prefix + QString::number(i)));
    return out;
}

QStringList tbf_symbols(const QString& prefix, int count) {
    QStringList out;
    for (int i = 0; i < count; ++i)
        out.append(prefix + QString::number(i));
    return out;
}

} // namespace

class TstBarsFetchQueue : public QObject {
    Q_OBJECT

  private slots:
    void nothing_to_do_hands_out_nothing();
    void one_request_is_out_at_a_time();
    void sparklines_go_in_groups_and_histories_alone();
    void order_is_kept_within_a_table();
    void a_chart_just_opened_goes_ahead_of_a_table();
    void what_is_pending_is_not_asked_twice();
    void an_ended_request_can_be_asked_again();
    void done_without_a_request_is_harmless();
};

void TstBarsFetchQueue::nothing_to_do_hands_out_nothing() {
    BarsFetchQueue q;
    QVERIFY(!q.take());
    q.add({}, {});
    q.add({QString()}, {BarsHistory{}}); // nothing to key an answer on
    QCOMPARE(q.waiting(), 0);
    QVERIFY(!q.take());
}

void TstBarsFetchQueue::one_request_is_out_at_a_time() {
    BarsFetchQueue q;
    q.add({}, tbf_histories(QStringLiteral("T"), 5));
    QCOMPARE(q.waiting(), 5);
    QVERIFY(q.take());
    QVERIFY(!q.take()); // the daemon still works on the first
    QCOMPARE(q.waiting(), 4);
    q.done();
    QVERIFY(q.take());
    QCOMPARE(q.waiting(), 3);
}

void TstBarsFetchQueue::sparklines_go_in_groups_and_histories_alone() {
    BarsFetchQueue q;
    q.add(tbf_symbols(QStringLiteral("S"), 45), tbf_histories(QStringLiteral("T"), 5));
    QStringList sparks;
    QStringList histories;
    QVector<qsizetype> groups;
    while (const auto r = q.take()) {
        QVERIFY(r->sparklines.isEmpty() != r->history.topic.isEmpty()); // one or the other, never both
        if (!r->sparklines.isEmpty()) {
            groups.append(r->sparklines.size());
            sparks += r->sparklines;
        } else {
            histories.append(r->history.symbol);
        }
        q.done();
    }
    QCOMPARE(groups, (QVector<qsizetype>{20, 20, 5}));
    QCOMPARE(sparks, tbf_symbols(QStringLiteral("S"), 45)); // every one, in order, once
    QCOMPARE(histories, tbf_symbols(QStringLiteral("T"), 5));
}

void TstBarsFetchQueue::order_is_kept_within_a_table() {
    BarsFetchQueue q;
    q.add({}, tbf_histories(QStringLiteral("A"), 4));
    q.add({}, tbf_histories(QStringLiteral("B"), 4));
    QStringList got;
    while (const auto r = q.take()) {
        got.append(r->history.symbol);
        q.done();
    }
    QCOMPARE(got, tbf_symbols(QStringLiteral("A"), 4) + tbf_symbols(QStringLiteral("B"), 4));
}

void TstBarsFetchQueue::a_chart_just_opened_goes_ahead_of_a_table() {
    BarsFetchQueue q;
    q.add(tbf_symbols(QStringLiteral("S"), 30), tbf_histories(QStringLiteral("T"), 50));
    const auto running = q.take();
    QVERIFY(running && running->sparklines.size() == 20);

    q.add({}, {tbf_history(QStringLiteral("AAPL"), QStringLiteral("5d"))});
    QVERIFY(!q.take()); // it does not interrupt what is running
    q.done();
    const auto next = q.take();
    QVERIFY(next);
    QCOMPARE(next->history.symbol, QStringLiteral("AAPL"));
    q.done();
    QCOMPARE(q.take()->sparklines.size(), qsizetype(10)); // then the table goes on where it was
}

void TstBarsFetchQueue::what_is_pending_is_not_asked_twice() {
    BarsFetchQueue q;
    q.add({QStringLiteral("AAPL")}, tbf_histories(QStringLiteral("T"), 5));
    // The hub gave up waiting and asks again while everything is still queued.
    q.add({QStringLiteral("AAPL"), QStringLiteral("MSFT")}, tbf_histories(QStringLiteral("T"), 6));
    QCOMPARE(q.waiting(), 1 + 5 + 1 + 1); // only MSFT and T5 are new

    const auto running = q.take();
    QVERIFY(running && running->sparklines == QStringList{QStringLiteral("AAPL")});
    q.add({QStringLiteral("AAPL")}, {}); // being fetched right now: that answer will do
    QCOMPARE(q.waiting(), 5 + 1 + 1);

    // Another period of the same symbol is another series.
    q.add({}, {tbf_history(QStringLiteral("T0"), QStringLiteral("5y"))});
    QCOMPARE(q.waiting(), 5 + 1 + 1 + 1);
}

void TstBarsFetchQueue::an_ended_request_can_be_asked_again() {
    BarsFetchQueue q;
    q.add({QStringLiteral("AAPL")}, {});
    QVERIFY(q.take());
    q.done();
    q.add({QStringLiteral("AAPL")}, {tbf_history(QStringLiteral("AAPL"))});
    QCOMPARE(q.waiting(), 2);
    QCOMPARE(q.take()->history.symbol, QStringLiteral("AAPL"));
    q.done();
    q.add({}, {tbf_history(QStringLiteral("AAPL"))});
    QCOMPARE(q.waiting(), 2);
}

void TstBarsFetchQueue::done_without_a_request_is_harmless() {
    BarsFetchQueue q;
    q.done();
    q.add({QStringLiteral("AAPL")}, {});
    q.done(); // nothing is out: the waiting one stays
    QCOMPARE(q.waiting(), 1);
    QVERIFY(q.take());
}

QTEST_GUILESS_MAIN(TstBarsFetchQueue)
#include "tst_bars_fetch_queue.moc"
