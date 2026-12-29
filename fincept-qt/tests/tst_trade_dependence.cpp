// TradeDependence: shares and the concentration index of a small country by hand, and the year before
// with a partner that vanished and one that is new.

#include "services/economics/TradeDependence.h"

#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace fincept::services::trade_flows;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

Partner partner(const QString& name, double imports, double exports) {
    return {name, name.left(3).toUpper(), imports, exports};
}

// Exports 50, 20, 10, 10, 5, 5 = 100; imports 10, 40, 0, 30, 20, 100 = 200.
QVector<Partner> six() {
    return {partner("Alpha", 10, 50), partner("Bravo", 40, 20), partner("Carol", 0, 10),
            partner("Delta", 30, 10), partner("Echo", 20, 5),   partner("Foxtrot", 100, 5)};
}

bool has(const QVector<DependenceFact>& facts, DependenceFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const DependenceFact& f) { return f.kind == kind; });
}

DependenceFact fact(const QVector<DependenceFact>& facts, DependenceFact::Kind kind) {
    for (const DependenceFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return {};
}

} // namespace

class TstTradeDependence : public QObject {
    Q_OBJECT
  private slots:
    void shares_and_index() {
        const Concentration e = concentration(six(), Direction::Exports);
        NEAR(e.total, 100, 1e-12);
        QCOMPARE(e.partners, 6);
        QCOMPARE(e.leader, QStringLiteral("Alpha"));
        NEAR(e.first, 0.5, 1e-12);
        NEAR(e.five, 0.95, 1e-12);
        NEAR(e.index, 0.25 + 0.04 + 0.01 + 0.01 + 0.0025 + 0.0025, 1e-12);
        NEAR(e.equal_partners(), 1 / 0.315, 1e-12);
        QCOMPARE(e.for_80, 3); // 50 + 20 + 10
        QCOMPARE(e.adds_up.size(), 6);
        NEAR(e.adds_up.last(), 1, 1e-12);
        const Concentration i = concentration(six(), Direction::Imports);
        QCOMPARE(i.partners, 5); // Carol sells nothing here
        QCOMPARE(i.leader, QStringLiteral("Foxtrot"));
        NEAR(i.first, 0.5, 1e-12);
        NEAR(i.five, 1, 1e-12);
    }

    void odd_input() {
        QCOMPARE(concentration({}, Direction::Exports).partners, 0);
        QVERIFY(std::isnan(concentration({}, Direction::Exports).first));
        QVERIFY(std::isnan(concentration({}, Direction::Exports).equal_partners()));
        const Concentration one = concentration({partner("Only", 0, 7)}, Direction::Exports);
        NEAR(one.index, 1, 1e-12);
        NEAR(one.five, 1, 1e-12);
        QCOMPARE(one.for_80, 1);
        const Concentration bad =
            concentration({partner("A", 0, qQNaN()), partner("B", 0, -5), partner("C", 0, 2)}, Direction::Exports);
        QCOMPARE(bad.partners, 1);
        QVector<Partner> equal;
        for (int i = 0; i < 20; ++i)
            equal.append(partner(QString::number(100 + i), 3, 3));
        NEAR(concentration(equal, Direction::Exports).equal_partners(), 20, 1e-9);
        QCOMPARE(concentration(equal, Direction::Exports).for_80, 16);
    }

    void both_sides_of_the_balance() {
        const auto names = [](const QVector<Partner>& v) {
            QString s;
            for (const Partner& p : v)
                s += p.name;
            return s;
        };
        // Balances +50, +30, +10, 0, -5, -20, -40, -60.
        QVector<Partner> v{{"E", "e", 5, 0},  {"A", "a", 10, 60}, {"D", "d", 7, 7},  {"H", "h", 60, 0},
                           {"B", "b", 0, 30}, {"G", "g", 41, 1},  {"C", "c", 0, 10}, {"F", "f", 20, 0}};
        QCOMPARE(names(largest_balances(v, 4)), QStringLiteral("ABGH"));
        QCOMPARE(names(largest_balances(v, 5)), QStringLiteral("ABFGH"));
        QCOMPARE(names(largest_balances(v, 20)), QStringLiteral("ABCEFGH"));
        // One surplus against five deficits: the deficits take the room that is left.
        v.removeIf([](const Partner& p) { return p.name == "B" || p.name == "C"; });
        v.append({"I", "i", 70, 0});
        QCOMPARE(names(largest_balances(v, 4)), QStringLiteral("AGHI"));
        QCOMPARE(names(largest_balances({{"A", "a", 0, 1}, {"B", "b", 0, 3}, {"C", "c", 0, 2}}, 2)),
                 QStringLiteral("BC"));
        QVERIFY(largest_balances(v, 0).isEmpty());
        QVERIFY(largest_balances(v, -3).isEmpty());
        QVERIFY(largest_balances({}, 4).isEmpty());
        QVERIFY(largest_balances({{"A", "a", kNoTrade, kNoTrade}}, 4).isEmpty());
    }

