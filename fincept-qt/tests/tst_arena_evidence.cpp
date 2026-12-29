// ArenaEvidence: two coins held for three rounds by hand, a model against them worked out in a
// separate script, and the cases where nothing may be claimed yet.

#include "services/alpha_arena/ArenaEvidence.h"

#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace fincept::arena;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr qint64 kHour = 3'600'000;

RoundMarket market(int seq, double a, double b, double fa = 0, double fb = 0) {
    RoundMarket r;
    r.seq = seq;
    r.ts = 1'000'000'000'000 + seq * kHour;
    if (a > 0)
        r.mid.insert("A", a);
    if (b > 0)
        r.mid.insert("B", b);
    r.funding = {{"A", fa}, {"B", fb}};
    return r;
}

// Thirty rounds: holding moves in a zigzag, the model takes half of it and adds something of its own.
void thirty(HoldingCurve* hold, ArenaTrack* model) {
    double h = 0;
    double m = 0;
    for (int i = 0; i < 30; ++i) {
        const double dh = ((i * 7) % 11 - 5) * 0.1;
        h += dh;
        m += 0.5 * dh + ((i * 5) % 7 - 3) * 0.05 + 0.03;
        hold->seq.append(i + 1);
        hold->ts.append(i * kHour);
        hold->equity.append(1'000 * (1 + h / 100));
        model->seq.append(i + 1);
        model->equity.append(1'000 * (1 + m / 100));
    }
    hold->coins = QStringList{"A"};
}

AgainstHolding model(const QString& name, double lead, double luck, double fees = 0) {
    AgainstHolding a;
    a.name = name;
    a.rounds = 100;
    a.lead = lead;
    a.luck = luck;
    a.fees = fees;
    a.turnover = fees * 20;
    return a;
}

bool has(const QVector<ArenaFact>& facts, ArenaFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const ArenaFact& f) { return f.kind == kind; });
}

} // namespace

class TstArenaEvidence : public QObject {
    Q_OBJECT
  private slots:
    void a_stored_round() {
        const RoundMarket r =
            round_market(7, 5, R"({"BTC":{"mid":94126.5,"funding":0.0000125,"oi":1,"chg":2},"ETH":{"mid":0},"SOL":3})");
        QCOMPARE(r.seq, 7);
        QCOMPARE(r.mid.size(), 1);
        NEAR(r.mid.value("BTC"), 94126.5, 0);
        NEAR(r.funding.value("BTC"), 0.0000125, 0);
        QVERIFY(round_market(1, 1, R"({"error":"timeout"})").mid.isEmpty());
        QVERIFY(round_market(1, 1, "").mid.isEmpty());
        QVERIFY(round_market(1, 1, "not json").mid.isEmpty());
    }

