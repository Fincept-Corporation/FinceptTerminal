// Unit tests for src/services/equity/SectorBenchmark (against the real market profiles) and the
// strength, seasonality and day-to-day return functions of EquityTechnicalMath (hand-computed series).

#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "services/equity/EquityTechnicalMath.h"
#include "services/equity/SectorBenchmark.h"

#include <QDateTime>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::services::equity;

namespace {

qint64 tss_day(int y, int m, int d) {
    return QDateTime(QDate(y, m, d), QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
}

tmath::Bars tss_bars(std::initializer_list<QPair<qint64, double>> closes) {
    tmath::Bars b;
    for (const auto& [t, c] : closes) {
        b.time << t;
        b.open << c;
        b.high << c;
        b.low << c;
        b.close << c;
        b.volume << 1.0;
    }
    return b;
}

QString tss_sector(const char* symbol, const char* currency, const char* sector, const char* industry = "") {
    return sector_benchmark(QLatin1String(symbol), QLatin1String(currency), QLatin1String(sector),
                            QLatin1String(industry))
        .symbol;
}

bool tss_near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

} // namespace

class TestEquityStrength : public QObject {
    Q_OBJECT
  private slots:
    void sector_series_of_the_share() {
        QCOMPARE(tss_sector("AAPL", "USD", "Technology", "Consumer Electronics"), QStringLiteral("XLK"));
        QCOMPARE(tss_sector("BRK-B", "USD", "Financial Services", "Insurance - Diversified"), QStringLiteral("XLF"));
        QCOMPARE(tss_sector("TSM", "USD", "Technology", "Semiconductors"), QStringLiteral("XLK"));
        QCOMPARE(tss_sector("HDFCBANK.NS", "INR", "Financial Services", "Banks - Regional"),
                 QStringLiteral("^NSEBANK"));
        QCOMPARE(tss_sector("BAJFINANCE.BO", "INR", "Financial Services", "Credit Services"),
                 QStringLiteral("NIFTY_FIN_SERVICE.NS"));
        QCOMPARE(tss_sector("MARUTI.NS", "INR", "Consumer Cyclical", "Auto Manufacturers"), QStringLiteral("^CNXAUTO"));
        QCOMPARE(tss_sector("ALV.DE", "EUR", "Financial Services", "Insurance - Diversified"),
                 QStringLiteral("EXH5.DE"));
        QCOMPARE(tss_sector("BNP.PA", "EUR", "Financial Services", "Banks - Regional"), QStringLiteral("EXV1.DE"));
        QCOMPARE(tss_sector("MC.PA", "EUR", "Consumer Cyclical", "Luxury Goods"), QStringLiteral("EXH7.DE"));
        QCOMPARE(tss_sector("SIE.DE", "EUR", "Industrials", "Specialty Industrial Machinery"),
                 QStringLiteral("EXH4.DE"));
        QCOMPARE(tss_sector("GALP.LS", "EUR", "Energy", "Oil & Gas Integrated"), QStringLiteral("EXH1.DE")); // Lisbon
        QCOMPARE(tss_sector("NTPC.NS", "INR", "Utilities", "Utilities - Independent Power Producers"),
                 QStringLiteral("^CNXENERGY"));
        QCOMPARE(tss_sector("7203.T", "JPY", "Consumer Cyclical", "Auto Manufacturers"), QStringLiteral("1622.T"));
        QCOMPARE(tss_sector("8306.T", "JPY", "Financial Services", "Banks - Diversified"), QStringLiteral("1631.T"));
        QCOMPARE(tss_sector("6758.T", "JPY", "Technology", "Consumer Electronics"), QStringLiteral("1625.T"));
        QCOMPARE(tss_sector("BHP.AX", "AUD", "Basic Materials", "Other Industrial Metals & Mining"),
                 QStringLiteral("^AXMJ"));
        QCOMPARE(tss_sector("RY.TO", "CAD", "Financial Services", "Banks - Diversified"), QStringLiteral("XFN.TO"));
        const auto apple =
            sector_benchmark(QStringLiteral("AAPL"), QStringLiteral("USD"), QStringLiteral("Technology"), {});
        QCOMPARE(apple.name(), QStringLiteral("Technology (XLK)"));
        QCOMPARE(apple.set_name(), QStringLiteral("S&P 500 sectors (SPDR ETFs)"));
    }

