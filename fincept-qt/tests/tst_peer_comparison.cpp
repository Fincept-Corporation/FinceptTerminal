// PeerComparison: many series of one unit side by side. The expected figures come from pandas and scipy on
// the same made-up lists (rank, quantile, binomtest).

#include "services/analytics/PeerComparison.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;
using Kind = PeerFact::Kind;
using Apart = PeerComparison::Apart;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr int kFrom = 1995;
constexpr int kTo = 2026; // a projection
constexpr int kCount = 40;

/// Pseudo-random numbers in −0.5..0.5, the same in every language.
QVector<double> noise(int n, quint64 seed) {
    QVector<double> out;
    for (int i = 0; i < n; ++i) {
        seed = (1103515245ULL * seed + 12345ULL) % 2147483648ULL;
        out.append(double(seed) / 2147483648.0 - 0.5);
    }
    return out;
}

double year(int y) {
    return series_ms(QDate(y, 1, 1));
}

PeerSeries named(int i) {
    PeerSeries s;
    s.name = QStringLiteral("C%1").arg(i, 2, 10, QLatin1Char('0'));
    return s;
}

void drop_year(PeerSeries& s, int y) {
    s.points.removeIf([y](const QPointF& p) { return p.x() == year(y); });
}

/// Forty countries that drift apart: each keeps its side of 3 %, further out every year. Ten have no 2025,
/// one begins in 2005.
QVector<PeerSeries> rates() {
    const QVector<double> side = noise(kCount, 5);
    QVector<PeerSeries> out;
    for (int i = 0; i < kCount; ++i) {
        PeerSeries s = named(i);
        const QVector<double> e = noise(kTo - kFrom + 1, 1000 + 37 * quint64(i));
        for (int y = kFrom; y <= kTo; ++y) {
            if ((i >= 30 && y == 2025) || (i == 3 && y < 2005))
                continue;
            s.points.append({year(y), 3 + 4 * side[i] * (0.6 + 0.06 * (y - kFrom)) + 0.5 * e[y - kFrom]});
        }
        out.append(s);
    }
    return out;
}

/// Levels of very different size that all grow.
QVector<PeerSeries> levels() {
    const QVector<double> size = noise(kCount, 5);
    QVector<PeerSeries> out;
    for (int i = 0; i < kCount; ++i) {
        PeerSeries s = named(i);
        const QVector<double> e = noise(kTo - kFrom + 1, 3000 + 41 * quint64(i));
        double v = std::exp(8 * size[i]);
        for (int y = kFrom; y <= kTo; ++y)
            s.points.append({year(y), v *= 1.03 + 0.08 * e[y - kFrom]});
        out.append(s);
    }
    return out;
}

