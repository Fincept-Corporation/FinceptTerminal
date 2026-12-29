// Unit tests for src/services/portfolio/PortfolioPerformance.{h,cpp}: the time-weighted
// return over gaps, weekends, empty periods and re-entries, the statistics of
// observations that span several trading days, and the money-weighted return.
//
// Every expected number is worked out by hand in the comment next to it.
//
// Sources: PortfolioLots.cpp, PortfolioPerformance.cpp, core/market/InstrumentCurrency.cpp,
// core/market/MarketSessions.cpp.

#include "services/portfolio/PortfolioPerformance.h"

#include <QDate>
#include <QString>
#include <QTest>

#include <cmath>

using namespace fincept::portfolio;

namespace {

PortfolioSnapshot tpp_nav(const char* date, double value) {
    PortfolioSnapshot s;
    s.snapshot_date = QString::fromLatin1(date);
    s.total_value = value;
    return s;
}

ExternalFlow tpp_flow(const char* date, double amount, const QString& type = txn::kBuy) {
    ExternalFlow f;
    f.date = QDate::fromString(QString::fromLatin1(date), Qt::ISODate);
    f.amount_base = amount;
    f.type = type;
    return f;
}

PerfObservation tpp_obs(double ret, int days) {
    PerfObservation o;
    o.ret = ret;
    o.days = days;
    return o;
}

bool tpp_near(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) <= eps * std::max(1.0, std::abs(b));
}

} // namespace

class TstPortfolioPerformance : public QObject {
    Q_OBJECT

  private slots:
    void reentry_is_measured_on_the_new_money();
    void remainder_does_not_dilute_new_money();
    void weekend_is_not_a_day();
    void money_moving_on_a_weekend();
    void gap_of_a_week_uses_trading_days();
    void switching_holdings_counts_money_once();
    void income_and_costs_are_not_capital();
    void total_loss_is_minus_100_percent();
    void first_day_counts_from_the_purchase();

    void moments_scale_with_the_span();
    void beta_does_not_depend_on_the_span();
    void gap_does_not_inflate_volatility();
    void single_days_only_for_best_and_worst();
    void benchmark_is_not_charged_for_empty_periods();
    void window_does_not_reach_back_over_a_gap();
    void annualised_over_invested_time();
    void money_weighted_return_ignores_empty_time();
    void money_weighted_return_of_a_short_window();
    void nothing_measurable_shows_nothing();
    void a_level_is_measured_like_the_script();
    void a_level_without_enough_history();
    void losses_are_a_share_of_the_measured_holdings();
};

// ── A daily level ────────────────────────────────────────────────────────────

// The same numbers as test_ffn_analysis.py::test_the_numbers_of_the_terminal: 100, 110, 99, 108.9 earn +10 %, −10 %,
// +10 %. Mean 1/30, deviation √(0.04/3) = 0.1154700538. With 4 observations a year and a rate of 4.060401 % a
// year (1 % per observation): Sharpe = (1/30 − 0.01) / 0.1154700538 × 2 = 0.4041451884.
void TstPortfolioPerformance::a_level_is_measured_like_the_script() {
    const QStringList dates{"2025-01-01", "2025-05-01", "2025-09-01", "2026-01-01"};
    const QVector<double> levels{100, 110, 99, 108.9};
    const auto s = level_stats(dates, levels, {}, 0.04060401, 4);
    QVERIFY(s.has_value());
    QVERIFY(tpp_near(s->total_return, 0.089));
    QVERIFY(tpp_near(s->volatility, 2 * 0.11547005383792516));
    QVERIFY(s->sharpe && tpp_near(*s->sharpe, 0.4041451884327381));
    QVERIFY(tpp_near(s->max_drawdown, -0.10));
    QVERIFY(s->cagr && tpp_near(*s->cagr, std::pow(1.089, 365.25 / 365) - 1));
    QCOMPARE(s->start, QDate(2025, 1, 1));
    QCOMPARE(s->end, QDate(2026, 1, 1));
    // From May on: 110, 99, 108.9 — the fall counts from the first level.
    const auto late = level_stats(dates, levels, QDate(2025, 3, 1), 0, 4);
    QVERIFY(late.has_value());
    QCOMPARE(late->start, QDate(2025, 5, 1));
    QVERIFY(tpp_near(late->total_return, -0.01));
    QVERIFY(tpp_near(late->max_drawdown, -0.10));
    QVERIFY(!late->cagr); // eight months are not a year
}

