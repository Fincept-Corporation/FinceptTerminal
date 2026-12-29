// SignalChurn: small rankings worked out by hand, and rankings at random, which must look like chance.

#include "services/ai_quant_lab/SignalChurn.h"

#include <QSet>
#include <QtTest>

#include <cmath>
#include <random>

using namespace fincept::services::quant;
using Kind = ChurnFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

const QDate kStart(2026, 3, 2);

/// One string per date with the names from best to worst: "ABCDE".
QVector<SignalScore> rankings(const QStringList& days) {
    QVector<SignalScore> out;
    for (int d = 0; d < days.size(); ++d) {
        for (int k = 0; k < days.at(d).size(); ++k)
            out.append({kStart.addDays(d), QString(days.at(d).at(k)), 1.0 - 0.1 * k});
    }
    return out;
}

template <class F>
QVector<SignalScore> grid(int names, int days, F score) {
    QVector<SignalScore> out;
    for (int d = 0; d < days; ++d) {
        for (int n = 0; n < names; ++n)
            out.append({kStart.addDays(d), QStringLiteral("N%1").arg(n, 2, 10, QLatin1Char('0')),
                        static_cast<double>(score(n, d))});
    }
    return out;
}

const ChurnFact* find(const QVector<ChurnFact>& facts, Kind kind) {
    for (const ChurnFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstSignalChurn : public QObject {
    Q_OBJECT
  private slots:
    void four_days_by_hand() {
        // Top two: AB, AC, CA, ED. Kept from day to day: one, two, none of two each.
        const SignalChurn s = signal_churn(rankings({"ABCDE", "ACBDE", "CADBE", "EDCAB"}), false, 2);
        QVERIFY(s.valid());
        QCOMPARE(s.dates.size(), 4);
        QCOMPARE(s.names, 5);
        QCOMPARE(s.top, 2);
        NEAR(s.by_chance, 0.4, 1e-12);
        QCOMPARE(s.after.size(), 2); // five dates later there is nothing yet
        NEAR(s.kept(), 0.5, 1e-12);
        QCOMPARE(s.after[0].samples, 3);
        NEAR(s.after[1].kept, 0.25, 1e-12); // AB → CA one, AC → ED none
        NEAR(s.stay, 2, 1e-12);
        // Half of the group sold and replaced on each of 252 days, three quarters on 126.
        NEAR(s.after[0].yearly_cost, 0.5 * 2 * 0.001 * 252, 1e-12);
        NEAR(s.after[1].yearly_cost, 0.75 * 2 * 0.001 * 126, 1e-12);
        QCOMPARE(s.history[0].name, QStringLiteral("A"));
        QCOMPARE(s.history[0].days_in, 3);
        QCOMPARE(s.history[1].name, QStringLiteral("C"));
        NEAR(s.history[0].place[0], 1, 1e-12);
        NEAR(s.history[0].place[2], 0.75, 1e-12);
        NEAR(s.history[0].place[3], 0.25, 1e-12);
        QCOMPARE(s.entered, (QStringList{"E", "D"}));
        QCOMPARE(s.left, (QStringList{"C", "A"}));
        // Half of two names on three days, 40 % by chance: that decides nothing.
        QCOMPARE(churn_facts(s).first().kind, Kind::Unclear);
    }

    void the_order_of_the_rows_does_not_matter() {
        QVector<SignalScore> rows = rankings({"ABCDE", "ACBDE", "CADBE", "EDCAB"});
        std::mt19937 rng(5);
        std::shuffle(rows.begin(), rows.end(), rng);
        const SignalChurn s = signal_churn(rows, false, 2);
        NEAR(s.kept(), 0.5, 1e-12);
        QCOMPARE(s.entered, (QStringList{"E", "D"}));
    }

    void an_incomplete_first_day_is_left_out() {
        QVector<SignalScore> rows = rankings({"E", "ABCDE", "ACBDE", "CADBE"});
        const SignalChurn s = signal_churn(rows, true, 2);
        QCOMPARE(s.dates.first(), kStart.addDays(1));
        NEAR(s.kept(), 0.75, 1e-12);
    }

    void days_without_an_order() {
        QVector<SignalScore> rows = rankings({"ABCDE", "ACBDE", "CADBE", "EDCAB"});
        for (int n = 0; n < 5; ++n)
            rows.append({kStart.addDays(10), QString(QChar('A' + n)), 0.25});
        const SignalChurn s = signal_churn(rows, false, 2);
        QCOMPARE(s.flat_dates, 1);
        QCOMPARE(s.dates.size(), 4);
        QCOMPARE(find(churn_facts(s), Kind::NoOrder)->n, 1);
        const SignalChurn flat = signal_churn(grid(10, 20, [](int, int) { return 0.1; }));
        QVERIFY(!flat.valid());
        QCOMPARE(flat.flat_dates, 20);
        QCOMPARE(churn_facts(flat).size(), 1);
    }

    void too_little_to_say_anything() {
        QVERIFY(!signal_churn({}).valid());
        QVERIFY(churn_facts(signal_churn({})).isEmpty());
        QVERIFY(!signal_churn(rankings({"ABCDE", "ACBDE"})).valid());
        QVERIFY(!signal_churn(rankings({"AB", "BA", "AB"})).valid()); // two names are no ranking
        QVector<SignalScore> holes = rankings({"ABCDE", "ACBDE", "CADBE"});
        holes[0].score = kNoChurn;
        holes[7].date = QDate();
        holes[9].name.clear();
        const SignalChurn s = signal_churn(holes, false, 2);
        QVERIFY(s.valid());
        QVERIFY(std::isnan(s.history[0].place[0]) || std::isnan(s.history[1].place[0])); // A has no score that day
    }

    void a_group_is_a_fifth_of_the_names() {
        QCOMPARE(signal_churn(rankings({"ABCDE", "ACBDE", "CADBE"})).top, 2); // one name would be no group
        QCOMPARE(signal_churn(rankings({"ABC", "ACB", "CAB"})).top, 2);
        QCOMPARE(signal_churn(grid(30, 5, [](int n, int d) { return n * 7 % 30 + d; })).top, 6);
        QCOMPARE(signal_churn(rankings({"ABC", "ACB", "CAB"}), false, 50).top, 2); // never all of them
    }

    void a_ranking_at_random_is_a_lottery() {
        std::mt19937 rng(11);
        std::uniform_real_distribution<double> u(0, 1);
        const SignalChurn s = signal_churn(grid(30, 120, [&](int, int) { return u(rng); }));
        NEAR(s.by_chance, 0.2, 1e-12);
        NEAR(s.kept(), 0.2, 0.04);
        QVERIFY(find(churn_facts(s), Kind::Lottery) && !find(churn_facts(s), Kind::Keeps));
        QVERIFY(!find(churn_facts(s), Kind::Regulars));
        QVERIFY(std::isnan(find(churn_facts(s), Kind::Costs)->b)); // no pace is the right one for a lottery
    }

    void a_slow_signal_keeps_its_names() {
        const SignalChurn s = signal_churn(grid(30, 80, [](int n, int d) { return std::sin(0.03 * d + n); }));
        QVERIFY(s.kept() > 0.85 && s.kept() < 0.98);
        for (int i = 1; i < s.after.size(); ++i)
            QVERIFY(s.after[i].kept < s.after[i - 1].kept);
        const QVector<ChurnFact> f = churn_facts(s);
        QCOMPARE(f.first().kind, Kind::Keeps);
        NEAR(f.first().c, 1 / (1 - s.kept()), 1e-9);
        const ChurnFact* cost = find(f, Kind::Costs);
        QVERIFY(cost && std::isnan(cost->b)); // names only drift out: they are sold once at any pace
    }

    void names_that_come_and_go_are_cheaper_to_trade_seldom() {
        std::mt19937 rng(4);
        std::normal_distribution<double> nd(0, 0.3);
        const SignalChurn s = signal_churn(grid(30, 120, [&](int n, int) { return 0.1 * n + nd(rng); }));
        const QVector<ChurnFact> said = churn_facts(s);
        const ChurnFact* cost = find(said, Kind::Costs);
        QVERIFY(cost);
        QCOMPARE(static_cast<int>(cost->c), 20); // the group of today is as good a guess after 20 days as after one
        QVERIFY(cost->b < 0.1 * cost->a);
    }

    void a_signal_that_never_changes() {
        const SignalChurn s = signal_churn(grid(10, 30, [](int n, int) { return 0.1 * n; }));
        NEAR(s.kept(), 1, 0);
        QVERIFY(std::isinf(s.stay));
        QVERIFY(s.entered.isEmpty() && s.left.isEmpty());
        const QVector<ChurnFact> f = churn_facts(s);
        QVERIFY(find(f, Kind::Frozen) && !find(f, Kind::Costs) && !find(f, Kind::Entered));
    }

    void any_scores_give_sound_facts() {
        std::mt19937 rng(2);
        std::normal_distribution<double> nd(0, 1);
        for (int run = 0; run < 200; ++run) {
            const int names = static_cast<int>(rng() % 25);
            const int days = static_cast<int>(rng() % 30);
            const SignalChurn s = signal_churn(
                grid(names, days, [&](int n, int) { return rng() % 9 == 0 ? kNoChurn : n * 0.05 + nd(rng); }), run % 2);
            for (const GroupAfter& g : s.after)
                QVERIFY(g.kept >= 0 && g.kept <= 1 && g.yearly_cost >= 0);
            QSet<int> seen;
            double last = std::numeric_limits<double>::infinity();
            const QVector<ChurnFact> facts = churn_facts(s);
            for (const ChurnFact& f : facts) {
                QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                last = f.weight;
                QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                seen.insert(static_cast<int>(f.kind));
            }
        }
    }
};

QTEST_APPLESS_MAIN(TstSignalChurn)
#include "tst_signal_churn.moc"
