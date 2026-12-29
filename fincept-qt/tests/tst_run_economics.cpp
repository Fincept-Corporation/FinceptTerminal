// RunEconomics: what agent runs cost and how often they succeed, on small sets worked out by hand.

#include "services/agent_tasks/RunEconomics.h"

#include <QSet>
#include <QtTest>

#include <cmath>
#include <random>

using namespace fincept::agent_tasks::economics;
using Kind = RunCostFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

FinishedRun run(const char* group, Outcome outcome, double cost, bool credits = false) {
    FinishedRun r;
    r.group = QString::fromLatin1(group);
    r.outcome = outcome;
    r.cost = cost;
    r.credits = credits;
    return r;
}

void add(QVector<FinishedRun>* runs, int n, const FinishedRun& r) {
    for (int i = 0; i < n; ++i)
        runs->append(r);
}

/// Claude: 9 of 10 at $0.10, the failure cost $0.30. Codex: 4 of 10 at $0.50 each.
QVector<FinishedRun> two_engines() {
    QVector<FinishedRun> runs;
    add(&runs, 9, run("Claude", Outcome::Succeeded, 0.10));
    add(&runs, 1, run("Claude", Outcome::Failed, 0.30));
    add(&runs, 4, run("Codex", Outcome::Succeeded, 0.50));
    add(&runs, 6, run("Codex", Outcome::Failed, 0.50));
    return runs;
}

const GroupStats* group(const RunEconomics& e, const char* name) {
    for (const GroupStats& g : e.groups) {
        if (g.name == QLatin1String(name))
            return &g;
    }
    return nullptr;
}

