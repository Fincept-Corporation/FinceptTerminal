// MarketMicro: a small book and tape worked out by hand, and the cases where the honest answer is
// "not known": a crossed book, a size the visible levels do not hold, a tape without a clock.

#include "services/analytics/MarketMicro.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics::micro;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {
// Mid 100, spread 0.2 = 20 bps.
Book small_book() {
    return clean_book({{99.9, 1}, {99.8, 2}, {99.0, 10}}, {{100.1, 1}, {100.2, 2}, {101.0, 10}});
}
} // namespace

class TstMarketMicro : public QObject {
    Q_OBJECT
  private slots:
    void book_is_sorted_and_checked() {
        const Book b = clean_book({{99, 1}, {100, 2}, {98, 0}, {qQNaN(), 1}}, {{102, 1}, {101, 3}});
        QCOMPARE(b.bids.size(), 2);
        NEAR(b.bids.first().first, 100, 0);
        NEAR(b.asks.first().first, 101, 0);
        QVERIFY(!clean_book({{101, 1}}, {{100, 1}}).two_sided()); // crossed
        QVERIFY(!clean_book({{100, 1}}, {{100, 1}}).two_sided()); // locked
        QVERIFY(std::isnan(mid_price(clean_book({{99, 1}}, {}))));
    }

    void prices_at_the_touch() {
        const Book b = small_book();
        NEAR(mid_price(b), 100, 1e-12);
        NEAR(spread_bps(b), 20, 1e-9);
        NEAR(micro_price(b), 100, 1e-12);
        // Three times the size on the bid: the price leans to the ask.
        NEAR(micro_price(clean_book({{99, 3}}, {{101, 1}})), 100.5, 1e-12);
    }

    void an_order_walks_the_levels() {
        const Book b = small_book();
        const Fill f = walk_amount(b, true, 2);
        QVERIFY(f.complete);
        NEAR(f.average, (100.1 + 100.2) / 2, 1e-12);
        NEAR(f.worst, 100.2, 0);
        NEAR(f.cost_bps, 15, 1e-9);
        const Fill s = walk_amount(b, false, 1);
        NEAR(s.cost_bps, 10, 1e-9); // half the spread
        const Fill v = walk_value(b, true, 100.1);
        QVERIFY(v.complete);
        NEAR(v.filled, 1, 1e-12);
        const Fill big = walk_amount(b, true, 100);
        QVERIFY(!big.complete);
        NEAR(big.filled, 13, 1e-12);
        QVERIFY(!walk_amount(b, true, 0).complete);
        QVERIFY(!walk_amount(Book(), true, 1).complete);
    }

