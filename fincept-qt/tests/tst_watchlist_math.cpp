// Unit tests for src/screens/watchlist/WatchlistMath.h: which daily returns of two symbols belong
// together, and how large a tile is when market caps are in several currencies.

#include "screens/watchlist/WatchlistMath.h"

#include <QDate>
#include <QDateTime>
#include <QTest>
#include <QTimeZone>

#include <cmath>
#include <optional>

using namespace fincept::screens;
using fincept::services::HistoryPoint;

namespace {

using TwmBars = QVector<HistoryPoint>;

/// Daily bars of the trading days from `first` on, one per close, stamped at midnight in `zone`.
/// `weekends`: a market that never closes.
TwmBars twm_bars(const char* zone, QDate first, const QVector<double>& closes, bool weekends = false) {
    TwmBars out;
    QDate day = first;
    for (const double close : closes) {
        while (!weekends && day.dayOfWeek() > 5)
            day = day.addDays(1);
        HistoryPoint p;
        p.timestamp = QDateTime(day, QTime(0, 0), QTimeZone(zone)).toSecsSinceEpoch();
        p.close = close;
        out.append(p);
        day = day.addDays(1);
    }
    return out;
}

/// Closes from 100 on that move by each of `steps` (log returns), over and over.
QVector<double> twm_closes(const QVector<double>& steps, int days) {
    QVector<double> out{100.0};
    while (out.size() < days)
        out.append(out.last() * std::exp(steps.at((out.size() - 1) % steps.size())));
    return out;
}

double twm_pair(const TwmBars& a, const TwmBars& b, int window = 365, int least = 15) {
    return watchlist_correlation({QStringLiteral("A"), QStringLiteral("B")},
                                 {{QStringLiteral("A"), a}, {QStringLiteral("B"), b}}, window, least)
        .at(0)
        .at(1);
}

const QDate kTwmMonday(2026, 1, 5);
// Seven steps, so that a series moved by one day is no longer in step with itself.
const QVector<double> kTwmSteps{0.03, -0.01, 0.02, -0.04, 0.01, 0.05, -0.03};

} // namespace

class TstWatchlistMath : public QObject {
    Q_OBJECT
  private slots:
    void the_same_moves_on_the_same_days_correlate_on_every_exchange() {
        const auto closes = twm_closes(kTwmSteps, 60);
        const auto new_york = twm_bars("America/New_York", kTwmMonday, closes);
        for (const char* zone : {"Europe/Berlin", "Asia/Kolkata", "Asia/Tokyo", "Australia/Sydney", "Pacific/Auckland",
                                 "Europe/London", "America/Sao_Paulo", "UTC"})
            QVERIFY2(std::abs(twm_pair(new_york, twm_bars(zone, kTwmMonday, closes)) - 1.0) < 1e-9, zone);
    }

    void a_day_apart_is_not_the_same_day() {
        const auto closes = twm_closes(kTwmSteps, 60);
        const auto later = twm_bars("Europe/Berlin", kTwmMonday.addDays(1), closes);
        QVERIFY(twm_pair(twm_bars("America/New_York", kTwmMonday, closes), later) < 0.5);
    }

    void returns_run_between_the_days_both_traded() {
        // Bitcoin moves on every calendar day; the share only trades on weekdays, always at the level
        // of bitcoin. Friday to Monday is one move for both: they are the same asset.
        const auto daily = twm_closes(kTwmSteps, 70);
        const auto coin = twm_bars("UTC", kTwmMonday, daily, true);
        TwmBars share;
        for (int i = 0; i < daily.size(); ++i)
            if (const QDate day = kTwmMonday.addDays(i); day.dayOfWeek() <= 5)
                share += twm_bars("America/New_York", day, {daily.at(i)});
        QCOMPARE(share.size(), 50);
        QVERIFY(std::abs(twm_pair(coin, share) - 1.0) < 1e-9);
    }