    void holding_two_coins() {
        const QVector<RoundMarket> r{market(1, 100, 50), market(2, 110, 50, 0.0001, -0.0002),
                                     market(3, 110, 55, 0.0002, 0)};
        const HoldingCurve h = holding_curve(r, {"A", "B"}, 1'000, {0.001, 0.0005}, 2 * kHour);
        QCOMPARE(h.seq, QVector<int>({1, 2, 3}));
        NEAR(h.entry_cost, 1.4982518730644188, 1e-9);
        NEAR(h.equity[0], 998.5017481269356, 1e-9);
        NEAR(h.equity[1], 1048.4717681119482, 1e-9);
        NEAR(h.equity[2], 1098.2870203260009, 1e-9);
        NEAR(h.funding, 0.06490261362825081, 1e-12);
    }

    void rounds_with_holes() {
        // The purchase waits for a price of both; a missing price later keeps the last one.
        const QVector<RoundMarket> r{market(1, 100, 0), market(2, 100, 50), market(3, 0, 60), market(4, 120, 60)};
        const HoldingCurve h = holding_curve(r, {"A", "B"}, 1'000, {}, 2 * kHour);
        QCOMPARE(h.seq, QVector<int>({2, 3, 4}));
        NEAR(h.equity[0], 1'000, 1e-9);
        NEAR(h.equity[1], 1'100, 1e-9);
        NEAR(h.equity[2], 1'200, 1e-9);
        QVERIFY(holding_curve({market(1, 100, 0)}, {"A", "B"}, 1'000, {}, kHour).coins.isEmpty());
        QVERIFY(holding_curve({}, {"A"}, 1'000, {}, kHour).equity.isEmpty());
        QVERIFY(holding_curve(r, {}, 1'000, {}, kHour).equity.isEmpty());
        QVERIFY(holding_curve(r, {"A"}, 0, {}, kHour).equity.isEmpty());
        QVERIFY(holding_curve(r, {"C"}, 1'000, {}, kHour).equity.isEmpty());
    }

    void a_pause_costs_no_funding() {
        QVector<RoundMarket> r{market(1, 100, 50), market(2, 100, 50, 0.01, 0.01)};
        NEAR(holding_curve(r, {"A", "B"}, 1'000, {}, kHour).funding, 10, 1e-9);
        r[1].ts += 10 * kHour; // stopped in between: the models paid nothing either
        NEAR(holding_curve(r, {"A", "B"}, 1'000, {}, kHour).funding, 0, 0);
    }

    void a_model_against_it() {
        HoldingCurve hold;
        ArenaTrack t;
        thirty(&hold, &t);
        t.fees = 12;
        t.traded = 25'000;
        const AgainstHolding a = against_holding(t, hold, 1'000);
        QCOMPARE(a.rounds, 30);
        NEAR(a.result, 0.95, 1e-9);
        NEAR(a.holding, 0.2, 1e-9);
        NEAR(a.lead, 0.75, 1e-9);
        NEAR(a.error, 1.1379427899079324, 1e-7);
        NEAR(a.luck, 1 - 0.7399028654581912, 1e-7);
        NEAR(a.beta, 0.4408731899956119, 1e-7);
        NEAR(a.r2, 0.6618243909206702, 1e-7);
        NEAR(a.fees, 1.2, 1e-12);
        NEAR(a.turnover, 25, 1e-12);
        QCOMPARE(a.lead_curve.size(), 30);
        NEAR(a.lead_curve.last(), 0.75, 1e-9);
        QVERIFY(std::isfinite(a.sharpe));
        QVERIFY(a.sharpe_error > 0);
    }

    void too_short_or_not_matching() {
        HoldingCurve hold;
        ArenaTrack t;
        thirty(&hold, &t);
        ArenaTrack few = t;
        few.seq.resize(10);
        few.equity.resize(10);
        const AgainstHolding a = against_holding(few, hold, 1'000);
        QCOMPARE(a.rounds, 10);
        QVERIFY(std::isfinite(a.lead));
        QVERIFY(std::isnan(a.error));
        QVERIFY(std::isnan(a.luck));
        QVERIFY(std::isnan(a.beta));
        for (int& s : few.seq)
            s += 100; // no round in common
        QCOMPARE(against_holding(few, hold, 1'000).rounds, 0);
        QVERIFY(std::isnan(against_holding(few, hold, 1'000).lead));
        QCOMPARE(against_holding({}, hold, 1'000).rounds, 0);
        QVERIFY(std::isnan(against_holding(t, hold, 0).lead));
        // A model that never trades: its lead is what the coins lost.
        ArenaTrack idle = t;
        idle.equity.fill(1'000);
        NEAR(against_holding(idle, hold, 1'000).lead, -0.2, 1e-9);
        NEAR(against_holding(idle, hold, 1'000).beta, 0, 1e-12);
    }

    void long_records_are_joined() {
        // 6,000 rounds: the lead is the same whether counted round by round or in stretches.
        HoldingCurve hold;
        ArenaTrack t;
        for (int i = 0; i < 6'000; ++i) {
            hold.seq.append(i);
            hold.ts.append(i * kHour);
            hold.equity.append(1'000 + ((i * 7) % 11) * 0.1);
            t.seq.append(i);
            t.equity.append(1'000 + i * 0.01 + ((i * 5) % 7) * 0.1);
        }
        const AgainstHolding a = against_holding(t, hold, 1'000);
        NEAR(a.lead, (t.equity.last() - hold.equity.last()) / 10, 1e-9);
        QVERIFY(a.luck < 0.01);
        QVERIFY(a.error < 0.5); // the ripple of both series, 0.053 % per stretch, times √60 = 0.41
    }

    void what_is_worth_saying() {
        using Kind = ArenaFact::Kind;
        QVERIFY(arena_facts({}).isEmpty());
        QVERIFY(arena_facts({AgainstHolding{}}).isEmpty());
        NEAR(luck_limit(1), 0.05, 1e-12);
        NEAR(luck_limit(5), 0.01, 1e-12);

        auto f = arena_facts({model("a", 1, 0.04), model("b", -2, 0.7), model("c", 0.5, 0.4)});
        QCOMPARE(f.first().kind, Kind::Ahead);
        QCOMPARE(f.first().n, 2);
        QCOMPARE(f.first().m, 3);
        QVERIFY(has(f, Kind::NoneBeyond)); // 4 in 100 is not enough for the best of three
        QVERIFY(!has(f, Kind::BeyondLuck));
        QVERIFY(has(arena_facts({model("a", 1, 0.04)}), Kind::BeyondLuck));
        QVERIFY(has(arena_facts({model("a", 1, 0.3), model("b", -4, 0.999)}), Kind::WorseForSure));

        AgainstHolding young = model("a", 1, kArenaUnknown);
        young.rounds = 6;
        f = arena_facts({young});
        QVERIFY(has(f, Kind::TooEarly));
        QVERIFY(!has(f, Kind::NoneBeyond));

        AgainstHolding busy = model("busy", -3, 0.8, 4);
        busy.beta = 1.4;
        busy.r2 = 0.8;
        f = arena_facts({busy, model("calm", 1, 0.4, 0.1)});
        QVERIFY(has(f, Kind::FeesHeavy));
        QVERIFY(has(f, Kind::MostlyMarket));
        QVERIFY(!has(arena_facts({model("calm", 1, 0.4, 0.1)}), Kind::FeesHeavy));
    }
};

QTEST_APPLESS_MAIN(TstArenaEvidence)
#include "tst_arena_evidence.moc"
