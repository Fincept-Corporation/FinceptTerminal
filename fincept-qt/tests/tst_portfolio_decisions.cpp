// PortfolioDecisions: the benchmark mirror, the record of closed positions and the effect of
// trimming, each against figures worked out by hand (the trimming also against a full recalculation
// of the volatility from a covariance matrix).

#include "services/portfolio/PortfolioDecisions.h"

#include <QtTest>

#include <cmath>

using namespace fincept::portfolio;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

TwrPoint point(const char* date, double nav, double flow = 0) {
    TwrPoint p;
    p.date = QString::fromLatin1(date);
    p.nav = nav;
    p.net_flow = flow;
    return p;
}

RealizedLot lot(const char* sale, const char* symbol, const char* closed, double qty, double cost, double gain,
                int days) {
    RealizedLot l;
    l.sell_id = QString::fromLatin1(sale);
    l.symbol = QString::fromLatin1(symbol);
    l.close_date = QDate::fromString(QString::fromLatin1(closed), Qt::ISODate);
    l.quantity = qty;
    l.cost_base = cost;
    l.gain_base = gain;
    l.holding_days = days;
    return l;
}

} // namespace

class TstPortfolioDecisions : public QObject {
    Q_OBJECT
  private slots:
    void the_same_money_in_the_benchmark() {
        // 1,000 in; the index goes 100 → 110 → 121; 500 is added on the second day.
        const QStringList days{"2026-01-05", "2026-01-06", "2026-01-07"};
        const QVector<double> index{100, 110, 121};
        const BenchmarkMirror m = benchmark_mirror(
            {point("2026-01-05", 1'000), point("2026-01-06", 1'650, 500), point("2026-01-07", 1'700)}, days, index);
        QVERIFY(m.valid());
        QCOMPARE(m.stop, BenchmarkMirror::Stop::None);
        NEAR(m.points[1].mirror, 1'100 + 500, 1e-9);
        NEAR(m.points[2].mirror, 1'600 * 1.1, 1e-9);
        NEAR(m.value_added(), 1'700 - 1'760, 1e-9);
        NEAR(m.value_added_share(), -60.0 / 1'500, 1e-12);
        QCOMPARE(m.flows, 1);
        NEAR(m.added, 500, 0);
        NEAR(m.withdrawn, 0, 0);
    }

    void the_mirror_stops_rather_than_guess() {
        const QStringList days{"2026-01-05", "2026-01-06", "2026-01-07"};
        const QVector<double> index{100, 50, 50};
        // Half the index is gone, and the book withdraws more than the mirror has left.
        BenchmarkMirror m = benchmark_mirror(
            {point("2026-01-05", 1'000), point("2026-01-06", 300, -700), point("2026-01-07", 310)}, days, index);
        QCOMPARE(m.stop, BenchmarkMirror::Stop::Overdrawn);
        QCOMPARE(m.stopped_on, QDate(2026, 1, 6));
        QVERIFY(!m.valid());

        TwrPoint unknown = point("2026-01-06", 1'000);
        unknown.flow_unknown = true;
        m = benchmark_mirror({point("2026-01-05", 1'000), unknown}, days, index);
        QCOMPARE(m.stop, BenchmarkMirror::Stop::UnknownFlow);

        // The index history ends three weeks before the book does.
        m = benchmark_mirror({point("2026-01-05", 1'000), point("2026-01-07", 1'010), point("2026-01-28", 1'020)}, days,
                             index);
        QCOMPARE(m.stop, BenchmarkMirror::Stop::NoBenchmark);
        QCOMPARE(m.points.size(), 2);

        QVERIFY(!benchmark_mirror({}, days, index).valid());
        QVERIFY(!benchmark_mirror({point("2026-01-05", 1'000)}, {}, {}).valid());
        QVERIFY(std::isnan(BenchmarkMirror().value_added()));
    }

    void the_mirror_starts_with_the_money() {
        // Two empty days before the first deposit, a weekend without a level.
        const BenchmarkMirror m = benchmark_mirror(
            {point("2026-01-01", 0), point("2026-01-02", 100), point("2026-01-04", 101)}, {"2026-01-02"}, {10});
        QCOMPARE(m.points.size(), 2);
        QCOMPARE(m.points[0].date, QDate(2026, 1, 2));
        NEAR(m.points[1].mirror, 100, 1e-12); // Friday's level stands on Sunday
    }

    void sales_are_counted_not_lots() {
        // One sale out of two lots, one winner, one loser, one whose rate is unknown.
        const SaleRecord r = sale_record({lot("s1", "AAA", "2026-02-02", 10, 1'000, 100, 10),
                                          lot("s1", "AAA", "2026-02-02", 30, 3'000, 100, 50),
                                          lot("s2", "BBB", "2026-01-15", 5, 500, -50, 200),
                                          lot("s3", "CCC", "2026-03-01", 5, 500, std::nan(""), 5)});
        QCOMPARE(r.count(), 2);
        QCOMPARE(r.unknown, 1);
        QCOMPARE(r.sales[0].symbol, QStringLiteral("BBB")); // by date
        QCOMPARE(r.sales[1].held_days, 40);                 // (10·10 + 30·50) / 40
        NEAR(r.sales[1].gain, 200, 1e-12);
        NEAR(r.sales[1].return_share(), 0.05, 1e-15);
        NEAR(r.win_rate(), 0.5, 1e-15);
        NEAR(r.payoff(), 4, 1e-12);
        NEAR(r.profit_factor(), 4, 1e-12);
        NEAR(r.break_even_rate(), 0.2, 1e-12);
        NEAR(r.net, 150, 1e-12);
        QVERIFY(!r.holds_losers_longer()); // two sales are no habit
        QVERIFY(std::isnan(sale_record({}).win_rate()));
        QVERIFY(std::isnan(sale_record({lot("a", "A", "2026-01-01", 1, 1, 1, 1)}).payoff()));
    }

    void losers_kept_longer() {
        QVector<RealizedLot> lots;
        for (int i = 0; i < 6; ++i) {
            lots << lot(qPrintable(QStringLiteral("w%1").arg(i)), "W", "2026-01-01", 1, 100, 10, 20 + i);
            lots << lot(qPrintable(QStringLiteral("l%1").arg(i)), "L", "2026-01-01", 1, 100, -10, 90 + i);
        }
        const SaleRecord r = sale_record(lots);
        NEAR(r.median_days_won, 22.5, 1e-12);
        NEAR(r.median_days_lost, 92.5, 1e-12);
        QVERIFY(r.holds_losers_longer());
    }

    void trimming_matches_a_full_recalculation() {
        // Volatilities 10 %, 20 %, 40 %, correlation 0.3 everywhere; weights 50 / 30 / 20 %.
        const double vol[3] = {0.10, 0.20, 0.40};
        const double w[3] = {0.5, 0.3, 0.2};
        const auto variance = [&](const double* x) {
            double s = 0;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    s += x[i] * x[j] * vol[i] * vol[j] * (i == j ? 1.0 : 0.3);
            return s;
        };
        const double sd = std::sqrt(variance(w));
        MarketAnalytics risk;
        risk.ann_vol = sd;
        QVector<HoldingWithQuote> holdings;
        const char* names[3] = {"CALM", "MID", "WILD"};
        for (int i = 0; i < 3; ++i) {
            double cov = 0;
            for (int j = 0; j < 3; ++j)
                cov += w[j] * vol[i] * vol[j] * (i == j ? 1.0 : 0.3);
            HoldingRisk h;
            h.risk_contribution = w[i] * cov / (sd * sd);
            risk.holdings.insert(QString::fromLatin1(names[i]), h);
            HoldingWithQuote q;
            q.symbol = QString::fromLatin1(names[i]);
            q.weight = w[i] * 100;
            holdings.append(q);
        }
        const double slice = 0.001;
        const auto t = trim_effects(holdings, risk, slice);
        QCOMPARE(t.size(), 3);
        QCOMPARE(t[0].symbol, QStringLiteral("WILD"));
        QCOMPARE(t[2].symbol, QStringLiteral("CALM"));
        QVERIFY(t[2].into_others > 0); // selling the calm one makes the book wilder
        QVERIFY(t[0].intensity() > 1.5);
        double sum = 0;
        for (const TrimEffect& e : t) {
            sum += e.risk_share;
            const int i = e.symbol == QLatin1String("CALM") ? 0 : e.symbol == QLatin1String("MID") ? 1 : 2;
            double moved[3];
            double cash[3];
            for (int j = 0; j < 3; ++j) {
                moved[j] = j == i ? w[j] - slice : w[j] + slice * w[j] / (1 - w[i]);
                cash[j] = j == i ? w[j] - slice : w[j];
            }
            NEAR(e.into_others, std::sqrt(variance(moved)) - sd, 2e-6 * 1.0);
            NEAR(e.into_cash, std::sqrt(variance(cash)) - sd, 2e-6 * 1.0);
        }
        NEAR(sum, 1, 1e-12);

        QVERIFY(trim_effects(holdings.mid(0, 1), risk).isEmpty());
        QVERIFY(trim_effects(holdings, MarketAnalytics()).isEmpty());
        // A holding without a price has no weight and is left out; the others are scaled up.
        holdings[0].weight = std::nan("");
        const auto partial = trim_effects(holdings, risk);
        QCOMPARE(partial.size(), 2);
        NEAR(partial[0].weight + partial[1].weight, 1, 1e-12);
    }
};

QTEST_APPLESS_MAIN(TstPortfolioDecisions)
#include "tst_portfolio_decisions.moc"
