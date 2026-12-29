// Colours and labels of the Surface Analytics views.

#include "screens/surface_analytics/SurfaceScale.h"

#include <QTest>

#include <limits>

using namespace fincept::surface;

class TstSurfaceScale : public QObject {
    Q_OBJECT
  private slots:
    void zero_is_the_middle_of_a_diverging_scale() {
        // A long option's theta: every value is a loss.
        QCOMPARE(surface_scale_pos(-0.40f, -0.40f, -0.02f, true), 0.0f);
        QVERIFY(surface_scale_pos(-0.02f, -0.40f, -0.02f, true) < 0.5f);
        QCOMPARE(surface_scale_pos(0.0f, -3.0f, 1.0f, true), 0.5f);
        QCOMPARE(surface_scale_pos(1.0f, -3.0f, 1.0f, true), 0.5f + 0.5f / 3.0f); // a third of the largest loss
        QCOMPARE(surface_scale_pos(0.0f, 0.0f, 0.0f, true), 0.5f);
    }

    void a_sequential_scale_spans_the_range() {
        QCOMPARE(surface_scale_pos(12.0f, 12.0f, 40.0f, false), 0.0f);
        QCOMPARE(surface_scale_pos(26.0f, 12.0f, 40.0f, false), 0.5f);
        QCOMPARE(surface_scale_pos(40.0f, 12.0f, 40.0f, false), 1.0f);
        QCOMPARE(surface_scale_pos(5.0f, 5.0f, 5.0f, false), 0.5f);
    }

    void decimals_follow_the_step() {
        QCOMPARE(surface_decimals(0.004, 1), 4); // gamma up to 0.02 in five steps
        QCOMPARE(surface_decimals(0.25, 1), 2);
        QCOMPARE(surface_decimals(2.5, 1), 1);
        QCOMPARE(surface_decimals(400.0, 1), 1);
        QCOMPARE(surface_decimals(400.0, 0), 0);
        QCOMPARE(surface_decimals(1e-30, 2), 9);
        QCOMPARE(surface_decimals(0.0, 2), 2);
        QCOMPARE(surface_decimals(std::numeric_limits<double>::quiet_NaN(), 2), 2);
    }

    void neighbouring_strikes_have_different_labels() {
        using Labels = std::vector<std::string>;
        QCOMPARE(surface_strike_labels({472.1f, 486.86f, 501.61f}, "$"), Labels({"$472", "$487", "$502"}));
        QCOMPARE(surface_strike_labels({97.5f, 100.0f, 102.5f}, "$"), Labels({"$97.5", "$100", "$102.5"}));
        QCOMPARE(surface_strike_labels({4.0f, 4.13f, 4.25f}, ""), Labels({"4", "4.13", "4.25"}));
        QCOMPARE(surface_strike_labels({100.0f}, "$"), Labels({"$100"}));
        QVERIFY(surface_strike_labels({}, "$").empty());
    }
};

QTEST_APPLESS_MAIN(TstSurfaceScale)
#include "tst_surface_scale.moc"