    void the_cost_of_size() {
        const Book b = small_book();
        const auto c = cost_curve(b, {50, 1'000, 5'000});
        QCOMPARE(c.size(), 3);
        NEAR(c[0].buy, 10, 1e-9);
        QVERIFY(c[1].buy > c[0].buy);
        QVERIFY(std::isnan(c[2].buy));        // 5,000 is more than is on screen
        const auto sizes = order_sizes(b, 4); // asks hold 1,310.5, bids 1,289.5
        QCOMPARE(sizes, (QVector<double>{100, 200, 500, 1'000}));
        QVERIFY(order_sizes(Book()).isEmpty());
    }

    void depth_near_the_price() {
        const auto d = depth_bands(small_book(), {10, 20, 100, 500});
        QCOMPARE(d.size(), 4);
        NEAR(d[0].bid, 99.9, 1e-9);
        NEAR(d[0].imbalance(), (99.9 - 100.1) / 200.0, 1e-12);
        NEAR(d[1].ask, 100.1 + 200.4, 1e-9);
        NEAR(d[2].bid, 99.9 + 199.6 + 990, 1e-9);
        QVERIFY(std::isnan(d[3].bid)); // the visible book ends at 100 bps
        QVERIFY(depth_bands(Book(), {10}).isEmpty());
    }

    void walls_stand_out() {
        Levels bids;
        Levels asks;
        for (int i = 0; i < 12; ++i) {
            bids.append({99.0 - i, i == 4 ? 80.0 : 10.0});
            asks.append({101.0 + i, 10.0});
        }
        const auto w = find_walls(clean_book(bids, asks));
        QCOMPARE(w.size(), 1);
        QVERIFY(w[0].bid);
        NEAR(w[0].price, 95, 0);
        NEAR(w[0].times, 8, 1e-12);
        NEAR(w[0].distance, 500, 1e-9);
        QVERIFY(find_walls(small_book()).isEmpty()); // three levels say nothing
    }

    void the_tape_in_buckets() {
        const QVector<Print> t{
            {12'500, 101, 2, false}, {10'100, 100, 1, true}, {10'900, 100.5, 3, true}, {0, 1, 1, true}};
        const auto b = flow_bars(t, 1'000);
        QCOMPARE(b.size(), 3);
        QCOMPARE(b[0].from_ms, 10'000);
        NEAR(b[0].delta(), 4, 1e-12);
        NEAR(b[0].last, 100.5, 0);
        QCOMPARE(b[1].prints, 0);
        NEAR(b[1].last, 100.5, 0); // nothing traded: the price stands
        NEAR(b[2].delta(), -2, 1e-12);
        QVERIFY(flow_bars({}, 1'000).isEmpty());
        QVERIFY(flow_bars({{1'000, 1, 1, true}, {4'000'000'000'000, 1, 1, true}}, 1).size() <= 20'000);
    }

    void who_pushes() {
        QVector<Print> t;
        for (int i = 0; i < 60; ++i)
            t.append({1'000 + i * 100, 100.0 - i * 0.01, i == 30 ? 50.0 : 1.0, i % 3 != 0});
        const FlowSummary s = flow_summary(t);
        QCOMPARE(s.prints, 60);
        NEAR(s.buy + s.sell, 109, 1e-9);
        QVERIFY(s.buy_share() < 0.45); // the one print of 50 was a sale
        QCOMPARE(s.span_ms, 5'900);
        NEAR(s.large_from, 1, 1e-9);
        QVERIFY(!s.absorbed()); // sellers pushed and the price fell
        for (Print& p : t)
            p.buy = true;
        QVERIFY(flow_summary(t).absorbed()); // all bought at the market, and it still fell
        QVERIFY(!flow_summary(t.mid(0, 20)).absorbed());
        QCOMPARE(flow_summary({}).prints, 0);
    }

    void volume_by_price() {
        QVector<ProfileBar> bars;
        for (int i = 0; i < 10; ++i)
            bars.append({100, 110, 100, 105, 100}); // 100 … 110, evenly
        for (int i = 0; i < 10; ++i)
            bars.append({107, 107, 106, 106, 300}); // most of it between 106 and 107, closing down
        const VolumeProfile p = volume_profile(bars, 10);
        QCOMPARE(p.bins.size(), 10);
        NEAR(p.total, 4'000, 1e-9);
        double sum = 0;
        for (const ProfileBin& b : p.bins)
            sum += b.volume();
        NEAR(sum, p.total, 1e-6); // nothing is lost between bins
        QVERIFY(p.busiest_price() > 106 && p.busiest_price() < 107.0001);
        NEAR(p.bins[p.busiest].up, 100, 1e-6);
        QVERIFY(p.value_low() <= 106 && p.value_high() >= 107);
        double inside = 0;
        for (int i = p.value_first; i <= p.value_last; ++i)
            inside += p.bins[i].volume();
        QVERIFY(inside >= 0.7 * p.total - 1e-6);
        QVERIFY(volume_profile(bars.mid(0, 9)).bins.isEmpty());
        QVERIFY(volume_profile(QVector<ProfileBar>(20, {5, 5, 5, 5, 1})).bins.isEmpty()); // one price only
    }
};

QTEST_APPLESS_MAIN(TstMarketMicro)
#include "tst_market_micro.moc"
