// QuotePollPlan.h: which prices are asked for by REST, and when.

#include "trading/QuotePollPlan.h"

#include <QTest>

using fincept::trading::QuotePollPlan;

class TstQuotePollPlan : public QObject {
    Q_OBJECT

    static constexpr qint64 kNow = 1'800'000'000'000;
    const QVector<QuotePollPlan::Want> list_{{"SBIN"}, {"TCS", true}, {"INFY"}};

  private slots:
    void everything_is_due_at_first_the_one_on_screen_in_front() {
        QuotePollPlan plan;
        QCOMPARE(plan.due(list_, false, kNow), QStringList({"TCS", "SBIN", "INFY"}));
    }

    void without_a_live_feed_the_screen_gets_3_seconds_and_the_list_10() {
        QuotePollPlan plan;
        plan.note_poll({"SBIN", "TCS", "INFY"}, true, 200, kNow);
        QVERIFY(plan.due(list_, false, kNow + 2'900).isEmpty());
        QCOMPARE(plan.due(list_, false, kNow + 3'000), QStringList{"TCS"});
        QCOMPARE(plan.due(list_, false, kNow + 10'000), QStringList({"TCS", "SBIN", "INFY"}));
    }

    void what_the_feed_delivers_is_left_alone() {
        QuotePollPlan plan;
        plan.note_poll({"SBIN", "TCS", "INFY"}, true, 200, kNow);
        plan.note_quote("TCS", true, kNow + 1'000);
        plan.note_quote("SBIN", true, kNow + 1'000);
        // INFY never came through the feed: more symbols than the plan allows, an index it lacks.
        QCOMPARE(plan.due(list_, true, kNow + 60'000), QStringList{"INFY"});
        // A listing that has gone quiet is checked every five minutes.
        plan.note_quote("INFY", true, kNow + 300'000);
        QCOMPARE(plan.due(list_, true, kNow + 301'000), QStringList({"TCS", "SBIN"}));
    }

    void the_feed_going_down_brings_everything_back() {
        QuotePollPlan plan;
        for (const auto& w : list_)
            plan.note_quote(w.symbol, true, kNow);
        QVERIFY(plan.due(list_, true, kNow + 5'000).isEmpty());
        plan.restart();
        QCOMPARE(plan.due(list_, false, kNow + 5'000).size(), 3);
    }

    void closed_markets_are_asked_rarely() {
        QuotePollPlan plan;
        const QVector<QuotePollPlan::Want> closed{{"TCS", true, false}};
        plan.note_poll({"TCS"}, true, 200, kNow);
        QVERIFY(plan.due(closed, false, kNow + 299'000).isEmpty());
        QCOMPARE(plan.due(closed, false, kNow + 300'000), QStringList{"TCS"});
        plan.note_quote("TCS", true, kNow + 300'000);
        QVERIFY(plan.due(closed, true, kNow + 900'000).isEmpty()); // the last price stands
    }

    void a_slow_or_refusing_broker_is_given_time() {
        QuotePollPlan plan;
        plan.note_poll({"TCS"}, true, 4'000, kNow); // one request per symbol
        QVERIFY(plan.due(list_, false, kNow + 7'900).isEmpty());
        QVERIFY(!plan.due(list_, false, kNow + 8'000).isEmpty());

        qint64 now = kNow + 100'000;
        qint64 pause = 0;
        for (int refusal = 0; refusal < 8; ++refusal) {
            plan.note_poll({"TCS"}, false, 100, now);
            qint64 wait = 0;
            while (plan.due(list_, false, now + wait).isEmpty())
                wait += 1'000;
            QVERIFY(wait >= pause);
            pause = wait;
            now += wait;
        }
        QCOMPARE(pause, QuotePollPlan::kLongestPauseMs);
        plan.note_poll({"TCS"}, true, 100, now);
        QVERIFY(!plan.due(list_, false, now + 3'000).isEmpty()); // forgiven
    }

    void a_rationed_broker_gets_its_allowance_spent_on_the_screen_first() {
        QuotePollPlan plan;
        plan.set_symbols_per_minute(8);
        QVector<QuotePollPlan::Want> wanted{{"TCS", true}};
        for (int i = 0; i < 20; ++i)
            wanted.append({QStringLiteral("S%1").arg(i)});
        QHash<QString, int> asked;
        int total = 0;
        for (qint64 at = 0; at < 10 * 60'000; at += 3'000) {
            const QStringList due = plan.due(wanted, false, kNow + at);
            if (due.isEmpty())
                continue;
            QVERIFY(due.size() <= 2);
            for (const QString& s : due)
                ++asked[s];
            total += due.size();
            plan.note_poll(due, true, 300, kNow + at);
        }
        QVERIFY2(total <= 82, qPrintable(QString::number(total)));
        QCOMPARE(asked.size(), 21); // nobody starves
        for (int i = 0; i < 20; ++i)
            QVERIFY(asked.value("TCS") > 10 * asked.value(QStringLiteral("S%1").arg(i)));
    }

    void forgets_what_nobody_asks_for() {
        QuotePollPlan plan;
        plan.note_quote("TCS", true, kNow);
        plan.keep_only({"SBIN"});
        QCOMPARE(plan.due({{"TCS"}}, true, kNow + 1), QStringList{"TCS"});
    }
};

QTEST_GUILESS_MAIN(TstQuotePollPlan)
#include "tst_quote_poll_plan.moc"