    void by_hand() {
        // Returns of A: 1, 2, 3 %; of B: 2, 1, 3 %. Deviations from the mean of 2 %: -1, 0, 1 and
        // 0, -1, 1; products add up to 1, squares to 2 and 2: 1 / 2.
        const auto a = twm_bars("UTC", kTwmMonday, twm_closes({0.01, 0.02, 0.03}, 4));
        const auto b = twm_bars("UTC", kTwmMonday, twm_closes({0.02, 0.01, 0.03}, 4));
        QVERIFY(std::abs(twm_pair(a, b, 365, 3) - 0.5) < 1e-9);
        QVERIFY(std::isnan(twm_pair(a, b, 365, 4))); // three returns, four wanted
    }

    void only_the_window_counts() {
        // 8 days that agree, then 21 that are opposite; the last 28 calendar days hold the last 20.
        QVector<double> a_steps, b_steps;
        for (int i = 0; i < 29; ++i) {
            a_steps << kTwmSteps.at(i % 7);
            b_steps << (i < 8 ? 1 : -1) * kTwmSteps.at(i % 7);
        }
        const auto a = twm_bars("UTC", kTwmMonday, twm_closes(a_steps, 30));
        const auto b = twm_bars("UTC", kTwmMonday, twm_closes(b_steps, 30));
        QVERIFY(std::abs(twm_pair(a, b, 28) + 1.0) < 1e-9);
        QVERIFY(twm_pair(a, b) > -0.99);
    }

    void the_diagonal_and_what_cannot_be_said() {
        const auto closes = twm_closes(kTwmSteps, 40);
        const QStringList names{QStringLiteral("A"), QStringLiteral("NEW"), QStringLiteral("FLAT"),
                                QStringLiteral("NONE")};
        const auto m = watchlist_correlation(
            names,
            {{names[0], twm_bars("UTC", kTwmMonday, closes)},
             {names[1], twm_bars("UTC", kTwmMonday.addDays(49), closes.mid(0, 5))}, // listed five days ago
             {names[2], twm_bars("UTC", kTwmMonday, QVector<double>(40, 10.0))}},
            365);
        QCOMPARE(m[0][0], 1.0);
        for (int i = 1; i < names.size(); ++i) {
            QVERIFY2(std::isnan(m[i][i]), qPrintable(names[i]));
            QVERIFY2(std::isnan(m[0][i]) && std::isnan(m[i][0]), qPrintable(names[i]));
        }
    }

    void the_running_day_counts_once() {
        const auto closes = twm_closes(kTwmSteps, 40);
        auto twice = twm_bars("UTC", kTwmMonday, closes);
        auto early = twice.last(); // the same day at an earlier price
        early.close *= 1.2;
        twice.insert(twice.size() - 1, early);
        QVERIFY(std::abs(twm_pair(twice, twm_bars("UTC", kTwmMonday, closes)) - 1.0) < 1e-9);
    }

    void sizes_are_compared_in_one_currency() {
        const auto usd = [](double cap, const QString& ccy) -> std::optional<double> {
            if (ccy == QLatin1String("USD"))
                return cap;
            return ccy == QLatin1String("EUR") ? std::optional<double>(cap * 1.1) : std::nullopt;
        };
        const auto s = map_sizes({{3e12, QStringLiteral("USD")},
                                  {2e11, QStringLiteral("EUR")},
                                  {4e13, QStringLiteral("JPY")}, // no rate: not 13 times the largest
                                  {},
                                  {5e10, QString()}},
                                 usd);
        QCOMPARE(s.weight.at(0), 3e12);
        QVERIFY(std::abs(s.weight.at(1) - 2.2e11) < 1.0);
        for (int i = 2; i < 5; ++i)
            QCOMPARE(s.weight.at(i), s.weight.at(1)); // the smallest that is known
        QCOMPARE(s.without_cap, 1);
        QCOMPARE(s.without_rate, 2);
        QCOMPARE(s.currencies, QStringList{QStringLiteral("JPY")});
    }

    void without_any_rate_every_tile_is_the_same() {
        const auto s = map_sizes({{4e13, QStringLiteral("JPY")}, {1e9, QStringLiteral("INR")}},
                                 [](double, const QString&) { return std::optional<double>(); });
        QCOMPARE(s.weight, (QVector<double>{1.0, 1.0}));
        QCOMPARE(s.without_rate, 2);
        QVERIFY(map_sizes({}, [](double, const QString&) { return std::optional<double>(); }).weight.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstWatchlistMath)
#include "tst_watchlist_math.moc"