void TstPortfolioPerformance::a_level_without_enough_history() {
    QVERIFY(!level_stats({}, {}, {}, 0, 252));
    QVERIFY(!level_stats({"2025-01-01", "2025-01-02"}, {100, 101}, {}, 0, 252));
    // A level that is not a price is skipped, not a return of −100 %.
    const auto s =
        level_stats({"2025-01-01", "2025-01-02", "2025-01-03", "2025-01-06"}, {100, 0, 101, 102.01}, {}, 0, 252);
    QVERIFY(s.has_value());
    QVERIFY(tpp_near(s->max_drawdown, 0));
    // The same return every day has no deviation: no Sharpe ratio, not an endless one.
    QVERIFY(!s->sharpe);
}

// 1,000 held, 600 of it with a price history: a loss of 5 % is 30, not 50.
void TstPortfolioPerformance::losses_are_a_share_of_the_measured_holdings() {
    MarketAnalytics a;
    a.coverage = 0.6;
    QCOMPARE(0.05 * a.covered_value(1000), 30.0);
    a.coverage = 1.0 + 1e-12; // weights that add up to a little more than 1
    QCOMPARE(a.covered_value(1000), 1000.0);
    a.coverage = 0;
    QCOMPARE(a.covered_value(1000), 0.0);
}

// ── Time-weighted return ─────────────────────────────────────────────────────

void TstPortfolioPerformance::reentry_is_measured_on_the_new_money() {
    // Emptied on Monday 10 March, 2,000 bought on Monday 2 June, worth 2,040 at the close:
    // 40 / 2,000 = 2 %, earned in one day.
    const auto twr = build_twr({tpp_nav("2025-03-10", 0), tpp_nav("2025-06-02", 2040)}, {tpp_flow("2025-06-02", 2000)});
    QVERIFY(twr[1].valid);
    QVERIFY(tpp_near(twr[1].period_return, 0.02));
    QVERIFY(!twr[1].suspect);
    QVERIFY(!twr[1].estimate);
    QCOMPARE(twr[1].from, QDate(2025, 5, 30)); // the Friday before
    QCOMPARE(twr[1].days, 1);
    QCOMPARE(twr[1].idle_days, 59); // 4 weekdays of that March week + 11 full weeks
}

void TstPortfolioPerformance::remainder_does_not_dilute_new_money() {
    // 5 left over from an old position, then 2,000 go in: (2,045.10 − 5 − 2,000) / 2,005 = 2 %.
    const auto twr =
        build_twr({tpp_nav("2025-03-10", 5), tpp_nav("2025-06-02", 2045.1)}, {tpp_flow("2025-06-02", 2000)});
    QVERIFY(tpp_near(twr[1].period_return, 0.02));
    QVERIFY(twr[1].estimate); // what the 5 did in those weeks is not known
}

void TstPortfolioPerformance::weekend_is_not_a_day() {
    // Friday 1,000; 9,000 more bought on Monday; 10,100 at Monday's close: 100 / 10,000 = 1 %.
    const auto twr =
        build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-10", 10100)}, {tpp_flow("2024-06-10", 9000)});
    QVERIFY(tpp_near(twr[1].period_return, 0.01));
    QCOMPARE(twr[1].days, 1);
    QVERIFY(!twr[1].estimate);
}

void TstPortfolioPerformance::money_moving_on_a_weekend() {
    // A purchase dated Saturday works from Monday: 200 − 100 − 100 = 0 %.
    for (const QString& type : {txn::kBuy, txn::kDeposit}) {
        const auto twr =
            build_twr({tpp_nav("2024-06-07", 100), tpp_nav("2024-06-10", 200)}, {tpp_flow("2024-06-08", 100, type)});
        QVERIFY(twr[1].valid);
        QVERIFY(tpp_near(twr[1].period_return, 0.0));
    }
    // Half withdrawn on Saturday; the 500 left are worth 510 on Monday: 2 %.
    const auto out = build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-10", 510)},
                               {tpp_flow("2024-06-08", -500, txn::kWithdrawal)});
    QVERIFY(tpp_near(out[1].period_return, 0.02));
    // Everything sold on a Saturday, 1 % above Friday's close.
    const auto sold =
        build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-10", 0)}, {tpp_flow("2024-06-08", -1010, txn::kSell)});
    QVERIFY(sold[1].valid);
    QVERIFY(tpp_near(sold[1].period_return, 0.01));
    // All cash withdrawn on a Saturday: nothing gained, nothing lost.
    const auto cash = build_twr({tpp_nav("2024-06-07", 500), tpp_nav("2024-06-10", 0)},
                                {tpp_flow("2024-06-08", -500, txn::kWithdrawal)});
    QVERIFY(cash[1].valid);
    QVERIFY(tpp_near(cash[1].period_return, 0.0));
}