const RunCostFact* find(const QVector<RunCostFact>& facts, Kind kind) {
    for (const RunCostFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstRunEconomics : public QObject {
    Q_OBJECT
  private slots:
    void failures_are_paid_for_by_the_results() {
        const RunEconomics e = run_economics(two_engines());
        const GroupStats* claude = group(e, "Claude");
        const GroupStats* codex = group(e, "Codex");
        QVERIFY(claude && codex);
        NEAR(claude->rate(), 0.9, 1e-12);
        NEAR(claude->dollars.total, 1.2, 1e-12);
        NEAR(claude->dollars.per_result(), 1.2 / 9, 1e-12);
        NEAR(claude->dollars.lost, 0.3, 1e-12);
        NEAR(claude->dollar_runs.median, 0.10, 1e-12);
        NEAR(claude->dollar_runs.high, 0.30, 1e-12);
        NEAR(codex->dollars.per_result(), 5.0 / 4, 1e-12);
        NEAR(codex->dollars.lost_share(), 0.6, 1e-12);
        NEAR(e.all.dollars.total, 6.2, 1e-12);
        QCOMPARE(e.all.runs(), 20);
    }

    void dollars_and_credits_are_never_added() {
        QVector<FinishedRun> runs = two_engines();
        add(&runs, 5, run("Chat", Outcome::Succeeded, 2, true));
        add(&runs, 1, run("Chat", Outcome::Stopped, 3, true));
        const RunEconomics e = run_economics(runs);
        NEAR(e.all.dollars.total, 6.2, 1e-12);
        NEAR(e.all.credits.total, 13, 1e-12);
        NEAR(e.all.credits.lost, 3, 1e-12);
        const GroupStats* chat = group(e, "Chat");
        QCOMPARE(chat->dollars.runs, 0);
        QVERIFY(std::isnan(chat->dollars.per_result()) && std::isnan(chat->dollar_runs.median));
        NEAR(chat->credits.per_result(), 13.0 / 5, 1e-12);
        QCOMPARE(chat->stopped, 1);
        NEAR(chat->rate(), 1, 0); // a run somebody stopped is no failure
        const QVector<RunCostFact> facts = run_cost_facts(e);
        QVERIFY(!find(facts, Kind::CheaperResult)->credits); // the two that pay in dollars are compared
    }

    void a_cost_nobody_reported_is_not_zero() {
        QVector<FinishedRun> runs = two_engines();
        add(&runs, 8, run("Agentic", Outcome::Succeeded, kUnknown));
        add(&runs, 2, run("Agentic", Outcome::Succeeded, -1));
        add(&runs, 1, run("Agentic", Outcome::Succeeded, 0.4));
        const RunEconomics e = run_economics(runs);
        const GroupStats* agentic = group(e, "Agentic");
        QCOMPARE(agentic->cost_unknown, 10);
        NEAR(agentic->dollars.per_result(), 0.4, 1e-12); // from the one that said so
        QCOMPARE(e.all.cost_unknown, 10);
        const QVector<RunCostFact> said = run_cost_facts(e);
        const RunCostFact* f = find(said, Kind::CostUnknown);
        QVERIFY(f);
        QCOMPARE(f->n, 10);
        QCOMPARE(f->m, 31);
        QCOMPARE(f->name, QStringLiteral("Agentic"));
        // Free is a cost: a run on a model of one's own reported zero.
        QCOMPARE(run_economics({run("Local", Outcome::Succeeded, 0)}).all.cost_unknown, 0);
    }

    void what_stands_out_between_two_engines() {
        const QVector<RunCostFact> f = run_cost_facts(run_economics(two_engines()));
        const RunCostFact* cheap = find(f, Kind::CheaperResult);
        QVERIFY(cheap);
        QCOMPARE(cheap->name, QStringLiteral("Claude"));
        QCOMPARE(cheap->other, QStringLiteral("Codex"));
        NEAR(cheap->b / cheap->a, 1.25 / (1.2 / 9), 1e-9);
        const RunCostFact* sure = find(f, Kind::MoreReliable); // 90 against 40 %: z = 2.34
        QVERIFY(sure);
        NEAR(sure->a, 0.9, 1e-12);
        NEAR(sure->b, 0.4, 1e-12);
        const RunCostFact* lost = find(f, Kind::Lost);
        QVERIFY(lost && !lost->credits);
        NEAR(lost->a, 3.3 / 6.2, 1e-12);
        NEAR(lost->b, 3.3, 1e-12);
    }

    void more_engines_need_a_larger_difference() {
        // The same two and a third one in between: the extremes of three are apart more easily by luck.
        QVector<FinishedRun> runs = two_engines();
        add(&runs, 7, run("Gemini", Outcome::Succeeded, 0.2));
        add(&runs, 3, run("Gemini", Outcome::Failed, 0.2));
        QVector<RunCostFact> f = run_cost_facts(run_economics(runs));
        QVERIFY(!find(f, Kind::MoreReliable));
        QCOMPARE(find(f, Kind::NoneMoreReliable)->n, 3);
        // One engine alone is not compared with anything.
        runs = two_engines().mid(0, 10);
        f = run_cost_facts(run_economics(runs));
        QVERIFY(!find(f, Kind::MoreReliable) && !find(f, Kind::NoneMoreReliable) && !find(f, Kind::CheaperResult));
    }

    void a_lower_bound_is_not_the_cheaper_one() {
        QVector<FinishedRun> runs = two_engines();
        runs[0].at_least = true; // some calls of the cheap engine had no known price
        const RunEconomics e = run_economics(runs);
        QVERIFY(group(e, "Claude")->dollars.at_least && !group(e, "Codex")->dollars.at_least);
        QVERIFY(!find(run_cost_facts(e), Kind::CheaperResult));
        runs[0].at_least = false;
        runs[19].at_least = true; // of the dear one: it is dearer still
        QVERIFY(find(run_cost_facts(run_economics(runs)), Kind::CheaperResult)->at_least);
    }

    void the_error_that_keeps_coming_back() {
        QVector<FinishedRun> runs = two_engines();
        int k = 0;
        for (FinishedRun& r : runs) {
            if (r.outcome == Outcome::Failed)
                r.error = ++k <= 4 ? QStringLiteral("Rate limited, retry in %1 s\nat 0x7f%2").arg(30 + k).arg(k)
                                   : QStringLiteral("Something else %1").arg(QChar('a' + k));
        }
        const RunEconomics e = run_economics(runs);
        QCOMPARE(e.common_error, QStringLiteral("Rate limited, retry in # s"));
        QCOMPARE(e.common_error_runs, 4);
        const QVector<RunCostFact> said = run_cost_facts(e);
        const RunCostFact* f = find(said, Kind::CommonError);
        QVERIFY(f);
        QCOMPARE(f->n, 4);
        QCOMPARE(f->m, 7);
    }

    void nothing_and_next_to_nothing() {
        const RunEconomics none = run_economics({});
        QVERIFY(none.groups.isEmpty() && std::isnan(none.all.rate()) && std::isnan(none.all.dollars.lost_share()));
        QVERIFY(run_cost_facts(none).isEmpty());
        const RunEconomics stopped = run_economics({run("A", Outcome::Stopped, 0.2)});
        QVERIFY(std::isnan(stopped.all.rate()) && std::isnan(stopped.all.dollars.per_result()));
        QCOMPARE(find(run_cost_facts(stopped), Kind::FewRuns)->n, 0);
    }

    void minutes_of_the_runs_that_succeeded() {
        QVector<FinishedRun> runs;
        for (double m : {2.0, 9.0, 4.0}) {
            FinishedRun r = run("A", Outcome::Succeeded, 0.1);
            r.minutes = m;
            runs.append(r);
        }
        runs.append(run("A", Outcome::Failed, 0.1));
        runs.last().minutes = 500;
        NEAR(run_economics(runs).all.median_minutes, 4, 1e-12);
    }

    void any_runs_give_sound_facts() {
        std::mt19937 rng(8);
        std::uniform_real_distribution<double> u(0, 1);
        const char* names[] = {"A", "B", "C", "D"};
        for (int round = 0; round < 300; ++round) {
            QVector<FinishedRun> runs;
            for (int i = static_cast<int>(rng() % 80); i > 0; --i) {
                FinishedRun r = run(names[rng() % 4], static_cast<Outcome>(rng() % 3), u(rng) < 0.3 ? kUnknown : u(rng),
                                    rng() % 3 == 0);
                r.at_least = rng() % 9 == 0;
                runs.append(r);
            }
            const RunEconomics e = run_economics(runs);
            int counted = 0;
            double dollars = 0;
            for (const GroupStats& g : e.groups) {
                counted += g.runs();
                dollars += g.dollars.total;
                QCOMPARE(g.dollars.runs + g.credits.runs + g.cost_unknown, g.runs());
            }
            QCOMPARE(counted, static_cast<int>(runs.size()));
            NEAR(dollars, e.all.dollars.total, 1e-9);
            QSet<int> seen;
            double last = std::numeric_limits<double>::infinity();
            const QVector<RunCostFact> facts = run_cost_facts(e);
            for (const RunCostFact& f : facts) {
                QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                last = f.weight;
                QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                seen.insert(static_cast<int>(f.kind));
            }
        }
    }
};

QTEST_APPLESS_MAIN(TstRunEconomics)
#include "tst_run_economics.moc"
