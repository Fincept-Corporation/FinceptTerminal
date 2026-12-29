// FlowEvidence: a tape that repeats itself, market orders put together again, a signal whose record
// was counted by hand, and the cases where the honest answer is "not known yet".

#include "services/analytics/FlowEvidence.h"

#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace fincept::services::analytics;
using namespace fincept::services::analytics::flow;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

// Mid 100, spread 0.2 = 20 bps.
micro::Book small_book() {
    return micro::clean_book({{99.9, 1}, {99.8, 2}, {99.0, 10}}, {{100.1, 1}, {100.2, 2}, {101.0, 10}});
}

// Buys and sells of `share` bought volume while the price goes from 100 to `last` in a line.
micro::FlowSummary flow_of(int prints, double share, double last) {
    QVector<micro::Print> t;
    for (int i = 0; i < prints; ++i) {
        const double price = 100 + (last - 100) * i / std::max(1, prints - 1);
        t.append({1'000 + i * 1'000, price, share, true});
        t.append({1'000 + i * 1'000, price, 1 - share, false});
    }
    return micro::flow_summary(t);
}

bool has(const QVector<FlowFact>& facts, FlowFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const FlowFact& f) { return f.kind == kind; });
}

FlowFact fact(const QVector<FlowFact>& facts, FlowFact::Kind kind) {
    for (const FlowFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return {};
}

} // namespace

