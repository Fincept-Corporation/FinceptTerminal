// DecisionFacts: evidence for a Sharpe ratio from records with gaps, the falls of a book, and which
// facts are worth saying. The statistics are held against figures worked out with numpy / scipy, the
// rest by hand.

#include "services/analytics/RateRange.h"
#include "services/portfolio/DecisionFacts.h"

#include <QtTest>

#include <cmath>
#include <limits>
#include <random>

using namespace fincept::portfolio;
namespace an = fincept::services::analytics;
using fincept::services::analytics::SharpeEvidence;
using Kind = DecisionFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

QDate day(const char* iso) {
    return QDate::fromString(QString::fromLatin1(iso), Qt::ISODate);
}

/// Returns on consecutive days from 2 January 2026 on, `spans[i]` trading days each.
QVector<PerfObservation> record(const QVector<double>& returns, const QVector<int>& spans = {}) {
    QVector<PerfObservation> out;
    QDate at = day("2026-01-01");
    for (int i = 0; i < returns.size(); ++i) {
        PerfObservation o;
        o.start = at;
        o.days = spans.isEmpty() ? 1 : spans.at(i);
        at = at.addDays(o.days);
        o.end = at;
        o.ret = returns.at(i);
        out.append(o);
    }
    return out;
}

/// A mirror that ends with `book` against `other`, `flows` days with money moved.
BenchmarkMirror mirror(double book, double other, int flows = 3) {
    BenchmarkMirror m;
    m.points = {{day("2025-01-02"), 1'000, 1'000}, {day("2026-01-02"), book, other}};
    m.started_with = 1'000;
    m.flows = flows;
    return m;
}

SharpeEvidence evidence(double sharpe, double above_zero, double years = 1.5, double needed = 6) {
    SharpeEvidence e;
    e.n = 378;
    e.years = years;
    e.sharpe = sharpe;
    e.error = 0.8;
    e.above_zero = above_zero;
    e.years_needed = needed;
    return e;
}

/// `wins` sales of +gain and `losses` of −loss, held for the days given.
SaleRecord sales(int wins, double gain, int won_days, int losses, double loss, int lost_days) {
    QVector<RealizedLot> lots;
    for (int i = 0; i < wins + losses; ++i) {
        RealizedLot l;
        l.sell_id = QStringLiteral("s%1").arg(i);
        l.symbol = QStringLiteral("SYM%1").arg(i);
        l.close_date = day("2026-01-01").addDays(i);
        l.quantity = 1;
        l.cost_base = 1'000;
        l.gain_base = i < wins ? gain : -loss;
        l.holding_days = i < wins ? won_days : lost_days;
        lots.append(l);
    }
    return sale_record(lots);
}

TrimEffect trim(const char* symbol, double weight, double risk, double into_others) {
    TrimEffect t;
    t.symbol = QString::fromLatin1(symbol);
    t.weight = weight;
    t.risk_share = risk;
    t.into_others = into_others;
    return t;
}