    void the_year_before() {
        QVector<Partner> before = six();
        before[0].exports = 30;               // Alpha +20
        before[5].imports = 145;              // Foxtrot −45
        before.removeAt(4);                   // Echo is new: +25
        before.append(partner("Golf", 8, 4)); // and Golf is gone: −12
        const auto c = largest_changes(six(), before, 3);
        QCOMPARE(c.size(), 3);
        QCOMPARE(c[0].name, QStringLiteral("Foxtrot"));
        NEAR(c[0].delta(), -45, 1e-12);
        NEAR(c[0].percent(), -30, 1e-9);
        QCOMPARE(c[1].name, QStringLiteral("Echo"));
        QVERIFY(std::isnan(c[1].percent())); // from nothing
        QCOMPARE(c[2].name, QStringLiteral("Alpha"));
        const auto all = largest_changes(six(), before, 100);
        QCOMPARE(all.size(), 4); // the unchanged ones are left out
        QCOMPARE(all.last().name, QStringLiteral("Golf"));
        NEAR(all.last().after, 0, 0);
        QVERIFY(largest_changes(six(), {}, 5).isEmpty());
        QVERIFY(largest_changes({}, six(), 5).isEmpty());
        QVERIFY(largest_changes(six(), six(), 5).isEmpty());
    }

    void what_is_worth_saying() {
        using Kind = DependenceFact::Kind;
        QVERIFY(dependence_facts({}, {}).isEmpty());
        auto f = dependence_facts(six(), {});
        QVERIFY(has(f, Kind::ExportsHang));
        NEAR(fact(f, Kind::ExportsHang).a, 0.5, 1e-12);
        QCOMPARE(fact(f, Kind::ImportsHang).name, QStringLiteral("Foxtrot"));
        QVERIFY(!has(f, Kind::FewCustomers)); // one statement per direction
        QVERIFY(!has(f, Kind::BothWays));
        QVERIFY(!has(f, Kind::GrewMost)); // no year before
        // Deficits: Bravo 20, Delta 20, Echo 15, Foxtrot 95 = 150.
        QCOMPARE(fact(f, Kind::DeficitWith).name, QStringLiteral("Foxtrot"));
        NEAR(fact(f, Kind::DeficitWith).a, 95.0 / 150, 1e-12);

        QVector<Partner> before = six();
        before[0].exports = 30;
        f = dependence_facts(six(), before);
        NEAR(fact(f, Kind::MoreDependent).a, 0.95, 1e-12);
        NEAR(fact(f, Kind::MoreDependent).b, 0.9375, 1e-12);
        QCOMPARE(fact(f, Kind::GrewMost).name, QStringLiteral("Alpha"));
        QVERIFY(!has(f, Kind::FellMost));

        QVector<Partner> equal;
        for (int i = 0; i < 20; ++i)
            equal.append(partner(QString::number(100 + i), 3, 3));
        f = dependence_facts(equal, {});
        QVERIFY(has(f, Kind::WellSpread));
        QVERIFY(!has(f, Kind::DeficitWith));
        equal.resize(8);
        f = dependence_facts(equal, {});
        NEAR(fact(f, Kind::FewCustomers).a, 8, 1e-9);
        QVERIFY(has(f, Kind::BothWays));
        QVERIFY(std::is_sorted(f.cbegin(), f.cend(),
                               [](const DependenceFact& a, const DependenceFact& b) { return a.weight > b.weight; }));
    }
};

QTEST_APPLESS_MAIN(TstTradeDependence)
#include "tst_trade_dependence.moc"