void TstPortfolioPerformance::gap_of_a_week_uses_trading_days() {
    // Friday to Friday, 1,000 more on Wednesday: 1,000 at work on 2 days, 2,000 on 3
    // → 1,600 on average; 100 / 1,600 = 6.25 %.
    const auto twr =
        build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-14", 2100)}, {tpp_flow("2024-06-12", 1000)});
    QVERIFY(tpp_near(twr[1].period_return, 0.0625));
    QCOMPARE(twr[1].days, 5);
    QVERIFY(twr[1].estimate);
    // A calendar that is closed on that Wednesday: 1,000 on 2 days, 2,000 on 2 (it works from
    // Thursday; a purchase needs a price, so its own day counts too) → 1,600 again, 4 trading days.
    const TradingDayFn closed_wed = [](const QDate& d) { return d.dayOfWeek() <= 5 && d != QDate(2024, 6, 12); };
    const auto hol = build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-14", 2100)},
                               {tpp_flow("2024-06-12", 1000)}, closed_wed);
    QVERIFY(tpp_near(hol[1].period_return, 0.0625));
    QCOMPARE(hol[1].days, 4);
    // A deposit has no price: 1,000 on 2 days, 2,000 on 2 → 1,500; 100 / 1,500.
    const auto dep = build_twr({tpp_nav("2024-06-07", 1000), tpp_nav("2024-06-14", 2100)},
                               {tpp_flow("2024-06-12", 1000, txn::kDeposit)}, closed_wed);
    QVERIFY(tpp_near(dep[1].period_return, 100.0 / 1500.0));
}

void TstPortfolioPerformance::switching_holdings_counts_money_once() {
    const auto day = [](double v0, double v1, const QVector<ExternalFlow>& flows) {
        return build_twr({tpp_nav("2024-06-10", v0), tpp_nav("2024-06-11", v1)}, flows)[1];
    };
    // The whole book (1,000) sold for 1,010, another stock bought with it, 1,030 at the close: 3 %.
    const auto swap = day(1000, 1030, {tpp_flow("2024-06-11", -1010, txn::kSell), tpp_flow("2024-06-11", 1010)});
    QVERIFY(tpp_near(swap.period_return, 0.03));
    // Tripled, sold and rolled over: +200 %, not 67 % (the money is counted once) and not 100 %.
    const auto tripled = day(1000, 3000, {tpp_flow("2024-06-11", -3000, txn::kSell), tpp_flow("2024-06-11", 3000)});
    QVERIFY(tpp_near(tripled.period_return, 2.0));
    // 400 sold, 900 bought: 500 of new money on top of 1,000. 15 / 1,500 = 1 %.
    const auto partly = day(1000, 1515, {tpp_flow("2024-06-11", -400, txn::kSell), tpp_flow("2024-06-11", 900)});
    QVERIFY(tpp_near(partly.period_return, 0.01));
    // Bought and sold on the same day in an empty book: 50 on 1,000.
    const auto day_trade = day(0, 0, {tpp_flow("2024-06-11", 1000), tpp_flow("2024-06-11", -1050, txn::kSell)});
    QVERIFY(day_trade.valid);
    QVERIFY(tpp_near(day_trade.period_return, 0.05));
}

void TstPortfolioPerformance::income_and_costs_are_not_capital() {
    // A 12 custody fee on a flat book of 1,000: −1.2 %.
    const auto fee =
        build_twr({tpp_nav("2024-06-10", 1000), tpp_nav("2024-06-11", 1000)}, {tpp_flow("2024-06-11", 12, txn::kFee)});
    QVERIFY(tpp_near(fee[1].period_return, -0.012));
    // Ex-dividend: the price falls by the 10 paid out, the return is 0.
    const auto div = build_twr({tpp_nav("2024-06-10", 1000), tpp_nav("2024-06-11", 990)},
                               {tpp_flow("2024-06-11", -10, txn::kDividend)});
    QVERIFY(tpp_near(div[1].period_return, 0.0));
    // A fee of 12 paid while the book is empty is nobody's return: the 2,000 bought in June and
    // worth 2,040 made 2 %, and the 12 are reported apart.
    const auto idle = build_twr({tpp_nav("2025-03-10", 0), tpp_nav("2025-06-02", 2040)},
                                {tpp_flow("2025-04-01", 12, txn::kFee), tpp_flow("2025-06-02", 2000)});
    QVERIFY(tpp_near(idle[1].period_return, 0.02));
    QVERIFY(tpp_near(idle[1].unattributed, -12.0));
    // The same for a dividend that arrives after everything was sold.
    const auto late =
        build_twr({tpp_nav("2025-03-10", 0), tpp_nav("2025-03-11", 0)}, {tpp_flow("2025-03-11", -50, txn::kDividend)});
    QVERIFY(!late[1].valid);
    QVERIFY(tpp_near(late[1].unattributed, 50.0));
}

