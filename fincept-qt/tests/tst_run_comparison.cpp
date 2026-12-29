// RunComparison: what differs between two runs of one calculation.

#include "ui/widgets/RunComparison.h"

#include <QJsonArray>
#include <QtTest>

#include <cmath>

using namespace fincept::ui::result;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

class TstRunComparison : public QObject {
    Q_OBJECT
  private slots:
    void one_number_changed() {
        // An option at 20 % and at 22 % volatility.
        const QJsonObject a{{"spot", 100}, {"volatility", 0.20}, {"type", "call"}};
        const QJsonObject b{{"spot", 100}, {"volatility", 0.22}, {"type", "call"}};
        const QJsonObject ra{{"price", 10.45},
                             {"volatility", 0.20},
                             {"model", "bs"},
                             {"curve", QJsonArray{1, 2}},
                             {"greeks", QJsonObject{{"delta", 0.6368}, {"rho", 0.532}, {"theta", -6.41}}}};
        const QJsonObject rb{{"price", 11.21},
                             {"volatility", 0.22},
                             {"model", "bs"},
                             {"curve", QJsonArray{1, 3}},
                             {"greeks", QJsonObject{{"delta", 0.6329}, {"rho", 0.532}, {"theta", -6.80}}}};
        const RunComparison c = compare_runs(a, ra, b, rb);
        QVERIFY(c.worth_showing());
        QVERIFY(c.single());
        QCOMPARE(c.inputs.first().path, QStringLiteral("volatility"));
        NEAR(c.step(), 0.02, 1e-12);
        NEAR(c.round_step(), 0.01, 1e-12);
        QCOMPARE(c.figures.size(), 3); // the repeated input and the array are none
        QCOMPARE(c.unmoved, 1);
        QCOMPARE(c.figures[0].path, QStringLiteral("price")); // +7.3 %
        QCOMPARE(c.figures[1].path, QStringLiteral("greeks.theta"));
        NEAR(c.figures[0].percent(), 7.2727272727, 1e-9);
        NEAR(c.per(0, 0.01), 0.38, 1e-9);
        QVERIFY(std::isnan(c.per(9, 1)));
    }

    void several_or_text_inputs_have_no_step() {
        const QJsonObject r1{{"value", 1.0}};
        const QJsonObject r2{{"value", 2.0}};
        const RunComparison two = compare_runs({{"a", 1}, {"b", 1}}, r1, {{"a", 2}, {"b", 3}}, r2);
        QCOMPARE(two.inputs.size(), 2);
        QVERIFY(!two.single());
        QVERIFY(std::isnan(two.step()));
        QVERIFY(std::isnan(two.round_step()));
        const RunComparison text = compare_runs({{"type", "call"}}, r1, {{"type", "put"}}, r2);
        QVERIFY(text.worth_showing());
        QVERIFY(!text.single());
        const RunComparison gone = compare_runs({{"a", 1}, {"b", 1}}, r1, {{"a", 1}}, r2);
        QCOMPARE(gone.inputs.size(), 1);
        QVERIFY(gone.inputs.first().after.isUndefined());
    }

    void nothing_to_show() {
        const QJsonObject in{{"a", 1}};
        const QJsonObject r{{"value", 1.0}};
        QVERIFY(!compare_runs(in, r, in, r).worth_showing());                                 // run again
        QVERIFY(!compare_runs(in, r, {{"a", 2}}, r).worth_showing());                         // no effect
        QVERIFY(!compare_runs(in, r, {{"a", 2}}, QJsonObject{{"irr", 0.1}}).worth_showing()); // another calculation
        QVERIFY(!compare_runs({}, QJsonValue(), in, r).worth_showing());                      // the first run
        QVERIFY(
            !compare_runs(in, r, {{"b", 2}, {"c", 3}}, QJsonObject{{"value", 2.0}}).worth_showing()); // other inputs
        // Rounding noise of a solver.
        QVERIFY(!compare_runs(in, r, {{"a", 2}}, QJsonObject{{"value", 1.0 + 1e-13}}).worth_showing());
    }

    void secrets_are_left_out() {
        const RunComparison c = compare_runs({{"a", 1}, {"api_key", "one"}}, QJsonObject{{"v", 1.0}},
                                             {{"a", 2}, {"api_key", "two"}}, QJsonObject{{"v", 2.0}});
        QCOMPARE(c.inputs.size(), 1);
        QCOMPARE(c.inputs.first().path, QStringLiteral("a"));
    }

    void percentages_across_zero() {
        QVERIFY(std::isnan(FigureChange({"x", 0, 5}).percent()));
        QVERIFY(std::isnan(FigureChange({"x", -2, 5}).percent()));
        NEAR(FigureChange({"x", -2, -3}).percent(), 50, 1e-12);
        const RunComparison c = compare_runs({{"a", 1}}, QJsonObject{{"npv", -5}, {"irr", 0.08}}, {{"a", 2}},
                                             QJsonObject{{"npv", 12}, {"irr", 0.12}});
        QCOMPARE(c.figures.first().path, QStringLiteral("npv")); // a change of sign comes first
    }

    void round_steps() {
        const auto step = [](double before, double after) {
            return compare_runs({{"a", before}}, QJsonObject{{"v", 1}}, {{"a", after}}, QJsonObject{{"v", 2}})
                .round_step();
        };
        NEAR(step(0, 7), 5, 1e-12);
        NEAR(step(0, 100), 100, 1e-9);
        NEAR(step(0.05, 0.053), 0.001, 1e-12);
        NEAR(step(20, 10), 10, 1e-12);
    }

    void a_bare_number_is_a_figure() {
        const RunComparison c = compare_runs({{"a", 1}}, 4.0, {{"a", 2}}, 5.0);
        QVERIFY(c.worth_showing());
        QCOMPARE(c.figures.first().path, QString());
    }
};

QTEST_APPLESS_MAIN(TstRunComparison)
#include "tst_run_comparison.moc"