const PeerFact* find(const QVector<PeerFact>& facts, Kind kind) {
    for (const PeerFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstPeerComparison : public QObject {
    Q_OBJECT
  private slots:
    void one_common_period() {
        // Thirty of forty have 2025: three quarters, just enough. 2026 is projected.
        QVector<PeerSeries> list = rates();
        PeerComparison c = compare_peers(list, SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(series_date(c.at), QDate(2025, 1, 1));
        QCOMPARE(c.pace, SeriesPace::Yearly);
        QCOMPARE(c.rows.size(), 30);
        QCOMPARE(c.missing, (QVector<int>{30, 31, 32, 33, 34, 35, 36, 37, 38, 39}));
        // One less, and the newest year that most have is the one before.
        drop_year(list[29], 2025);
        c = compare_peers(list, SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(series_date(c.at), QDate(2024, 1, 1));
        QCOMPARE(c.rows.size(), 40);
        QVERIFY(c.missing.isEmpty());
        NEAR(c.middle, 4.049751079916, 1e-9);
        // Who already has a later figure is told.
        NEAR(c.row_of(7)->newest, 4.898700820003, 1e-9);
        QCOMPARE(series_date(c.row_of(7)->newest_x), QDate(2025, 1, 1));
        QVERIFY(std::isnan(c.row_of(30)->newest));
        // The clock cuts as the projections do.
        c = compare_peers(rates(), SeriesKind::Percent, kNoStat, series_ms(QDate(2010, 6, 1)));
        QCOMPARE(series_date(c.at), QDate(2010, 1, 1));
    }

    void ranks_and_changes() {
        const PeerComparison c = compare_peers(rates(), SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(c.in, ChangeIn::Points);
        QVERIFY(!c.by_ratio);
        QCOMPARE(c.rows.first().series, 8);
        NEAR(c.rows.first().value, 7.950446739746, 1e-9);
        QCOMPARE(c.rows.first().rank, 1);
        QCOMPARE(c.rows.last().series, 17);
        NEAR(c.rows.last().value, -1.320014560036, 1e-9);
        QCOMPARE(c.rows.last().rank, 30);
        NEAR(c.lower, 1.181673688604, 1e-9);
        NEAR(c.middle, 4.226962442207, 1e-9);
        NEAR(c.upper, 5.628635360114, 1e-9);
        const PeerRow* own = c.row_of(7);
        QVERIFY(own);
        NEAR(own->value, 4.898700820003, 1e-9);
        QCOMPARE(own->rank, 11);
        NEAR(own->change, -0.164875096893, 1e-9);
        NEAR(own->low, 4.562054372942, 1e-9); // 2016 to 2025
        NEAR(own->middle, 4.923859172296, 1e-9);
        NEAR(own->high, 5.166446477901, 1e-9);
        NEAR(own->before, 5.042594488757, 1e-9);
        QCOMPARE(own->rank_before, 10);
        QCOMPARE(own->rank_among, 11);
        QCOMPARE(own->climbed(), -1);
        QCOMPARE(c.with_both, 30);
        QVERIFY(!c.row_of(35));
    }

    void growing_apart() {
        const PeerComparison c = compare_peers(rates(), SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(c.spread_series, 30);
        QVERIFY(!c.full_range);
        QCOMPARE(series_date(c.then), QDate(2015, 1, 1));
        NEAR(c.width, 4.446961671510, 1e-9);
        NEAR(c.width_then, 3.226743314194, 1e-9);
        QCOMPARE(c.further, 27);
        QCOMPARE(c.closer, 3);
        QCOMPARE(c.apart, Apart::Wider);
        QCOMPARE(c.spread.size(), 31); // the one that began in 2005 leaves no hole: 29 of 30 are there before
        QCOMPARE(series_date(c.spread.first().x), QDate(1995, 1, 1));
        NEAR(c.spread.first().low, 2.608074519876, 1e-9);
        NEAR(c.spread.first().middle, 3.228647173243, 1e-9);
        NEAR(c.spread.first().high, 3.597374316165, 1e-9);
        NEAR(c.spread.last().high - c.spread.last().low, c.width, 1e-12);
        const QVector<PeerFact> facts = peer_facts(c, 7);
        const PeerFact* f = find(facts, Kind::Apart);
        QVERIFY(f);
        QCOMPARE(f->n, 27);
        QCOMPARE(f->m, 30);

        // The same years backwards: they come together.
        QVector<PeerSeries> list = rates();
        for (PeerSeries& s : list) {
            for (QPointF& p : s.points)
                p.rx() = year(kFrom + 2025 - series_date(p.x()).year());
        }
        const PeerComparison back = compare_peers(list, SeriesKind::Percent, kNoStat, kNoStat);
        QCOMPARE(back.apart, Apart::Narrower);
        QVERIFY(find(peer_facts(back, -1), Kind::Closer));
    }

    void levels_are_compared_by_ratio() {
        const PeerComparison c = compare_peers(levels(), SeriesKind::Level, kNoStat, kNoStat);
        QCOMPARE(series_date(c.at), QDate(2026, 1, 1));
        QCOMPARE(c.in, ChangeIn::Percent);
        QVERIFY(c.by_ratio);
        NEAR(c.rows.first().value, 148.254206670731, 1e-8);
        NEAR(c.rows.last().value, 0.055875720535, 1e-11);
        NEAR(c.row_of(7)->change, 6.051943507046, 1e-9);
        NEAR(c.width, 47.399032435523, 1e-8);
        NEAR(c.width_then, 46.897544744625, 1e-8);
        QCOMPARE(c.further, 20);
        QCOMPARE(c.closer, 20);
        // In dollars the gap has grown a lot, but no country has left the others behind.
        QCOMPARE(c.apart, Apart::Same);
        QVERIFY(find(peer_facts(c, -1), Kind::SameWidth));
        QVERIFY(!find(peer_facts(c, -1), Kind::Place)); // nobody picked

        // A zero has no ratio: percent for the others, and no verdict.
        QVector<PeerSeries> list = levels();
        for (QPointF& p : list[3].points)
            p.ry() = 0;
        const PeerComparison zero = compare_peers(list, SeriesKind::Level, kNoStat, kNoStat);
        QVERIFY(!zero.by_ratio);
        QCOMPARE(zero.in, ChangeIn::Percent);
        QVERIFY(std::isnan(zero.row_of(3)->change));
        QCOMPARE(zero.apart, Apart::Unknown);

        // Trade balances: own unit, and a growing world is no news.
        list = levels();
        for (int i = 0; i < 20; ++i) {
            for (QPointF& p : list[i].points)
                p.ry() = -p.y();
        }
        const PeerComparison balance = compare_peers(list, SeriesKind::Level, kNoStat, kNoStat);
        QCOMPARE(balance.in, ChangeIn::OwnUnit);
        QCOMPARE(balance.apart, Apart::Unknown);
        QVERIFY(find(peer_facts(balance, -1), Kind::Width));
        // An index in points has no such trouble.
        QCOMPARE(compare_peers(rates(), SeriesKind::Points, year(2026), kNoStat).apart, Apart::Wider);
    }

    void groups_stand_beside() {
        QVector<PeerSeries> list = rates();
        PeerSeries world = named(99);
        world.name = QStringLiteral("World");
        world.group = true;
        for (int y = kFrom; y <= 2025; ++y)
            world.points.append({year(y), 100}); // far above everybody
        list.prepend(world);
        PeerSeries stopped = world;
        stopped.name = QStringLiteral("Soviet Union");
        stopped.points.resize(5);
        list.append(stopped);
        const PeerComparison c = compare_peers(list, SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(c.rows.size(), 30);
        QCOMPARE(c.rows.first().value > 50, false);
        NEAR(c.middle, 4.226962442207, 1e-9);
        NEAR(c.width, 4.446961671510, 1e-9);
        QCOMPARE(c.groups.size(), 1);
        QCOMPARE(c.groups.first().series, 0);
        QCOMPARE(c.groups.first().rank, 0);
        QVERIFY(c.row_of(0));
        QVERIFY(!c.missing.contains(41)); // a group without a figure is nobody's gap
        // Groups alone are nothing to compare.
        for (PeerSeries& s : list)
            s.group = true;
        QVERIFY(!compare_peers(list, SeriesKind::Percent, kNoStat, kNoStat).usable());
    }

    void few_series() {
        const QVector<PeerSeries> all = rates();
        const QVector<PeerSeries> five = {all[0], all[1], all[2], all[4], all[7]};
        const PeerComparison c = compare_peers(five, SeriesKind::Percent, year(2026), kNoStat);
        QCOMPARE(c.rows.size(), 5);
        QVERIFY(c.full_range); // lowest to highest: a middle half of five says little
        NEAR(c.width, 4.111814232823, 1e-9);
        NEAR(c.width_then, 3.259942269977, 1e-9);
        QCOMPARE(c.apart, Apart::Unknown);
        const QVector<PeerFact> facts = peer_facts(c, 4);
        QCOMPARE(find(facts, Kind::Place)->n, 1);
        QCOMPARE(find(facts, Kind::Place)->m, 5);
        QCOMPARE(find(facts, Kind::Width)->m, 5);
        QVERIFY(!find(facts, Kind::PlaceMoved)); // one place among five
        QVERIFY(!find(facts, Kind::Climb));
        QCOMPARE(find(facts, Kind::Rise)->series, 2);
        NEAR(find(facts, Kind::Rise)->a, 0.194141311357, 1e-9);
        QCOMPARE(find(facts, Kind::Fall)->series, 4);

        QVERIFY(!compare_peers(five.mid(0, 2), SeriesKind::Percent, kNoStat, kNoStat).usable());
        QVERIFY(!compare_peers({}, SeriesKind::Percent, kNoStat, kNoStat).usable());
        QVERIFY(peer_facts(PeerComparison(), 0).isEmpty());
    }

    void who_climbed() {
        // Twelve countries in a fixed order; the last one goes to the top within five years.
        QVector<PeerSeries> list;
        for (int i = 0; i < 12; ++i) {
            PeerSeries s = named(i);
            for (int y = 2010; y <= 2025; ++y)
                s.points.append({year(y), i == 11 && y >= 2022 ? 50.0 : 20.0 - i});
            list.append(s);
        }
        // One that joined in 2023 takes no place from anybody in the comparison of ranks.
        PeerSeries late = named(12);
        for (int y = 2023; y <= 2025; ++y)
            late.points.append({year(y), 19.5});
        list.append(late);
        const PeerComparison c = compare_peers(list, SeriesKind::Percent, kNoStat, kNoStat);
        QCOMPARE(c.rows.size(), 13);
        QCOMPARE(c.with_both, 12);
        QCOMPARE(c.row_of(12)->rank_before, 0);
        QCOMPARE(c.row_of(0)->rank, 2);
        QCOMPARE(c.row_of(1)->rank, 4);       // the newcomer is third ...
        QCOMPARE(c.row_of(1)->rank_among, 3); // ... but not among those that were there
        const QVector<PeerFact> facts = peer_facts(c, 5);
        const PeerFact* f = find(facts, Kind::Climb);
        QVERIFY(f);
        QCOMPARE(f->series, 11);
        QCOMPARE(f->n, 12);
        QCOMPARE(f->k, 1);
        QCOMPARE(f->m, 12);
        QVERIFY(!find(facts, Kind::Drop)); // the others lost one place each: no news
        QCOMPARE(find(facts, Kind::PlaceMoved)->n, 6);
        QCOMPARE(find(facts, Kind::PlaceMoved)->k, 7);
        QVERIFY(!find(peer_facts(c, 11), Kind::Climb)); // the picked one has a line of its own
        QVERIFY(!find(facts, Kind::Rise));              // nobody moved in the last year
    }

    void equal_values_share_a_rank() {
        QVector<PeerSeries> list;
        const double v[] = {5, 7, 7, 3, 7, 1};
        for (int i = 0; i < 6; ++i) {
            PeerSeries s = named(i);
            s.points = {{year(2024), v[i]}};
            list.append(s);
        }
        const PeerComparison c = compare_peers(list, SeriesKind::Percent, kNoStat, kNoStat);
        QCOMPARE(c.row_of(1)->rank, 1);
        QCOMPARE(c.row_of(2)->rank, 1);
        QCOMPARE(c.row_of(4)->rank, 1);
        QCOMPARE(c.row_of(0)->rank, 4);
        QCOMPARE(c.row_of(5)->rank, 6);
        // One period alone: no change, no range of its own, no spread through time.
        QVERIFY(std::isnan(c.row_of(0)->change));
        QVERIFY(std::isnan(c.row_of(0)->low));
        QVERIFY(c.spread.isEmpty());
        QCOMPARE(c.pace, SeriesPace::Unknown);
        QCOMPARE(peer_facts(c, 0).size(), 1);
    }

    void days_count_as_their_month() {
        QVector<PeerSeries> list;
        for (int i = 0; i < 3; ++i) {
            PeerSeries s = named(i);
            for (QDate d(2015, 1, 1); d <= QDate(2026, 12, 20 + i); d = d.addDays(1))
                s.points.append({series_ms(d), i + d.month() / 100.0 + d.day() / 10000.0});
            list.append(s);
        }
        const PeerComparison c = compare_peers(list, SeriesKind::Percent, kNoStat, kNoStat);
        QCOMPARE(c.pace, SeriesPace::Daily);
        QCOMPARE(series_date(c.at), QDate(2026, 12, 1));
        NEAR(c.row_of(0)->value, 0.1220, 1e-12); // each its last day so far
        NEAR(c.row_of(2)->value, 2.1222, 1e-12);
        NEAR(c.row_of(0)->change, 0.1220 - 0.1231, 1e-12);
        QCOMPARE(c.spread.size(), 144);
    }

    void chance() {
        NEAR(sign_test(31, 45), 0.016094360031, 1e-12);
        NEAR(sign_test(14, 45), 0.016094360031, 1e-12);
        NEAR(sign_test(22, 45), 1, 1e-12);
        NEAR(sign_test(5, 5), 0.0625, 1e-15);
        NEAR(sign_test(0, 9), 0.00390625, 1e-15);
        NEAR(sign_test(120, 200), 0.005685155997, 1e-12);
        QVERIFY(std::isnan(sign_test(0, 0)));
        QVERIFY(std::isnan(sign_test(600, 1200)));
    }
};

QTEST_APPLESS_MAIN(TstPeerComparison)
#include "tst_peer_comparison.moc"
