// VWAP of the charts drawn in the terminal: one session, never "since the first bar that happens to be loaded".

#include "ui/charts/ChartIndicators.h"

#include <QtTest>

#include <cmath>

using fincept::ui::indicators::previous_day;
using fincept::ui::indicators::vwap;

class TstChartIndicators : public QObject {
    Q_OBJECT
  private slots:
    void starts_again_with_the_session() {
        // Two days of three bars. Typical prices 100, 110, 120 and 200, 210, 240.
        const QVector<double> h{101, 111, 121, 201, 211, 241}, l{99, 109, 119, 199, 209, 239},
            c{100, 110, 120, 200, 210, 240}, v{1, 1, 2, 3, 1, 1};
        const auto day = vwap(h, l, c, v, {20000, 20000, 20000, 20001, 20001, 20001});
        QCOMPARE(day.price[0], 100.0);
        QCOMPARE(day.price[1], 105.0);
        QCOMPARE(day.price[2], 112.5);
        QCOMPARE(day.price[3], 200.0); // nothing of yesterday
        QCOMPARE(day.price[5], 210.0);
        // The same bars loaded without the first day give the same second day.
        const auto alone = vwap(h.mid(3), l.mid(3), c.mid(3), v.mid(3), {20001, 20001, 20001});
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(alone.price[i], day.price[i + 3]);
            QCOMPARE(alone.deviation[i], day.deviation[i + 3]);
        }
    }

    void deviation_is_the_weighted_one() {
        const QVector<double> p{100, 110, 120}, v{1, 1, 2};
        const auto r = vwap(p, p, p, v, {1, 1, 1});
        QCOMPARE(r.deviation[0], 0.0);
        QCOMPARE(r.deviation[1], 5.0);
        // Mean 112.5: (12.5Â² + 2.5Â² + 2Â·7.5Â²) / 4 = 68.75.
        QVERIFY(std::abs(r.deviation[2] - std::sqrt(68.75)) < 1e-12);
    }

    void no_volume_no_vwap() {
        const QVector<double> p{100, 110, 120};
        const auto r = vwap(p, p, p, {0, 5, 0}, {1, 1, 2});
        QVERIFY(std::isnan(r.price[0]));
        QCOMPARE(r.price[1], 110.0);
        QVERIFY(std::isnan(r.price[2])); // a new session without a trade yet
        QVERIFY(std::isnan(r.deviation[2]));
    }

    void pivots_come_from_the_day_before() {
        const QVector<int64_t> days{1, 1, 2, 2, 2, 3, 3};
        const QVector<double> h{50, 60, 12, 15, 14, 99, 98}, l{40, 45, 9, 10, 8, 90, 91}, c{44, 46, 10, 14, 11, 95, 96};
        // Whatever has happened today, and however much of it is loaded.
        for (int newest = 6; newest <= 7; ++newest) {
            const auto day = previous_day(days.mid(0, newest), h, l, c);
            QVERIFY(day.has_value());
            QCOMPARE(day->high, 15.0);
            QCOMPARE(day->low, 8.0);
            QCOMPARE(day->close, 11.0);
        }
        QVERIFY(!previous_day({3, 3}, {99, 98}, {90, 91}, {95, 96}).has_value());
        QVERIFY(!previous_day({}, {}, {}, {}).has_value());
    }

    void day_bars_have_none() {
        const QVector<double> p{100, 110};
        const auto r = vwap(p, p, p, {1, 1}, {});
        QCOMPARE(r.price.size(), 2);
        QVERIFY(std::isnan(r.price[0]) && std::isnan(r.price[1]));
        QVERIFY(vwap({}, {}, {}, {}, {}).price.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstChartIndicators)
#include "tst_chart_indicators.moc"