const DecisionFact* find(const QVector<DecisionFact>& facts, Kind kind) {
    for (const DecisionFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstDecisionFacts : public QObject {
    Q_OBJECT
  private slots:
    // ── The benchmark ────────────────────────────────────────────────────────

    void a_benchmark_is_one_symbol_or_a_blend() {
        QVector<BenchmarkLeg> legs = benchmark_legs(" spy ");
        QCOMPARE(legs.size(), 1);
        QCOMPARE(legs[0].symbol, QStringLiteral("SPY"));
        NEAR(legs[0].share, 1, 0);
        legs = benchmark_legs("SPY:45, AGG:30");
        QCOMPARE(legs.size(), 2);
        QCOMPARE(legs[1].symbol, QStringLiteral("AGG"));
        NEAR(legs[0].share, 0.6, 1e-12);
        NEAR(legs[1].share, 0.4, 1e-12);
        for (const char* bad : {"", " , ", "SPY:x", "SPY:-1", "SPY:0", "SPY:nan"})
            QVERIFY2(benchmark_legs(QString::fromLatin1(bad)).isEmpty(), bad);
    }

    void price_indices_leave_dividends_out() {
        // The home indices PortfolioService marks as price-only, and what people type in.
        for (const char* price :
             {"^OMXC25", "XU100.IS", "TA35.TA", "^JKSE", "^KLSE", "^GSPC", "^NSEI", "SPY:50,^ftse:50"})
            QVERIFY2(is_price_index(QString::fromLatin1(price)), price);
        for (const char* gross : {"SPY", "ACWI", "^NZ50", "^GDAXI", "^BVSP", "BTC-USD", "SPY:60,AGG:40", ""})
            QVERIFY2(!is_price_index(QString::fromLatin1(gross)), gross);
    }

    void the_benchmark_over_the_same_days() {
        const QStringList dates{"2026-01-01", "2026-01-02", "2026-01-05", "2026-02-02"};
        const QVector<double> level{100, 110, 99, 120};
        QVector<PerfObservation> obs(5);
        obs[0].start = day("2026-01-01");
        obs[0].end = day("2026-01-02");
        obs[1].start = day("2026-01-04"); // a Sunday: Friday's level
        obs[1].end = day("2026-01-05");
        obs[2].start = day("2026-01-05");
        obs[2].end = day("2026-01-20");   // the level is two weeks old
        obs[3].start = day("2025-12-31"); // before the first level
        obs[3].end = day("2026-01-02");
        obs[4].start = day("2026-01-12"); // exactly a week old still counts
        obs[4].end = day("2026-02-02");
        const QVector<double> r = benchmark_returns(obs, dates, level);
        QCOMPARE(r.size(), 5);
        NEAR(r[0], 0.10, 1e-12);
        NEAR(r[1], -0.10, 1e-12);
        QVERIFY(std::isnan(r[2]));
        QVERIFY(std::isnan(r[3]));
        NEAR(r[4], 120.0 / 99 - 1, 1e-12);
        QVERIFY(std::isnan(benchmark_returns(obs, dates, {100, 0, 99, 120})[0])); // no level at all
        QVERIFY(std::isnan(benchmark_returns(obs, dates, {100})[0]));             // lists that do not match
        QVERIFY(benchmark_returns({}, dates, level).isEmpty());
    }

    // ── Skill or luck ────────────────────────────────────────────────────────

    void evidence_with_a_value_for_every_day() {
        QVector<double> r;
        for (int i = 0; i < 100; ++i)
            r.append(0.001 + 0.01 * std::sin(i));
        const SharpeEvidence e = evidence_over_cash(record(r), 0.05, 252);
        QCOMPARE(e.n, 100);
        NEAR(e.years, 100 / 252.0, 1e-12);
        NEAR(e.sharpe, 1.8857242634018123, 1e-9);
        NEAR(e.error, 1.5979878580093827, 1e-9);
        NEAR(e.above_zero, 0.881012161342856, 1e-9);
        NEAR(e.years_needed, 0.7672409717239247, 1e-9);
    }

    void gaps_count_as_the_days_they_cover() {
        QVector<double> r;
        QVector<int> k;
        const int pattern[] = {1, 1, 1, 2, 5};
        for (int i = 0; i < 100; ++i) {
            k.append(pattern[i % 5]);
            r.append(k.last() * 0.0005 + std::sqrt(double(k.last())) * 0.01 * std::cos(1.7 * i));
        }
        const SharpeEvidence e = evidence_over_cash(record(r, k), 0, 252);
        QCOMPARE(e.n, 100);
        NEAR(e.years, 200 / 252.0, 1e-12); // 200 trading days, not 100
        NEAR(e.sharpe, 1.1570461019699485, 1e-9);
        NEAR(e.error, 1.1293058708109995, 1e-9);
        NEAR(e.above_zero, 0.8472155128864566, 1e-9);
        // A value once a week is a weekly record.
        QVector<double> weekly;
        for (int i = 0; i < 60; ++i)
            weekly.append(0.004 + 0.02 * std::sin(2.3 * i));
        const SharpeEvidence a = evidence_over_cash(record(weekly, QVector<int>(60, 5)), 0, 250);
        const SharpeEvidence b = fincept::services::analytics::sharpe_evidence(weekly, 50);
        NEAR(a.sharpe, b.sharpe, 1e-9);
        NEAR(a.error, b.error, 1e-9);
        NEAR(a.years, b.years, 1e-9);
    }

    void a_better_average_day_can_be_a_worse_result() {
        // +10 % / −9 % beats +0.3 % a day on average, and ends far behind: 1.04 against 1.27.
        QVector<double> r;
        for (int i = 0; i < 80; ++i)
            r.append(i % 2 ? -0.09 : 0.10);
        const SharpeEvidence e = evidence_over_benchmark(record(r), QVector<double>(80, 0.003), 252);
        NEAR(e.sharpe, -0.41525543116887503, 1e-9);
        NEAR(e.above_zero, 0.40807367129352257, 1e-9);
        QVERIFY(std::isnan(e.years_needed));
    }

    void evidence_needs_a_record() {
        const QVector<double> few(19, 0.01);
        QCOMPARE(evidence_over_cash(record(few), 0, 252).n, 0);
        QCOMPARE(evidence_over_cash({}, 0, 252).n, 0);
        QCOMPARE(evidence_over_cash(record(QVector<double>(100, 0.001)), 0, 252).n, 0); // never moves
        QVector<double> r;
        for (int i = 0; i < 100; ++i)
            r.append(0.01 * std::sin(i));
        QCOMPARE(evidence_over_cash(record(r), 0, 0).n, 0);
        QCOMPARE(evidence_over_cash(record(r), -1, 252).n, 0);
        // Days without a benchmark level, or without a return, are left out.
        QVector<double> bench(100, 0.0);
        for (int i = 0; i < 30; ++i)
            bench[i] = kNan;
        QCOMPARE(evidence_over_benchmark(record(r), bench, 252).n, 70);
        QCOMPARE(evidence_over_benchmark(record(r), QVector<double>(100, kNan), 252).n, 0);
        r[50] = kNan;
        QCOMPARE(evidence_over_cash(record(r), 0, 252).n, 99);
        // A total loss does not break the figures.
        r[50] = -1;
        const SharpeEvidence e = evidence_over_benchmark(record(r), QVector<double>(100, 0.0), 252);
        QVERIFY(std::isfinite(e.sharpe) && e.sharpe < 0);
    }

    void the_range_of_a_rate() {
        const struct {
            int hits, n;
            double low, high;
        } rows[] = {{14, 22, 0.42951708090131013, 0.8026679532963387},
                    {0, 10, 0, 0.27753279986288926},
                    {10, 10, 0.7224672001371109, 1},
                    {1, 1, 0.20654931437723745, 1},
                    {450, 1000, 0.41941538407429674, 0.48096729177425873}};
        for (const auto& row : rows) {
            const an::RateRange r = an::rate_range(row.hits, row.n);
            NEAR(r.low, row.low, 1e-12);
            NEAR(r.high, row.high, 1e-12);
        }
        for (const auto& bad : {an::rate_range(0, 0), an::rate_range(-1, 5), an::rate_range(6, 5)})
            QVERIFY(std::isnan(bad.low) && std::isnan(bad.high));
    }

    // ── The falls ────────────────────────────────────────────────────────────

    void falls_with_their_dates() {
        // 1.1, 0.88, 0.792, 0.99, 1.188: down 28 % from the 2nd to the 4th, back on the 6th.
        const QStringList dates{"2026-01-01", "2026-01-02", "2026-01-04"};
        const FallRecord r = fall_record(record({0.10, -0.20, -0.10, 0.25, 0.20}), dates, {100, 200, 150});
        QVERIFY(r.valid());
        QCOMPARE(r.falls.size(), 1);
        const BookFall& f = r.falls.first();
        NEAR(f.depth, 0.792 / 1.1 - 1, 1e-12);
        QCOMPARE(f.high, day("2026-01-02"));
        QCOMPARE(f.low, day("2026-01-04"));
        QCOMPARE(f.back, day("2026-01-06"));
        QCOMPARE(f.days_down, 2);
        QCOMPARE(f.days_total, 4);
        NEAR(f.benchmark, 150.0 / 200 - 1, 1e-12);
        NEAR(r.below_high, 0, 0);
        QCOMPARE(r.high_on, day("2026-01-06"));
        NEAR(r.needed(), 0, 0);
    }

    void the_fall_that_is_not_over() {
        // 1.0, 0.98, 1.0, 1.25, 1.0, 1.125
        const FallRecord r = fall_record(record({0, -0.02, 1 / 0.98 - 1, 0.25, -0.20, 0.125}), {}, {});
        QCOMPARE(r.falls.size(), 2);
        NEAR(r.falls[0].depth, -0.20, 1e-12); // the deepest first
        QVERIFY(r.falls[0].open());
        QCOMPARE(r.falls[0].days_total, 2); // until the last day
        QVERIFY(std::isnan(r.falls[0].benchmark));
        NEAR(r.falls[1].depth, -0.02, 1e-12);
        QVERIFY(!r.falls[1].open());
        NEAR(r.below_high, -0.10, 1e-12);
        NEAR(r.needed(), 1 / 0.9 - 1, 1e-12);
        QCOMPARE(r.high_on, day("2026-01-05"));
        QCOMPARE(r.last, day("2026-01-07"));
        QCOMPARE(fall_record(record({0, -0.02, 1 / 0.98 - 1, 0.25, -0.20, 0.125}), {}, {}, 0.05).falls.size(), 1);
    }

    void falls_need_a_record_and_survive_a_total_loss() {
        QVERIFY(!fall_record({}, {}, {}).valid());
        QVERIFY(!fall_record(record({0.1, -0.1, 0.1, -0.1}), {}, {}).valid());
        const FallRecord flat = fall_record(record(QVector<double>(10, 0.0)), {}, {});
        QVERIFY(flat.valid() && flat.falls.isEmpty());
        NEAR(flat.below_high, 0, 0);
        const FallRecord gone = fall_record(record({0.1, 0.1, -1, 0.1, 0.1, 0.1}), {}, {});
        QCOMPARE(gone.falls.size(), 1);
        NEAR(gone.falls[0].depth, -1, 1e-6);
        QVERIFY(gone.falls[0].open());
        QVERIFY(std::isnan(gone.needed()));
    }

    // ── What is worth saying ─────────────────────────────────────────────────

    void nothing_to_say_about_an_empty_book() { QVERIFY(decision_facts({}).isEmpty()); }

    void ahead_behind_or_level() {
        DecisionInput in;
        in.observations = 300;
        in.mirror = mirror(1'200, 1'100);
        QVector<DecisionFact> f = decision_facts(in);
        QCOMPARE(f.first().kind, Kind::Ahead);
        NEAR(f.first().a, 100, 1e-9);
        NEAR(f.first().b, 1'200, 0);
        NEAR(f.first().c, 1'100, 0);
        QCOMPARE(f.first().n, 3);
        in.mirror = mirror(1'000, 1'100);
        QCOMPARE(decision_facts(in).first().kind, Kind::Behind);
        in.mirror = mirror(1'105, 1'100); // half a percent
        QCOMPARE(decision_facts(in).first().kind, Kind::Level);
        in.mirror = mirror(0, 0); // everything withdrawn on both sides
        QCOMPARE(decision_facts(in).first().kind, Kind::Level);
        in.mirror = mirror(1'200, 1'100);
        in.mirror.stop = BenchmarkMirror::Stop::UnknownFlow;
        in.mirror.stopped_on = day("2026-01-05");
        const QVector<DecisionFact> said = decision_facts(in);
        const DecisionFact* stop = find(said, Kind::ComparisonEnds);
        QVERIFY(stop);
        in.mirror.points.resize(1); // no comparison at all: the chart says why
        QVERIFY(decision_facts(in).isEmpty());
    }

    void missing_dividends_matter_most_when_ahead() {
        DecisionInput in;
        in.observations = 300;
        in.benchmark = QStringLiteral("^GSPC");
        in.mirror = mirror(1'200, 1'100);
        const double ahead = find(decision_facts(in), Kind::PriceIndex)->weight;
        in.mirror = mirror(1'000, 1'100);
        QVERIFY(ahead > find(decision_facts(in), Kind::PriceIndex)->weight);
        in.benchmark = QStringLiteral("SPY");
        QVERIFY(!find(decision_facts(in), Kind::PriceIndex));
    }

    void money_nobody_recorded_is_not_a_result() {
        DecisionInput in;
        in.observations = 300;
        in.mirror = mirror(1'900, 1'100);
        in.suspect = 2;
        in.suspect_on = day("2025-06-03");
        const QVector<DecisionFact> f = decision_facts(in);
        QCOMPARE(f.size(), 2);
        QCOMPARE(f[1].kind, Kind::Suspect); // right behind the figure it puts in doubt
        QCOMPARE(f[1].n, 2);
        QCOMPARE(f[1].from, day("2025-06-03"));
    }

    void skill_or_luck_is_said_once() {
        DecisionInput in;
        in.observations = 378;
        in.over_cash = evidence(1.4, 0.97);
        QCOMPARE(find(decision_facts(in), Kind::LeadBeyondLuck)->n, 0); // against cash
        in.over_benchmark = evidence(0.4, 0.70);
        QVector<DecisionFact> f = decision_facts(in);
        QVERIFY(find(f, Kind::LeadMaybeLuck) && !find(f, Kind::LeadBeyondLuck)); // the benchmark decides
        QCOMPARE(find(f, Kind::LeadMaybeLuck)->n, 1);
        NEAR(find(f, Kind::LeadMaybeLuck)->c, 6, 0);
        in.over_benchmark = evidence(-0.3, 0.35);
        QVERIFY(find(decision_facts(in), Kind::NoLead));
        in.over_benchmark = evidence(-2, 0.02);
        QVERIFY(find(decision_facts(in), Kind::LagBeyondLuck));
        // Six weeks of returns say nothing about skill, however good they look.
        in.observations = 30;
        f = decision_facts(in);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::EarlyDays);
        QCOMPARE(f.first().n, 30);
    }

    void money_and_return_can_disagree() {
        DecisionInput in;
        in.observations = 378;
        in.mirror = mirror(1'200, 1'100);
        in.over_benchmark = evidence(-0.5, 0.30);
        QVector<DecisionFact> f = decision_facts(in);
        QVERIFY(find(f, Kind::Ahead) && find(f, Kind::AheadByTiming) && !find(f, Kind::NoLead));
        in.mirror = mirror(1'000, 1'100);
        in.over_benchmark = evidence(0.5, 0.72);
        f = decision_facts(in);
        QVERIFY(find(f, Kind::Behind) && find(f, Kind::BehindByTiming) && !find(f, Kind::LeadMaybeLuck));
        // Without deposits and withdrawals there is no timing, and an edge of nothing is no edge.
        in.mirror = mirror(1'000, 1'100, 0);
        QVERIFY(find(decision_facts(in), Kind::NoLead));
        in.mirror = mirror(1'000, 1'100);
        in.over_benchmark = evidence(0.05, 0.52);
        QVERIFY(find(decision_facts(in), Kind::NoLead));
        // A comparison that ended early covers other days than the record.
        in.over_benchmark = evidence(0.5, 0.72);
        in.mirror.stop = BenchmarkMirror::Stop::NoBenchmark;
        QVERIFY(find(decision_facts(in), Kind::LeadMaybeLuck));
    }

    void where_the_book_stands_and_how_bad_it_got() {
        DecisionInput in;
        in.observations = 300;
        BookFall old;
        old.depth = -0.12;
        old.high = day("2025-02-01");
        old.low = day("2025-03-01");
        old.back = day("2025-04-12");
        old.days_total = 70;
        BookFall small = old;
        small.depth = -0.06;
        small.days_total = 20;
        BookFall now;
        now.depth = -0.20;
        now.high = day("2025-11-01");
        now.low = day("2025-12-01");
        in.falls.observations = 300;
        in.falls.falls = {now, old, small};
        in.falls.high_on = now.high;
        in.falls.below_high = -0.10;
        QVector<DecisionFact> f = decision_facts(in);
        const DecisionFact* below = find(f, Kind::BelowHigh);
        QVERIFY(below);
        NEAR(below->a, -0.10, 0);
        NEAR(below->b, 1 / 0.9 - 1, 1e-12);
        QCOMPARE(below->n, 1); // only the 12 % fall was as deep
        NEAR(below->c, 70, 0);
        QVERIFY(!find(f, Kind::DeepestFall)); // it is the same fall
        // Nearly back: the deepest fall is the news, still open.
        in.falls.below_high = -0.03;
        f = decision_facts(in);
        QVERIFY(!find(f, Kind::BelowHigh) && !find(f, Kind::AtHigh));
        QCOMPARE(find(f, Kind::DeepestFall)->n, -1);
        in.falls.below_high = 0;
        in.falls.falls = {old, small};
        f = decision_facts(in);
        QVERIFY(find(f, Kind::AtHigh));
        QCOMPARE(find(f, Kind::DeepestFall)->n, 70);
        in.falls.falls = {small};
        in.falls.falls[0].depth = -0.04; // nothing worth mentioning
        QVERIFY(!find(decision_facts(in), Kind::DeepestFall));
    }

    void the_holding_that_carries_the_risk() {
        DecisionInput in;
        in.observations = 300;
        in.trims = {trim("NVDA", 0.14, 0.31, -0.002), trim("KO", 0.80, 0.70, 0.0004), trim("GLD", 0.06, -0.01, 0.002)};
        QVector<DecisionFact> f = decision_facts(in);
        QCOMPARE(find(f, Kind::TrimFirst)->name, QStringLiteral("NVDA"));
        NEAR(find(f, Kind::TrimFirst)->c, -0.002, 0);
        QCOMPARE(find(f, Kind::Hedge)->name, QStringLiteral("GLD"));
        QVERIFY(!find(f, Kind::EvenRisk) && !find(f, Kind::RiskCoverage));
        in.trims = {trim("A", 0.5, 0.52, -0.0001), trim("B", 0.5, 0.48, 0.0001)};
        in.coverage = 0.7;
        f = decision_facts(in);
        QCOMPARE(find(f, Kind::EvenRisk)->n, 2);
        NEAR(find(f, Kind::RiskCoverage)->a, 0.7, 0);
        in.trims.clear(); // no risk figures: nothing to qualify
        QVERIFY(decision_facts(in).isEmpty());
    }

    void habits_need_ten_sales() {
        DecisionInput in;
        in.observations = 300;
        in.sales = sales(5, 100, 10, 4, 50, 90);
        QVector<DecisionFact> f = decision_facts(in);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::FewSales);
        QCOMPARE(f.first().n, 9);
        // 14 winners of 100 against 8 losers of 50: one winner in three would have been enough.
        in.sales = sales(14, 100, 45, 8, 50, 132);
        f = decision_facts(in);
        const DecisionFact* rate = find(f, Kind::WinnersSuffice);
        QVERIFY(rate);
        NEAR(rate->a, 14.0 / 22, 1e-12);
        NEAR(rate->b, 1.0 / 3, 1e-12);
        const DecisionFact* longer = find(f, Kind::LosersKeptLonger);
        QVERIFY(longer);
        NEAR(longer->a, 132, 0);
        NEAR(longer->b, 45, 0);
        QCOMPARE(longer->n, 8);
        QCOMPARE(longer->m, 14);
        in.sales = sales(8, 100, 132, 14, 100, 45); // half would be needed
        f = decision_facts(in);
        QVERIFY(find(f, Kind::WinnersFallShort) && find(f, Kind::WinnersKeptLonger));
        QVERIFY(!find(f, Kind::OneSale));
        in.sales = sales(12, 100, 10, 0, 0, 0);
        QCOMPARE(find(decision_facts(in), Kind::AllWon)->n, 12);
        in.sales = sales(0, 0, 0, 12, 10, 10);
        QCOMPARE(find(decision_facts(in), Kind::AllLost)->n, 12);
    }

    void one_sale_can_make_the_record() {
        SaleRecord s = sales(6, 100, 10, 6, 150, 10); // −300
        s.sales[2].gain = 900;                        // the third sale made 900 instead of 100
        s.won += 800;
        s.net += 800;
        DecisionInput in;
        in.observations = 300;
        in.sales = s;
        const QVector<DecisionFact> f = decision_facts(in);
        const DecisionFact* one = find(f, Kind::OneSale);
        QVERIFY(one);
        QCOMPARE(one->name, QStringLiteral("SYM2"));
        NEAR(one->a, 900, 0);
        NEAR(one->b, 500, 1e-9);
        in.sales.unknown = 3;
        QCOMPARE(find(decision_facts(in), Kind::SalesLeftOut)->n, 3);
    }

    void no_two_lines_about_one_thing() {
        // Whatever the book looks like: sorted, finite weights, no kind twice, no two that exclude each other.
        const QVector<QVector<Kind>> only_one{
            {Kind::Ahead, Kind::Behind, Kind::Level},
            {Kind::LeadBeyondLuck, Kind::LeadMaybeLuck, Kind::NoLead, Kind::LagBeyondLuck, Kind::AheadByTiming,
             Kind::BehindByTiming, Kind::EarlyDays},
            {Kind::BelowHigh, Kind::AtHigh},
            {Kind::TrimFirst, Kind::EvenRisk},
            {Kind::WinnersSuffice, Kind::WinnersFallShort, Kind::AllWon, Kind::AllLost, Kind::FewSales},
            {Kind::LosersKeptLonger, Kind::WinnersKeptLonger}};
        std::mt19937 rng(7);
        std::normal_distribution<double> nd(0, 1);
        const auto pick = [&rng](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
        for (int run = 0; run < 400; ++run) {
            QVector<double> r;
            for (int i = pick(400); i > 0; --i)
                r.append(0.0004 * nd(rng) + 0.015 * nd(rng));
            const QVector<PerfObservation> obs = record(r);
            DecisionInput in;
            in.observations = static_cast<int>(obs.size());
            in.over_cash = evidence_over_cash(obs, 0.03, 252);
            in.over_benchmark = evidence_over_benchmark(obs, QVector<double>(obs.size(), 0.0003), 252);
            in.falls = fall_record(obs, {}, {});
            in.mirror = mirror(1'000 + 300 * nd(rng), 1'000 + 300 * nd(rng), pick(3));
            in.sales = sales(pick(15), 50 + pick(200), pick(200), pick(15), 50 + pick(200), pick(200));
            in.trims = {trim("A", 0.3, 0.3 + 0.2 * nd(rng), -0.001), trim("B", 0.7, 0.5, 0.001)};
            in.coverage = 0.5 + 0.5 * (pick(100) / 100.0);
            const QVector<DecisionFact> facts = decision_facts(in);
            double last = std::numeric_limits<double>::infinity();
            QSet<int> seen;
            for (const DecisionFact& f : facts) {
                QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                last = f.weight;
                QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                seen.insert(static_cast<int>(f.kind));
            }
            for (const QVector<Kind>& group : only_one) {
                int n = 0;
                for (Kind kind : group)
                    n += seen.contains(static_cast<int>(kind)) ? 1 : 0;
                QVERIFY(n <= 1);
            }
        }
    }
};

QTEST_APPLESS_MAIN(TstDecisionFacts)
#include "tst_decision_facts.moc"