    void every_series_is_one_of_its_market() {
        // Whatever the sector: a series of the same money, or none.
        const char* sectors[] = {
            "Technology", "Financial Services", "Healthcare",  "Consumer Cyclical",      "Consumer Defensive", "Energy",
            "Utilities",  "Basic Materials",    "Real Estate", "Communication Services", "Industrials"};
        for (const char* s : sectors) {
            QVERIFY2(!tss_sector("AAPL", "USD", s).isEmpty(), s);
            QVERIFY2(!tss_sector("BHP.AX", "AUD", s).isEmpty(), s);
            for (const char* share : {"SHEL.L", "0700.HK", "005930.KS", "PETR4.SA", "NESN.SW"}) {
                const auto* venue = fincept::core::market::venue_for_symbol(QLatin1String(share));
                QVERIFY(venue);
                const QString series =
                    sector_benchmark(QLatin1String(share), venue->currency, QLatin1String(s), {}).symbol;
                const QString money = fincept::core::market::currency_for_symbol(series);
                QVERIFY2(series.isEmpty() || money.isEmpty() ||
                             money == fincept::core::market::major_currency(venue->currency),
                         qPrintable(QLatin1String(share) + QLatin1Char(' ') + series));
            }
        }
    }

    void no_series_is_no_series() {
        QVERIFY(tss_sector("TITAN.NS", "INR", "Consumer Cyclical", "Luxury Goods").isEmpty());
        QVERIFY(tss_sector("LT.NS", "INR", "Industrials", "Engineering & Construction").isEmpty());
        QVERIFY(tss_sector("SHEL.L", "GBp", "Energy", "Oil & Gas Integrated").isEmpty()); // its set is in euros
        QVERIFY(tss_sector("NESN.SW", "CHF", "Consumer Defensive", "Packaged Foods").isEmpty());
        QVERIFY(tss_sector("SHOP.TO", "CAD", "Healthcare").isEmpty()); // Toronto's set has no such fund
        QVERIFY(tss_sector("SPY", "USD", "").isEmpty());               // a fund has no sector
        QVERIFY(tss_sector("XYZ.L", "USD", "Technology").isEmpty());   // a dollar line in London
        QVERIFY(tss_sector("EXV3.DE", "EUR", "Technology").isEmpty()); // not against itself
    }

    void the_move_between_two_days() {
        // Friday 2 January, Monday 5, Wednesday 7 (no bar on Tuesday).
        const auto b =
            tss_bars({{tss_day(2026, 1, 2), 100.0}, {tss_day(2026, 1, 5), 110.0}, {tss_day(2026, 1, 7), 121.0}});
        QVERIFY(tss_near(tmath::return_between(b, tss_day(2026, 1, 2), tss_day(2026, 1, 7)), 0.21));
        QVERIFY(tss_near(tmath::return_between(b, tss_day(2026, 1, 6), tss_day(2026, 1, 7)),
                         0.10)); // Tuesday: Monday's close
        QVERIFY(
            std::isnan(tmath::return_between(b, tss_day(2026, 1, 5), tss_day(2026, 1, 8)))); // the series ends before
        QVERIFY(std::isnan(tmath::return_between(b, tss_day(2026, 1, 1), tss_day(2026, 1, 7)))); // and starts after
        QVERIFY(std::isnan(tmath::return_between({}, tss_day(2026, 1, 1), tss_day(2026, 1, 7))));
        const auto gap = tss_bars({{tss_day(2025, 1, 2), 100.0}, {tss_day(2026, 1, 5), 110.0}});
        QVERIFY(std::isnan(tmath::return_between(gap, tss_day(2025, 6, 2), tss_day(2026, 1, 5)))); // five months old
    }

    void around_an_event() {
        const auto b = tss_bars({{tss_day(2026, 1, 2), 100.0},
                                 {tss_day(2026, 1, 5), 110.0},
                                 {tss_day(2026, 1, 6), 99.0},
                                 {tss_day(2026, 1, 7), 120.0}});
        const auto weekday = tmath::move_around(b, QDate(2026, 1, 5), 1, 1);
        QCOMPARE(weekday.from, tss_day(2026, 1, 2));
        QCOMPARE(weekday.to, tss_day(2026, 1, 6));
        QVERIFY(tss_near(weekday.move, -0.01));
        const auto sunday = tmath::move_around(b, QDate(2026, 1, 4), 1, 1); // Monday is the first day that knows
        QCOMPARE(sunday.from, weekday.from);
        QVERIFY(std::isnan(tmath::move_around(b, QDate(2026, 1, 7), 1, 1).move)); // the day after is still to come
        QVERIFY(std::isnan(tmath::move_around(b, QDate(2026, 1, 2), 1, 1).move)); // nothing before
        QVERIFY(std::isnan(tmath::move_around(b, QDate(2026, 2, 2), 1, 1).move));
        QVERIFY(std::isnan(tmath::move_around(b, QDate(), 1, 1).move));
        QVERIFY(std::isnan(tmath::move_around({}, QDate(2026, 1, 5), 1, 1).move));
    }