void TstPortfolioPerformance::total_loss_is_minus_100_percent() {
    const auto gone = build_twr({tpp_nav("2024-06-10", 1000), tpp_nav("2024-06-11", 0)}, {});
    QVERIFY(gone[1].valid);
    QVERIFY(gone[1].suspect);
    QCOMPARE(gone[1].period_return, -1.0);
    // Options expired worthless: sold at 0 with a fee of 5, so 5 more had to be paid in: −1,005 / 1,005.
    const auto expired =
        build_twr({tpp_nav("2024-06-10", 1000), tpp_nav("2024-06-11", 0)}, {tpp_flow("2024-06-11", 5, txn::kSell)});
    QCOMPARE(expired[1].period_return, -1.0);
    // Money added later cannot undo it, and the reader is told.
    PerfInputs in;
    in.snapshots = {tpp_nav("2024-06-10", 1000), tpp_nav("2024-06-11", 0), tpp_nav("2024-06-12", 550)};
    in.flows = {tpp_flow("2024-06-12", 500)};
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QCOMPARE(m.total_return.value_or(0), -100.0);
    QVERIFY(m.notes.join(' ').contains(QStringLiteral("2024-06-11")));
}

void TstPortfolioPerformance::first_day_counts_from_the_purchase() {
    // 1,000 of shares plus a fee of 10 bought on Monday 10 June, worth 1,020 at the close:
    // (1,020 − 1,010) / 1,010. Older rows are not this book's.
    const QVector<PortfolioSnapshot> stored = {tpp_nav("2024-05-31", 777), tpp_nav("2024-06-10", 1020),
                                               tpp_nav("2024-06-11", 1020)};
    const QVector<ExternalFlow> flows = {tpp_flow("2024-06-10", 1010)};
    const auto from_start = nav_from_inception(stored, flows);
    QCOMPARE(from_start.size(), 3);
    QCOMPARE(from_start[0].snapshot_date, QStringLiteral("2024-06-07"));
    QCOMPARE(from_start[0].total_value, 0.0);
    PerfInputs in;
    in.snapshots = stored;
    in.flows = flows;
    in.from_inception = true;
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(m.total_return.has_value());
    QVERIFY(tpp_near(*m.total_return, 10.0 / 1010.0 * 100.0));
    QCOMPARE(m.perf_start, QStringLiteral("2024-06-07"));
    QCOMPARE(m.perf_idle_days, 0);
}

// ── Statistics ───────────────────────────────────────────────────────────────

void TstPortfolioPerformance::moments_scale_with_the_span() {
    // +1 % and −1 % in a day each, +4 % over four days. Mean per day 4 % / 6. Deviations
    // 1/300, −5/300 and (4 % − 4·2/300) = 4/300 → ( 1 + 25 + 16/4 ) / 300² = 1/3000; / 2 → 1/6000.
    const QVector<PerfObservation> obs = {tpp_obs(0.01, 1), tpp_obs(-0.01, 1), tpp_obs(0.04, 4)};
    const PerfMoments m = perf_moments(obs.constData(), 3, 0.0);
    QVERIFY(tpp_near(m.mean, 0.04 / 6.0));
    QVERIFY(tpp_near(m.sd, std::sqrt(1.0 / 6000.0)));
    QVERIFY(tpp_near(m.downside, std::sqrt(0.01 * 0.01 / 3.0)));
    // One-day observations: the ordinary sample deviation. 1, 2, 3 % → 1 %.
    const QVector<PerfObservation> daily = {tpp_obs(0.01, 1), tpp_obs(0.02, 1), tpp_obs(0.03, 1)};
    QVERIFY(tpp_near(perf_moments(daily.constData(), 3).sd, 0.01));
}

