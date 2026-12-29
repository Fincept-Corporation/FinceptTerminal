// tst_agent_run_list.cpp
//
// The agents screen's run list (screens/agent_config/AgentRunListLogic.h): what a run cost when a
// price is missing, dollars next to credits, and how long a run worked.

#include "screens/agent_config/AgentRunListLogic.h"

#include <QJsonObject>
#include <QObject>
#include <QTest>

#include <algorithm>

using namespace fincept::screens::agent_runs;

namespace {

QJsonObject budget(double used, const QJsonValue& known) {
    QJsonObject b{{"tokens_used", 1200}, {"cost_used", used}, {"max_cost_usd", 5.0}};
    if (!known.isUndefined())
        b.insert("cost_known", known);
    return b;
}

RunRow priced(const QString& id, double cost, bool credits) {
    RunRow r;
    r.id = id;
    r.cost = cost;
    r.cost_in_credits = credits;
    return r;
}

QString shown(const QJsonObject& b) {
    RunRow r;
    set_agentic_cost(r, b);
    return cost_text(r);
}

} // namespace

class TstAgentRunList : public QObject {
    Q_OBJECT

  private slots:
    void an_unknown_price_is_not_zero() {
        QCOMPARE(shown(budget(0.0, false)), QString()); // was "$0.0000"
        QCOMPARE(shown(budget(0.0123, false)), QStringLiteral("≥ $0.0123"));
        QCOMPARE(shown(budget(0.0123, true)), QStringLiteral("$0.0123"));
        QCOMPARE(shown(budget(0.0, true)), QStringLiteral("$0.0000")); // a model on this computer costs nothing
        QCOMPARE(shown({}), QString());
        QCOMPARE(shown(budget(-1.0, true)), QString());

        // A row that is filled again does not keep the old figure.
        RunRow r = priced(QStringLiteral("a"), 3.0, true);
        set_agentic_cost(r, budget(0.0, false));
        QVERIFY(r.cost < 0 && r.cost_partial && !r.cost_in_credits);
    }

    void credits_in_words() {
        RunRow r = priced(QStringLiteral("a"), 12.5, true);
        QCOMPARE(cost_text(r), QStringLiteral("12.50 cr"));
        r.cost_partial = true;
        QCOMPARE(cost_text(r), QStringLiteral("≥ 12.50 cr"));
    }

    void dollars_and_credits_are_not_compared() {
        QList<RunRow> rows{priced("usd-small", 0.02, false), priced("cr-big", 40, true), priced("none", -1, false),
                           priced("usd-big", 1.5, false), priced("cr-small", 2, true)};
        std::sort(rows.begin(), rows.end(), cheaper);
        QStringList order;
        for (const RunRow& r : rows)
            order << r.id;
        QCOMPARE(order, QStringList({"none", "cr-small", "cr-big", "usd-small", "usd-big"}));
        // A strict order, as std::sort and the view's sorting need it.
        for (const RunRow& a : rows) {
            QVERIFY(!cheaper(a, a));
            for (const RunRow& b : rows)
                QVERIFY(!(cheaper(a, b) && cheaper(b, a)));
        }
        QVERIFY(!cheaper(priced("x", -1, false), priced("y", -1, true)));
        QVERIFY(!cheaper(priced("y", -1, true), priced("x", -1, false)));
    }

    void waiting_is_not_working() {
        constexpr qint64 minute = 60000, start = 1700000000000;
        RunRow r;
        r.started_ms = start;
        r.worked_ms = 3 * minute; // before it asked the user something
        QCOMPARE(r.duration_ms(start + 600 * minute), 3 * minute);
        r.working_since_ms = start + 600 * minute; // answered, at work again
        QCOMPARE(r.duration_ms(start + 602 * minute), 5 * minute);
        QCOMPARE(r.duration_ms(start), 3 * minute); // a clock set back takes nothing away
        r.working_since_ms = 0;
        r.finished_ms = start + 602 * minute;
        QCOMPARE(r.duration_ms(start + 900 * minute), 3 * minute);
    }

    void without_a_working_clock() {
        constexpr qint64 minute = 60000, start = 1700000000000;
        RunRow r;
        QVERIFY(!r.has_duration());
        QCOMPARE(r.duration_ms(start), 0);
        r.started_ms = start;
        QVERIFY(r.has_duration());
        QCOMPARE(r.duration_ms(start + 2 * minute), 2 * minute); // running
        r.finished_ms = start + 7 * minute;
        QCOMPARE(r.duration_ms(start + 50 * minute), 7 * minute);
        r.finished_ms = start - minute; // times of two clocks
        QCOMPARE(r.duration_ms(start + 50 * minute), 0);
    }

    void active_runs_first_then_the_newest() {
        RunRow old_active, new_done, newer_done;
        old_active.id = "a", old_active.status = "running", old_active.started_ms = 1;
        new_done.id = "b", new_done.status = "succeeded", new_done.started_ms = 5;
        newer_done.id = "c", newer_done.status = "failed", newer_done.created_ms = 9;
        QVERIFY(run_before(old_active, new_done) && !run_before(new_done, old_active));
        QVERIFY(run_before(newer_done, new_done));
    }
};

QTEST_APPLESS_MAIN(TstAgentRunList)
#include "tst_agent_run_list.moc"