    void strength_against_a_benchmark() {
        const auto share = tss_bars({{tss_day(2026, 1, 2), 50.0},
                                     {tss_day(2026, 1, 5), 60.0},
                                     {tss_day(2026, 1, 6), 60.0},
                                     {tss_day(2026, 1, 7), 66.0}});
        const auto index =
            tss_bars({{tss_day(2026, 1, 2), 100.0}, {tss_day(2026, 1, 5), 100.0}, {tss_day(2026, 1, 7), 110.0}});
        const auto line = tmath::relative_strength(share, index, tss_day(2026, 1, 5));
        QCOMPARE(line.time, (QVector<qint64>{tss_day(2026, 1, 5), tss_day(2026, 1, 7)})); // both have a bar
        QVERIFY(tss_near(line.value[0], 100.0));
        QVERIFY(tss_near(line.value[1], 100.0));                                          // +10 % against +10 %
        QVERIFY(tss_near(tmath::relative_strength(share, index, 0).value.last(), 120.0)); // 0.6 against 0.5
        QVERIFY(tmath::relative_strength(share, {}, 0).time.isEmpty());
    }

    void seasons() {
        // January: +10 %, −5 %, +3 %; February +2 % once, then a month without bars.
        const auto b = tss_bars({{tss_day(2022, 12, 30), 100.0},
                                 {tss_day(2023, 1, 10), 500.0}, // inside the month: does not count
                                 {tss_day(2023, 1, 31), 110.0},
                                 {tss_day(2023, 2, 28), 112.2},
                                 {tss_day(2023, 12, 29), 100.0},
                                 {tss_day(2024, 1, 31), 95.0},
                                 {tss_day(2024, 12, 31), 100.0},
                                 {tss_day(2025, 1, 31), 103.0},
                                 {tss_day(2025, 2, 14), 50.0}}); // still running
        const auto s = tmath::seasonality(b);
        QCOMPARE(s.months.size(), 12);
        QCOMPARE(s.first_year, 2023);
        QCOMPARE(s.last_year, 2025);
        const auto& january = s.months[0];
        QCOMPARE(january.years, 3);
        QCOMPARE(january.up, 2);
        QVERIFY(tss_near(january.mean, (0.10 - 0.05 + 0.03) / 3.0));
        QVERIFY(tss_near(january.median, 0.03));
        QVERIFY(tss_near(january.worst, -0.05) && tss_near(january.best, 0.10));
        QCOMPARE(s.months[1].years, 1); // 2025's February is not over
        QVERIFY(tss_near(s.months[1].median, 0.02));
        QCOMPARE(s.months[11].years, 0); // December has no November before it
        QVERIFY(std::isnan(s.months[11].mean));

        const auto two = tmath::seasonality(b, 1); // twelve months back from January 2025
        QCOMPARE(two.months[0].years, 1);
        QVERIFY(tss_near(two.months[0].mean, 0.03));
        QCOMPARE(two.first_year, 2025);
        QVERIFY(tmath::seasonality({}).months.isEmpty());
        QVERIFY(
            tmath::seasonality(tss_bars({{tss_day(2025, 1, 2), 1.0}, {tss_day(2025, 1, 3), 2.0}})).months.isEmpty());
    }

    void the_median_of_an_even_number() {
        const auto b = tss_bars({{tss_day(2022, 12, 30), 100.0},
                                 {tss_day(2023, 1, 31), 110.0},
                                 {tss_day(2023, 12, 29), 100.0},
                                 {tss_day(2024, 1, 31), 104.0},
                                 {tss_day(2024, 2, 1), 1.0}});
        const auto s = tmath::seasonality(b);
        QCOMPARE(s.months[0].years, 2);
        QVERIFY(tss_near(s.months[0].median, 0.07));
    }
};

QTEST_GUILESS_MAIN(TestEquityStrength)
#include "tst_equity_strength.moc"