void TstPortfolioPerformance::beta_does_not_depend_on_the_span() {
    // r = 2·b + 0.1 % a day exactly, whatever the span: beta 2.
    const QVector<PerfObservation> obs = {tpp_obs(2 * 0.010 + 0.001, 1), tpp_obs(2 * -0.020 + 0.005, 5),
                                          tpp_obs(2 * 0.015 + 0.001, 1), tpp_obs(2 * 0.030 + 0.003, 3)};
    const QVector<double> bench = {0.010, -0.020, 0.015, 0.030};
    const auto beta = perf_beta(obs.constData(), bench.constData(), 4);
    QVERIFY(beta.has_value());
    QVERIFY(tpp_near(*beta, 2.0));
    QVERIFY(!perf_beta(obs.constData(), bench.constData(), 4, 5).has_value());
    const QVector<double> flat = {0.0, 0.0, 0.0, 0.0};
    QVERIFY(!perf_beta(obs.constData(), flat.constData(), 4).has_value());
}

void TstPortfolioPerformance::gap_does_not_inflate_volatility() {
    // +0.5 % every weekday, 60 of them, with no value stored on 20 consecutive ones. The book
    // never moved differently from one day to the next; only compounding inside the gap
    // (1.005^21 − 1 = 11.04 % against 21 × the mean) leaves 0.2424 % of annual volatility.
    // Read as one day that gap would be a 26 % volatility.
    PerfInputs in;
    double v = 1000;
    int k = 0;
    for (QDate d(2025, 1, 6); k <= 60; d = d.addDays(1)) {
        if (d.dayOfWeek() > 5)
            continue;
        if (k <= 20 || k > 40)
            in.snapshots.append(tpp_nav(d.toString(Qt::ISODate).toLatin1().constData(), v));
        v *= 1.005;
        ++k;
    }
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QCOMPARE(m.perf_observations, 40);
    QCOMPARE(m.perf_multi_day, 1);
    QCOMPARE(m.observations.size(), 40);
    QVERIFY(m.realised_volatility.has_value());
    QVERIFY(std::abs(*m.realised_volatility - 0.24239223) < 1e-6);
    QVERIFY(tpp_near(*m.total_return, (std::pow(1.005, 60) - 1.0) * 100.0));
    QVERIFY(m.notes.join(' ').contains(QStringLiteral("21"))); // the span is named
}

void TstPortfolioPerformance::single_days_only_for_best_and_worst() {
    // Six single days of ±1 %, then 5 weekdays without a value that end 20 % higher.
    PerfInputs in;
    in.snapshots = {tpp_nav("2024-06-03", 1000)};
    double v = 1000;
    const char* days[] = {"2024-06-04", "2024-06-05", "2024-06-06", "2024-06-07", "2024-06-10", "2024-06-11"};
    for (int i = 0; i < 6; ++i) {
        v *= i % 2 == 0 ? 1.01 : 0.99;
        in.snapshots.append(tpp_nav(days[i], v));
    }
    in.snapshots.append(tpp_nav("2024-06-18", v * 1.20));
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QCOMPARE(m.perf_observations, 7);
    QVERIFY(tpp_near(m.best_period.value_or(0), 1.0, 1e-9));
    QVERIFY(tpp_near(m.worst_period.value_or(0), -1.0, 1e-9));
    QVERIFY(tpp_near(m.win_rate.value_or(0), 50.0));
}

void TstPortfolioPerformance::benchmark_is_not_charged_for_empty_periods() {
    // Empty from January to June while the benchmark gains 50 %; then both make 1 % on two days.
    PerfInputs in;
    in.snapshots = {tpp_nav("2025-01-06", 0), tpp_nav("2025-06-02", 1010), tpp_nav("2025-06-03", 1020.1)};
    in.flows = {tpp_flow("2025-06-02", 1000)};
    in.benchmark_dates = {"2025-01-06", "2025-05-30", "2025-06-02", "2025-06-03"};
    in.benchmark_levels = {100, 150, 151.5, 153.015};
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(tpp_near(m.total_return.value_or(0), 2.01));
    QVERIFY(tpp_near(m.benchmark_return.value_or(0), 2.01));
    QVERIFY(std::abs(m.excess_return.value_or(1)) < 1e-9);
    QCOMPARE(m.perf_start, QStringLiteral("2025-05-30"));
    QVERIFY(m.perf_idle_days > 100);
}