class TstFlowEvidence : public QObject {
    Q_OBJECT
  private slots:
    void every_print_once() {
        PrintTape t;
        QVERIFY(t.add({1'000, 100, 1, true}, "a"));
        QVERIFY(!t.add({1'000, 100, 1, true}, "a"));  // streamed again
        QVERIFY(t.add({1'000, 100, 1, true}, "b"));   // a second order of the same size
        QVERIFY(!t.add({1'000, 100, 1, true}));       // without an id it can only be one of them
        QVERIFY(t.add({1'000, 100, 1, false}));       // the other side
        QVERIFY(!t.add({1'000, 100, 1, false}, "c")); // now with its id
        QVERIFY(!t.add({0, 100, 1, true}, "d"));
        QVERIFY(!t.add({1'000, qQNaN(), 1, true}, "e"));
        QVERIFY(!t.add({1'000, -5, 1, true}, "f"));
        QVERIFY(!t.add({1'000, 100, 0, true}, "g"));
        QCOMPARE(t.prints().size(), 3);
        t.clear();
        QVERIFY(t.prints().isEmpty());
        QVERIFY(t.add({1'000, 100, 1, true}, "a"));
    }

    void the_newest_prints_stay() {
        PrintTape t(20);
        for (int i = 1; i <= 100; ++i)
            QVERIFY(t.add({i, 100, 1, true}, QString::number(i)));
        QVERIFY(t.prints().size() <= 20);
        QVERIFY(t.prints().size() >= 18);
        QCOMPARE(t.prints().last().ms, 100);
        QVERIFY(!t.add({100, 100, 1, true}, "100"));
        PrintTape one(1);
        QVERIFY(one.add({1, 1, 1, true}));
        QVERIFY(one.add({2, 1, 1, true}));
        QCOMPARE(one.prints().size(), 1);
    }

    void one_order_takes_several_levels() {
        const QVector<micro::Print> t{{62'000, 103, 0.1, false}, {1'000, 100, 1, true}, {1'000, 101, 2, true},
                                      {1'000, 100, 1, false},    {2'000, 102, 1, true}, {61'000, 104, 0.1, true}};
        const auto s = largest_sweeps(t, 3);
        QCOMPARE(s.size(), 3);
        QVERIFY(s[0].buy);
        QCOMPARE(s[0].prints, 2);
        NEAR(s[0].amount, 3, 1e-12);
        NEAR(s[0].value, 302, 1e-9);
        NEAR(s[0].average, 302.0 / 3, 1e-12);
        NEAR(s[0].after_bps, 331.125827814569, 1e-6); // 104 a minute later
        NEAR(s[1].value, 102, 1e-12);
        NEAR(s[1].after_bps, 98.03921568627416, 1e-6);
        QVERIFY(!s[2].buy);
        NEAR(s[2].after_bps, -400, 1e-6); // sold at 100, then 104
        const auto all = largest_sweeps(t, 50);
        QCOMPARE(all.size(), 5);
        QVERIFY(std::isnan(all.last().after_bps)); // its minute is not over
        QVERIFY(largest_sweeps({}, 5).isEmpty());
        QVERIFY(largest_sweeps(t, 0).isEmpty());
    }

    void buckets_fit_the_stretch() {
        QCOMPARE(bucket_for(0), 1'000);
        QCOMPARE(bucket_for(120'000), 1'000);
        QCOMPARE(bucket_for(120'001), 2'000);
        QCOMPARE(bucket_for(20 * 60'000), 10'000);
        QCOMPARE(bucket_for(24 * 3'600'000), 900'000);
        QCOMPARE(bucket_for(365LL * 86'400'000), 14'400'000);
    }

    void the_answer_of_the_price() {
        // Price path of +0.8 bps per unit plus a known disturbance; figures from a separate script.
        const QVector<double> delta{3, -2, 5, 1, -4, 2, -1, 6, -3, 0.5};
        const QVector<double> price{100.0,
                                    100.027,
                                    100.00899514000001,
                                    100.04999882800742,
                                    100.05400082796054,
                                    100.02398462771215,
                                    100.03998846525258,
                                    100.03448626588698,
                                    100.08150247443194,
                                    100.05448046876384,
                                    100.05998346518962};
        QVector<micro::FlowBar> bars;
        bars.append({0, 0, 0, price[0], 1});
        for (int i = 0; i < 10; ++i)
            bars.append({(i + 1) * 1'000, std::max(0.0, delta[i]), std::max(0.0, -delta[i]), price[i + 1], 2});
        const Response r = price_response(bars);
        QCOMPARE(r.n, 10);
        NEAR(r.bps_per_unit, 0.8072772898368501, 1e-8);
        NEAR(r.r2, 0.9920586146402682, 1e-8);
        NEAR(r.t, 31.61298639320618, 1e-5);
        NEAR(r.typical_bps, 8.527406796128533, 1e-8);
        QVERIFY(!r.clear());                      // ten buckets prove nothing, however well they fit
        bars.insert(1, {500, 0, 0, price[0], 0}); // a bucket without a print changes nothing
        NEAR(price_response(bars).r2, r.r2, 1e-12);
        QCOMPARE(price_response({}).n, 0);
        QVERIFY(std::isnan(price_response({{0, 1, 0, 100, 1}}).bps_per_unit));
        // A price that never moves: no typical move to compare with, and no answer.
        const Response flat =
            price_response({{0, 1, 0, 100, 1}, {1, 2, 0, 100, 1}, {2, 3, 0, 100, 1}, {3, 1, 0, 100, 1}});
        NEAR(flat.typical_bps, 0, 0);
        QVERIFY(!flat.clear());
    }

    void push_and_answer() {
        QCOMPARE(read_push(flow_of(60, 0.7, 101), 40), Push::BuyersMove);      // +100 bps against 20 needed
        QCOMPARE(read_push(flow_of(60, 0.7, 101), 400), Push::BuyersAbsorbed); // +100 of a usual 400
        QCOMPARE(read_push(flow_of(60, 0.7, 99), 40), Push::BuyersAbsorbed);
        QCOMPARE(read_push(flow_of(60, 0.3, 99), 40), Push::SellersMove);
        QCOMPARE(read_push(flow_of(60, 0.3, 101), 40), Push::SellersAbsorbed);
        QCOMPARE(read_push(flow_of(60, 0.3, 100), kNoFlow), Push::SellersAbsorbed); // it did not move at all
        QCOMPARE(read_push(flow_of(60, 0.5, 101), 40), Push::Balanced);
        QCOMPARE(read_push(flow_of(10, 0.9, 101), 40), Push::TooFew);
        QCOMPARE(read_push({}, kNoFlow), Push::TooFew);
    }

    void the_books_signal() {
        const micro::Book b = micro::clean_book({{99, 1}, {98, 2}, {97, 3}, {96, 500}}, {{101, 1}, {102, 1}, {103, 1}});
        NEAR(top_imbalance(b), 1.0 / 3, 1e-12); // the fourth level does not count
        NEAR(top_imbalance(b, 1), 0, 1e-12);
        QVERIFY(std::isnan(top_imbalance({})));

        QVector<Look> looks;
        for (int i = 0; i < 62; ++i)
            looks.append({i * 1'000, 100, 0});
        looks[10].imbalance = 0.30; // not above the threshold
        looks[11].imbalance = 0.31;
        looks[12].imbalance = -0.31;
        looks[60] = {60'000, 100.2, 0.9};  // +0.2 % since look 0
        looks[61] = {61'000, 100.05, 0.9}; // +0.05 %: not enough for a strong one
        const auto s = book_signals(looks, {});
        QCOMPARE(s[10], 0);
        QCOMPARE(s[11], 1);
        QCOMPARE(s[12], -1);
        QCOMPARE(s[60], 2);
        QCOMPARE(s[61], 1);
        QVERIFY(book_signals({}, {}).isEmpty());
        looks[5].imbalance = kNoFlow;
        QCOMPARE(book_signals(looks, {})[5], 0);
    }

    void the_record_of_the_signal() {
        // The mid rises every second. Every tenth look says buy, the ones in between say sell.
        QVector<Look> looks;
        for (int i = 0; i < 100; ++i)
            looks.append({1'000'000 + i * 1'000, 100 + 0.01 * i, i % 10 == 0 ? 0.5 : i % 10 == 5 ? -0.5 : 0.0});
        const auto r = score_signals(looks, {}, false, {10, 200});
        QCOMPARE(r.size(), 2);
        const SignalScore& s = r[0];
        QCOMPARE(s.given, 18); // looks 0, 5, … 85: later ones have no outcome yet
        QCOMPARE(s.right, 9);
        QCOMPARE(s.separate, 9);
        NEAR(s.hit(), 0.5, 1e-12);
        NEAR(s.base, 0.5, 1e-12); // as many buys as sells in a market that only rises
        NEAR(s.low, 0.17333333333333334, 1e-12);
        NEAR(s.high, 0.8266666666666667, 1e-12);
        NEAR(s.move_bps, 0.0024789340189210504, 1e-9);
        QVERIFY(!s.enough());
        QCOMPARE(r[1].given, 0); // the session is shorter than the horizon
        QVERIFY(std::isnan(r[1].hit()));
        QVERIFY(score_signals(looks, {}, true, {10})[0].given < 18); // only those after +0.1 % in a minute
        QCOMPARE(score_signals({}, {}, false, {10})[0].given, 0);
    }

    void a_pause_gives_no_outcome() {
        QVector<Look> looks;
        for (int i = 0; i < 30; ++i)
            looks.append({i * 1'000 + 1, 100.0 + i, 0.9});
        for (int i = 0; i < 30; ++i) // the tab slept for a minute
            looks.append({89'000 + i * 1'000 + 1, 50.0 - i, 0.9});
        const SignalScore s = score_signals(looks, {}, false, {10})[0];
        QCOMPARE(s.given, 40); // the last ten before the pause are not judged by the price after it
        QCOMPARE(s.right, 20);
    }

    void a_signal_that_knows() {
        // Zigzag of 20 s up, 20 s down; the signal says what comes next.
        QVector<Look> looks;
        double mid = 100;
        for (int i = 0; i < 1'200; ++i) {
            const bool up = (i / 20) % 2 == 0;
            looks.append({1 + i * 1'000, mid, up ? 0.6 : -0.6});
            mid += up ? 0.01 : -0.01;
        }
        const auto r = score_signals(looks, {}, false, {10, 30});
        QVERIFY(r[0].better());
        QVERIFY(r[0].hit() > 0.7);
        NEAR(r[0].base, 0.5, 0.03);
        for (Look& l : looks)
            l.imbalance = -l.imbalance;
        QVERIFY(score_signals(looks, {}, false, {10})[0].worse());
        // The same mid without movement: nothing is ever right, and nothing better than that either.
        for (Look& l : looks)
            l.mid = 100;
        const SignalScore flat = score_signals(looks, {}, false, {10})[0];
        NEAR(flat.hit(), 0, 0);
        NEAR(flat.base, 0, 0);
        QVERIFY(!flat.better());
        QVERIFY(!flat.worse());
    }

    void from_which_size_the_book_is_dearer() {
        const micro::Book b = small_book();
        NEAR(value_at_cost(b, true, 15), 200.3, 1e-6); // 1 at 100.1 and 1 at 100.2
        NEAR(value_at_cost(b, false, 15), 199.7, 1e-6);
        NEAR(value_at_cost(b, true, 10), 0, 1e-6);       // the first unit costs that much
        QVERIFY(std::isnan(value_at_cost(b, true, 81))); // all of it costs 80.8
        QVERIFY(std::isnan(value_at_cost({}, true, 10)));
        QVERIFY(std::isnan(value_at_cost(b, true, kNoFlow)));
    }

    void the_ladder() {
        const QVector<double> rungs{0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 1'000'000};
        const QVector<double> steps{-3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 18};
        for (int i = 0; i < rungs.size(); ++i) {
            NEAR(ladder_position(rungs[i]), steps[i], 1e-9);
            NEAR(ladder_value(steps[i]) / rungs[i], 1, 1e-9);
        }
        NEAR(ladder_position(std::sqrt(2.0)), 0.5, 1e-12);
        for (double v = 0.0007; v < 1e12; v *= 1.37)
            NEAR(ladder_value(ladder_position(v)) / v, 1, 1e-9);
        QVERIFY(std::isnan(ladder_position(0)));
        QVERIFY(std::isnan(ladder_position(-3)));
        QVERIFY(std::isnan(ladder_value(kNoFlow)));
    }

    void what_is_worth_saying() {
        using Kind = FlowFact::Kind;
        QVERIFY(flow_facts({}).isEmpty());

        FlowReading r;
        r.flow = flow_of(100, 0.7, 99.5);
        r.response.typical_bps = 30;
        auto f = flow_facts(r);
        QCOMPARE(f.first().kind, Kind::PushAbsorbed);
        QCOMPARE(f.first().n, 1);
        NEAR(f.first().a, -0.5, 1e-9);
        r.flow = flow_of(100, 0.2, 99.5);
        f = flow_facts(r);
        QCOMPARE(f.first().kind, Kind::PushWorks);
        QCOMPARE(f.first().n, -1);
        QVERIFY(!has(f, Kind::NoPush));

        // The largest prints sell while the volume as a whole was bought.
        r.flow.buy = 60;
        r.flow.sell = 40;
        r.flow.large_buy = 5;
        r.flow.large_sell = 15;
        r.flow.large_from = 2;
        const FlowFact large = fact(flow_facts(r), Kind::LargeAgainst);
        QCOMPARE(large.n, -1);
        NEAR(large.a, 0.75, 1e-12);
        r.flow.sell = 80; // now both sell: the first line says it already
        QVERIFY(!has(flow_facts(r), Kind::LargeAgainst));

        r.response = {80, 0.4, 0.3, 5, 30};
        QVERIFY(has(flow_facts(r), Kind::FlowDrives));
        r.response = {80, 0.01, 0.01, 0.9, 30};
        QVERIFY(has(flow_facts(r), Kind::FlowIrrelevant));
        r.response.n = 40; // too short to say that it does not matter
        QVERIFY(!has(flow_facts(r), Kind::FlowIrrelevant));

        r.cost = {10'000, 1.0, 3.0};
        const FlowFact thin = fact(flow_facts(r), Kind::ThinSide);
        QCOMPARE(thin.n, -1);
        NEAR(thin.a, 3, 1e-12);
        r.cost.sell_bps = 1.5;
        QVERIFY(!has(flow_facts(r), Kind::ThinSide));
        r.cost.sell_bps = kNoFlow;
        QVERIFY(!has(flow_facts(r), Kind::ThinSide));

        r.beats_fee = 50'000;
        const double before = fact(flow_facts(r), Kind::BookBeatsFee).weight;
        r.cost.value = 60'000;
        QVERIFY(fact(flow_facts(r), Kind::BookBeatsFee).weight > before);

        r.value_low = 98;
        r.value_high = 99;
        r.last = 98.5;
        QVERIFY(!has(flow_facts(r), Kind::OutsideValue));
        r.last = 97;
        QCOMPARE(fact(flow_facts(r), Kind::OutsideValue).n, -1);

        r.funding_day = 0.03;
        QVERIFY(!has(flow_facts(r), Kind::FundingHeavy));
        r.funding_day = -0.09;
        QCOMPARE(fact(flow_facts(r), Kind::FundingHeavy).n, -1);
        NEAR(fact(flow_facts(r), Kind::FundingHeavy).a, 0.09, 1e-12);
        const auto sorted = flow_facts(r);
        QVERIFY(std::is_sorted(sorted.cbegin(), sorted.cend(),
                               [](const FlowFact& a, const FlowFact& b) { return a.weight > b.weight; }));
    }

    void one_verdict_on_the_signal() {
        using Kind = FlowFact::Kind;
        const auto score = [](int horizon, int right, int separate) {
            SignalScore s;
            s.horizon_s = horizon;
            s.given = 100;
            s.right = right;
            s.separate = separate;
            s.base = 0.5;
            s.low = 0.4;
            s.high = 0.6;
            return s;
        };
        FlowReading r;
        r.scores = {score(10, 70, 90), score(30, 52, 40), score(60, 55, 25)};
        auto f = flow_facts(r);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::SignalNoBetter); // one of three is what luck gives now and then
        QCOMPARE(f.first().n, 0);
        r.scores[2].right = 71;
        f = flow_facts(r);
        QCOMPARE(f.first().kind, Kind::SignalBetter);
        QCOMPARE(f.first().n, 2);
        r.scores[2].separate = 10; // not enough of them
        QCOMPARE(flow_facts(r).first().kind, Kind::SignalNoBetter);
        r.scores = {score(10, 20, 90), score(30, 25, 40)};
        QCOMPARE(flow_facts(r).first().kind, Kind::SignalWorse);
        r.scores = {score(10, 20, 5)};
        QVERIFY(flow_facts(r).isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstFlowEvidence)
#include "tst_flow_evidence.moc"
