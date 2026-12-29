// tst_arena_metrics.cpp
//
// The arena's leaderboard figures (services/alpha_arena/ArenaMetrics.h). A Sharpe ratio is shown per
// round with its error: scaled to a year, ten three-minute rounds of noise read as triple digits.

#include "services/alpha_arena/ArenaMetrics.h"

#include <QObject>
#include <QTest>

#include <cmath>
#include <limits>
#include <random>

using namespace fincept::arena;

namespace {

constexpr double kTamNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kTamThreeMinutes = 180000.0;

/// Equity after each of `rounds` returns drawn from N(mean, sd), one snapshot before the first.
QVector<QPointF> tam_run(std::mt19937& rng, int rounds, double mean, double sd, double spacing_ms = kTamThreeMinutes) {
    std::normal_distribution<double> draw(mean, sd);
    QVector<QPointF> out{QPointF(0, 10000)};
    for (int i = 1; i <= rounds; ++i)
        out.append(QPointF(i * spacing_ms, out.last().y() * (1 + draw(rng))));
    return out;
}

} // namespace

class TstArenaMetrics : public QObject {
    Q_OBJECT

  private slots:
    void return_and_drawdown() {
        const QVector<QPointF> s = {{0, 11000}, {1, 9900}, {2, 10500}};
        const auto p = compute_arena_performance(s, 10000, kTamNan);
        QCOMPARE(p.return_pct, 5.0);
        QVERIFY(std::abs(p.max_drawdown_pct - 10.0) < 1e-9);
        QCOMPARE(compute_arena_performance(s, 10000, 12000).return_pct, 20.0);
        QCOMPARE(compute_arena_performance({}, 10000, kTamNan).return_pct, 0.0);
        QCOMPARE(compute_arena_performance(s, 0, kTamNan).return_pct, 0.0);
    }

    void ten_rounds_say_nothing() {
        std::mt19937 rng(1);
        const auto p = compute_arena_performance(tam_run(rng, 10, 0, 0.002), 10000, kTamNan);
        QVERIFY(!p.sharpe_valid && !p.sharpe_stands_out());
        QCOMPARE(p.returns_used, 10);
        QVERIFY(compute_arena_performance(tam_run(rng, kArenaMinSharpeReturns, 0, 0.002), 10000, kTamNan).sharpe_valid);
        QVERIFY(!compute_arena_performance(tam_run(rng, kArenaMinSharpeReturns - 1, 0, 0.002), 10000, kTamNan)
                     .sharpe_valid);
    }

    void per_round_by_hand() {
        // +1 % and -0.5 % in turn, 24 times: mean 0.25 %, every return 0.75 % from it, so the sample
        // deviation is 0.75 % * sqrt(24 / 23).
        QVector<QPointF> s{QPointF(0, 10000)};
        for (int i = 0; i < 24; ++i)
            s.append(QPointF((i + 1) * kTamThreeMinutes, s.last().y() * (i % 2 == 0 ? 1.01 : 0.995)));
        const auto p = compute_arena_performance(s, 10000, kTamNan);
        QVERIFY(p.sharpe_valid);
        QVERIFY2(std::abs(p.sharpe - 1.0 / 3.0 / std::sqrt(24.0 / 23.0)) < 1e-9, qPrintable(QString::number(p.sharpe)));
        // No skew and a kurtosis of 1 leave an error of 1 / sqrt(n - 1).
        QVERIFY2(std::abs(p.sharpe_error - 1.0 / std::sqrt(23.0)) < 1e-9, qPrintable(QString::number(p.sharpe_error)));
        QVERIFY(!p.sharpe_stands_out()); // 0.33 with an error of 0.21
    }

    void the_length_of_a_round_does_not_change_it() {
        std::mt19937 a(2), b(2);
        const auto fast = compute_arena_performance(tam_run(a, 60, 0.0002, 0.002), 10000, kTamNan);
        const auto slow = compute_arena_performance(tam_run(b, 60, 0.0002, 0.002, 86400000.0), 10000, kTamNan);
        QCOMPARE(fast.sharpe, slow.sharpe);
        QCOMPARE(fast.sharpe_error, slow.sharpe_error);
        QVERIFY(std::abs(fast.sharpe) < 1); // annualised it would be up to 419 times that
    }

    void noise_rarely_stands_out_and_skill_does() {
        std::mt19937 rng(3);
        int lucky = 0, seen = 0;
        for (int i = 0; i < 600; ++i) {
            lucky += compute_arena_performance(tam_run(rng, 60, 0, 0.002), 10000, kTamNan).sharpe_stands_out();
            seen += compute_arena_performance(tam_run(rng, 60, 0.0012, 0.002), 10000, kTamNan).sharpe_stands_out();
        }
        QVERIFY2(lucky <= 45, qPrintable(QString::number(lucky))); // 5 % of 600 is 30
        QVERIFY2(seen >= 560, qPrintable(QString::number(seen)));
    }

    void a_flat_account_has_none() {
        QVector<QPointF> s;
        for (int i = 0; i < 40; ++i)
            s.append(QPointF(i * kTamThreeMinutes, 10000));
        QVERIFY(!compute_arena_performance(s, 10000, kTamNan).sharpe_valid);
    }
};

QTEST_APPLESS_MAIN(TstArenaMetrics)
#include "tst_arena_metrics.moc"