void TstPortfolioPerformance::window_does_not_reach_back_over_a_gap() {
    // Nothing stored between 3 September and 22 December: "this month" starts at the 22nd,
    // the stored day nearest to 30 November (16 trading days away, against 62), and says so.
    PerfInputs in;
    in.snapshots = {tpp_nav("2025-09-03", 1000), tpp_nav("2025-12-22", 1100), tpp_nav("2025-12-23", 1111)};
    in.window = PerfWindow::MTD;
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(tpp_near(m.total_return.value_or(0), 1.0));
    QCOMPARE(m.perf_start, QStringLiteral("2025-12-22"));
    QVERIFY(m.notes.join(' ').contains(QStringLiteral("2025-11-30")));
}

void TstPortfolioPerformance::annualised_over_invested_time() {
    // +10 % in 2022, a year with nothing invested, +10 % in 2024: 21 % in 731 invested days
    // (365 + the day of the re-entry + 365): 1.21^(365.25/731) − 1 = 9.99283 %.
    // The money itself was in for 730 days: 1.21^(365.25/730) − 1 = 10.00718 %.
    PerfInputs in;
    in.snapshots = {tpp_nav("2022-01-03", 1000), tpp_nav("2023-01-03", 0), tpp_nav("2024-01-03", 1000),
                    tpp_nav("2025-01-02", 1100)};
    in.flows = {tpp_flow("2023-01-03", -1100, txn::kSell), tpp_flow("2024-01-03", 1000)};
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(tpp_near(m.total_return.value_or(0), 21.0));
    QVERIFY(std::abs(m.annualized_return.value_or(0) - 9.992829153) < 1e-6);
    QVERIFY(std::abs(m.mwr_period.value_or(0) - 21.0) < 1e-6);
    QVERIFY(std::abs(m.mwr.value_or(0) - 10.007181138) < 1e-6);
}

void TstPortfolioPerformance::money_weighted_return_ignores_empty_time() {
    // 1,000 bought on 2 June, worth 1,020 the next day, after (and before) months with nothing
    // invested: 2 %, not 2 % a day compounded over the whole window.
    PerfInputs in;
    in.snapshots = {tpp_nav("2025-03-10", 0), tpp_nav("2025-06-02", 1000), tpp_nav("2025-06-03", 1020)};
    in.flows = {tpp_flow("2025-06-02", 1000)};
    ComputedMetrics held;
    compute_realised_metrics(in, held);
    QVERIFY(std::abs(held.mwr_period.value_or(0) - 2.0) < 1e-6);
    QVERIFY(!held.mwr.has_value());

    in.snapshots[2].total_value = 0;
    in.snapshots.append(tpp_nav("2025-08-29", 0));
    in.flows.append(tpp_flow("2025-06-03", -1020, txn::kSell));
    ComputedMetrics sold;
    compute_realised_metrics(in, sold);
    QVERIFY(std::abs(sold.mwr_period.value_or(0) - 2.0) < 1e-6);
    QVERIFY(tpp_near(sold.total_return.value_or(0), 2.0));
}

void TstPortfolioPerformance::money_weighted_return_of_a_short_window() {
    // −20 % within a week: an annual rate would be −99.999 %; the period figure is still −20 %.
    PerfInputs in;
    in.snapshots = {tpp_nav("2024-06-03", 1000), tpp_nav("2024-06-07", 800)};
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(std::abs(m.mwr_period.value_or(0) + 20.0) < 1e-6);
    QVERIFY(!m.annualized_return.has_value());
}

void TstPortfolioPerformance::nothing_measurable_shows_nothing() {
    // An empty book has no return: absent, not 0 %.
    PerfInputs in;
    in.snapshots = {tpp_nav("2024-06-03", 0), tpp_nav("2024-06-04", 0), tpp_nav("2024-06-05", 0)};
    ComputedMetrics m;
    compute_realised_metrics(in, m);
    QVERIFY(!m.total_return.has_value());
    QCOMPARE(m.perf_observations, 0);
    QCOMPARE(m.perf_idle_days, 2);
    // Value without a recorded purchase: unknown as well, and said so.
    PerfInputs odd;
    odd.snapshots = {tpp_nav("2024-06-03", 0), tpp_nav("2024-06-04", 500)};
    ComputedMetrics o;
    compute_realised_metrics(odd, o);
    QVERIFY(!o.total_return.has_value());
    QVERIFY(!o.notes.isEmpty());
}

QTEST_GUILESS_MAIN(TstPortfolioPerformance)
#include "tst_portfolio_performance.moc"
