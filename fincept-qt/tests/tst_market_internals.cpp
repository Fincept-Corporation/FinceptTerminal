// MarketInternals: what counts, what is left out, and when a fact is worth saying.

#include "services/analytics/MarketInternals.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services;
using namespace fincept::services::analytics;
using Kind = InternalsFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

InternalsMember member(const QString& symbol, const QString& group, double price, double change, double avg50,
                       double avg200, double low = qQNaN(), double high = qQNaN()) {
    InternalsMember m;
    m.symbol = symbol;
    m.name = symbol;
    m.group = group;
    m.quote.symbol = symbol;
    m.quote.price = price;
    m.quote.change_pct = change;
    m.quote.fifty_day_average = avg50;
    m.quote.two_hundred_day_average = avg200;
    m.quote.fifty_two_week_low = low;
    m.quote.fifty_two_week_high = high;
    return m;
}

const InternalsFact* find(const QVector<InternalsFact>& facts, Kind kind) {
    for (const InternalsFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstMarketInternals : public QObject {
    Q_OBJECT
  private slots:
    void counts_what_is_there() {
        QVector<InternalsMember> list{
            member("AAA", "Stocks", 110, 1.0, 100, 100, 50, 111), // near its high
            member("BBB", "Stocks", 90, -2.0, 100, 80, 88, 160),  // near its low, below the 50-day average
            member("CCC", "Stocks", 100, 0.0, qQNaN(), 0),        // no averages: a 0 is no level either
        };
        InternalsMember old = member("OLD", "Stocks", 10, 5, 9, 9);
        old.usable = false;
        list.append(old);
        const Internals in = market_internals(list);
        QCOMPARE(in.assets, 4);
        QCOMPARE(in.quoted, 3);
        QCOMPARE(in.up, 1);
        QCOMPARE(in.down, 1);
        QCOMPARE(in.flat, 1);
        QCOMPARE(in.with_50, 2);
        QCOMPARE(in.above_50, 1);
        QCOMPARE(in.above_200, 2);
        QCOMPARE(in.near_high, 1);
        QCOMPARE(in.near_low, 1);
        NEAR(in.median_change, 0, 1e-12);
        NEAR(in.names[0].vs_50, 10, 1e-9);
        NEAR(in.names[1].range_at, 100.0 * 2 / 72, 1e-9);
        QVERIFY(std::isnan(in.names[2].vs_200));
        QVERIFY(!in.names[2].has_trend());
        QCOMPARE(in.groups.size(), 1);
        QCOMPARE(in.groups[0].members, 3);
        QVERIFY(std::isnan(in.groups[0].median_vs_50)); // two of three names have an average
        QVERIFY(internals_facts(in).isEmpty());         // three names are no market
        QCOMPARE(market_internals({}).quoted, 0);
        QVERIFY(internals_facts(market_internals({})).isEmpty());
    }

    void a_new_high_is_at_the_top_of_the_range() {
        const Internals in = market_internals({member("X", "G", 120, 3, 100, 100, 60, 115)});
        NEAR(in.names[0].range_at, 100, 0);
        NEAR(in.names[0].from_high, 0, 0);
        QCOMPARE(in.near_high, 1);
        QCOMPARE(in.near_low, 0);
    }

    void says_uptrend_and_pullback() {
        // 16 of 20 above the 200-day average, 6 of 20 above the 50-day one.
        QVector<InternalsMember> list;
        for (int i = 0; i < 20; ++i)
            list.append(member(QStringLiteral("S%1").arg(i), i < 10 ? "A" : "B", 100, i % 2 ? 0.1 : -0.1,
                               i < 6 ? 95 : 105, i < 16 ? 90 : 110));
        const Internals in = market_internals(list);
        NEAR(in.share_above_200(), 80, 1e-12);
        NEAR(in.share_above_50(), 30, 1e-12);
        const auto facts = internals_facts(in);
        QCOMPARE(facts.first().kind, Kind::Pullback); // the change of character comes first
        QCOMPARE(facts.first().n, 16);
        QCOMPARE(facts.first().m, 20);
        NEAR(facts.first().b, 30, 1e-12);
        QVERIFY(!find(facts, Kind::LongUptrend)); // the same share is not said twice
        QVERIFY(find(facts, Kind::QuietDay));
        QVERIFY(!find(facts, Kind::NearHighs)); // no ranges were given
        const InternalsFact* lead = find(facts, Kind::Leader);
        QVERIFY(lead);
        QCOMPARE(lead->name, QStringLiteral("A"));
        for (int i = 1; i < facts.size(); ++i)
            QVERIFY(facts[i - 1].weight >= facts[i].weight);
    }

    void words_fit_the_shares() {
        // `long_n` and `short_n` of 20 names above their 200- and 50-day average.
        const auto first = [](int long_n, int short_n) {
            QVector<InternalsMember> list;
            for (int i = 0; i < 20; ++i)
                list.append(
                    member(QStringLiteral("S%1").arg(i), "A", 100, 0.5, i < short_n ? 95 : 105, i < long_n ? 90 : 110));
            return internals_facts(market_internals(list)).first().kind;
        };
        QCOMPARE(first(16, 15), Kind::LongUptrend);
        QCOMPARE(first(16, 6), Kind::Pullback);
        QCOMPARE(first(11, 4), Kind::Weakening); // 55 % is no uptrend to pull back from
        QCOMPARE(first(10, 11), Kind::Split);
        QCOMPARE(first(4, 5), Kind::LongDowntrend);
        QCOMPARE(first(4, 12), Kind::Recovery);
        QCOMPARE(first(11, 18), Kind::Strengthening);
    }

    void says_lows_and_a_one_sided_day() {
        QVector<InternalsMember> list;
        for (int i = 0; i < 20; ++i)
            list.append(member(QStringLiteral("S%1").arg(i), "A", i < 8 ? 101 : 150, -1.5, 110, 120, 100, 200));
        list[19].quote.price = 160;
        list[19].quote.fifty_day_average = 110; // 45 % above it
        const auto facts = internals_facts(market_internals(list));
        const InternalsFact* lows = find(facts, Kind::NearLows);
        QVERIFY(lows);
        QCOMPARE(lows->n, 8);
        const InternalsFact* day = find(facts, Kind::OneSidedDay);
        QVERIFY(day);
        QCOMPARE(day->n, 0);
        NEAR(day->b, -1.5, 1e-12);
        const InternalsFact* far = find(facts, Kind::Stretched);
        QVERIFY(far);
        QVERIFY(far->name.startsWith(QStringLiteral("S19")));
        QVERIFY(!find(facts, Kind::Leader)); // one group leads nobody
    }

    void what_is_no_asset_is_in_no_share() {
        QVector<InternalsMember> list;
        for (int i = 0; i < 4; ++i) { // pairs far above their averages
            list.append(member(QStringLiteral("PAIR%1").arg(i), "Forex", 150, 2, 100, 100, 90, 150));
            list.last().standing = InternalsMember::Standing::MapOnly;
        }
        for (int i = 0; i < 4; ++i)
            list.append(member(QStringLiteral("S%1").arg(i), "Stocks", 100, -1, 105, 110, 80, 160));
        list.append(member("^TNX", "Bonds", 4.2, 3.0, 4.0, 4.1, 3.9, 4.3));
        list.last().standing = InternalsMember::Standing::LeftOut;
        const Internals in = market_internals(list);
        QCOMPARE(in.assets, 4);
        QCOMPARE(in.quoted, 4);
        QCOMPARE(in.up, 0);
        QCOMPARE(in.above_50, 0);
        QCOMPARE(in.near_high, 0);
        NEAR(in.median_change, -1, 1e-12);
        QCOMPARE(in.names.size(), 8); // pairs are on the map, the yield is not
        QCOMPARE(in.groups.size(), 2);
        QCOMPARE(in.groups[0].members, 4);
        QCOMPARE(in.groups[0].assets, 0);
        NEAR(in.groups[0].range_mid, 100, 1e-12);       // its place in the yearly range is a fact
        QVERIFY(std::isnan(in.groups[0].median_vs_50)); // its strength is not
        QVERIFY(!find(internals_facts(in), Kind::Leader));
        QVERIFY(!find(internals_facts(in), Kind::Stretched));
    }
};

QTEST_APPLESS_MAIN(TstMarketInternals)
#include "tst_market_internals.moc"
