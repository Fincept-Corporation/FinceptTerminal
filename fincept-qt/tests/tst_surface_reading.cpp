// SurfaceReading: which reading a surface gets (none off made-up numbers), and the fetched yield surface in the
// form the yield curve page reads.

#include "screens/surface_analytics/SurfaceReading.h"
#include "services/analytics/YieldCurveMoves.h"

#include <QJsonObject>
#include <QtTest>

#include <cmath>

using namespace fincept::surface;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

// As fetched: maturities of the bonds behind six Treasury futures, newest day first.
YieldCurveData futures() {
    YieldCurveData d;
    d.maturities = {23, 50, 79, 115, 184, 306};
    d.time_labels = {"2026-12-24", "2026-12-23"};
    d.time_points = {0, 1};
    d.z = {{4.20f, 4.00f, 4.05f, 4.15f, 4.50f, 4.70f}, {4.10f, 3.95f, 4.00f, 4.10f, 4.45f, 4.65f}};
    return d;
}

} // namespace

class TstSurfaceReading : public QObject {
    Q_OBJECT
  private slots:
    void nothing_is_read_off_the_sample() {
        const QJsonArray curve = yield_curve_rows(futures());
        for (int t = 0; t <= static_cast<int>(ChartType::MonetaryPolicyPath); ++t) {
            QCOMPARE(reading_for(static_cast<ChartType>(t), {}, curve), SurfaceReading::Sample);
            // Whatever else is claimed about it.
            QCOMPARE(reading_for(static_cast<ChartType>(t), {false, true, true}, curve), SurfaceReading::Sample);
        }
    }

    void the_reading_that_suits() {
        const QJsonArray curve = yield_curve_rows(futures());
        const SurfaceOrigin imported{true, false, false};
        const SurfaceOrigin chain{true, true, false};
        const SurfaceOrigin history{true, false, true};
        QCOMPARE(reading_for(ChartType::Volatility, chain, {}), SurfaceReading::Odds);
        QCOMPARE(reading_for(ChartType::GammaSurface, chain, {}), SurfaceReading::Odds);
        QCOMPARE(reading_for(ChartType::LocalVolSurface, chain, {}), SurfaceReading::Odds);
        QCOMPARE(reading_for(ChartType::LiquidityHeatmap, chain, {}), SurfaceReading::Grid);
        QCOMPARE(reading_for(ChartType::ImpliedDividend, chain, {}), SurfaceReading::Grid);
        QCOMPARE(reading_for(ChartType::Volatility, imported, {}), SurfaceReading::Grid); // the user's own numbers
        QCOMPARE(reading_for(ChartType::YieldCurve, imported, curve), SurfaceReading::Curve);
        QCOMPARE(reading_for(ChartType::YieldCurve, imported, {}), SurfaceReading::Grid);
        QCOMPARE(reading_for(ChartType::Correlation, history, {}), SurfaceReading::Basket);
        QCOMPARE(reading_for(ChartType::VaR, history, {}), SurfaceReading::Basket);
        QCOMPARE(reading_for(ChartType::Correlation, imported, {}), SurfaceReading::Grid);
        QCOMPARE(reading_for(ChartType::StressTestPnL, history, {}), SurfaceReading::Grid);
        QCOMPARE(reading_for(ChartType::FXForwardPoints, imported, curve), SurfaceReading::Grid);
    }

    void whole_years_off_the_line_between() {
        const QJsonArray rows = yield_curve_rows(futures());
        QCOMPARE(rows.size(), 2);
        const QJsonObject o = rows.first().toObject();
        QCOMPARE(o.value("date").toString(), QStringLiteral("2026-12-24"));
        NEAR(o.value("month_24").toDouble(), 4.192592592592593, 1e-6);
        NEAR(o.value("month_36").toDouble(), 4.103703703703704, 1e-6);
        NEAR(o.value("month_60").toDouble(), 4.017241379310345, 1e-6);
        NEAR(o.value("month_84").toDouble(), 4.063888888888889, 1e-6);
        NEAR(o.value("month_120").toDouble(), 4.175362318840580, 1e-6);
        NEAR(o.value("month_240").toDouble(), 4.591803278688525, 1e-6);
        QVERIFY(!o.contains("month_12"));  // before the first point
        QVERIFY(!o.contains("month_360")); // after the last
        QCOMPARE(o.size(), 7);
    }

    void the_curve_page_reads_it() {
        namespace an = fincept::services::analytics;
        const an::CurveHistory h = an::curve_history(yield_curve_rows(futures()));
        QVERIFY(h.usable());
        QCOMPARE(h.years, (QVector<double>{2, 3, 5, 7, 10, 20}));
        QCOMPARE(h.days.last().date, QDate(2026, 12, 24)); // put in order
        NEAR(an::yield_at(h, 1, 10), 4.175362318840580, 1e-6);
        NEAR(an::yield_at(h, 0, 2), 4.10 - 0.15 / 27, 1e-6);
    }

    void curves_that_cannot_be_read() {
        QVERIFY(yield_curve_rows({}).isEmpty());
        YieldCurveData d = futures();
        d.time_labels.clear(); // an imported curve has no days
        QVERIFY(yield_curve_rows(d).isEmpty());
        d = futures();
        d.time_labels[1] = "yesterday";
        QVERIFY(yield_curve_rows(d).isEmpty());
        d = futures(); // 2 to 4 years: two whole maturities, no curve
        d.maturities = {23, 50};
        QVERIFY(yield_curve_rows(d).isEmpty());
        d = futures(); // a missing point: the line goes to the next one
        d.z[0][1] = std::nanf("");
        const QJsonObject o = yield_curve_rows(d).first().toObject();
        NEAR(o.value("month_60").toDouble(), 4.20 - 0.15 * 37 / 56, 1e-6);
        // Maturities it has are taken as they are.
        d.maturities = {24, 60, 84, 120, 240, 360};
        d.z = {{4.1f, 4.2f, 4.3f, 4.4f, 4.6f, 4.5f}, {4.0f, 4.1f, 4.2f, 4.3f, 4.5f, 4.4f}};
        NEAR(yield_curve_rows(d).first().toObject().value("month_360").toDouble(), 4.5, 1e-6);
    }
};

QTEST_APPLESS_MAIN(TstSurfaceReading)
#include "tst_surface_reading.moc"
