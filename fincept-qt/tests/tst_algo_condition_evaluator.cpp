// src/algo_engine/ConditionEvaluator: rules are three-valued. A condition whose data is missing is
// neither met nor not met, and only a rule that is definitely true may trigger an order.

#include "algo_engine/ConditionEvaluator.h"

#include <QTest>

using namespace fincept::algo;

namespace {

QVector<OhlcvCandle> bars(const QVector<double>& closes) {
    QVector<OhlcvCandle> out;
    for (const double c : closes) {
        OhlcvCandle b;
        b.open = b.close = c;
        b.high = c + 1;
        b.low = c - 1;
        b.volume = 100;
        out.append(b);
    }
    return out;
}

QJsonObject leaf(const QString& op, double value, int offset = 0) {
    return {{"indicator", "CLOSE"}, {"field", "value"}, {"operator", op}, {"value", value}, {"offset", offset}};
}
QJsonObject group(const QJsonArray& children, const QString& logic = "AND", bool negate = false) {
    return {{"children", children}, {"logic", logic}, {"negate", negate}};
}

// Closes 98 .. 102 in every test below.
const QJsonObject kTrue = leaf(">", 0);
const QJsonObject kFalse = leaf("<", 0);
const QJsonObject kOpen{
    {"indicator", "CLOSE"},        {"field", "value"},           {"operator", ">"},
    {"compare_mode", "indicator"}, {"compare_indicator", "SMA"}, {"compare_params", QJsonObject{{"period", 200}}},
    {"compare_field", "value"}};

enum class Is { False, True, Open };

Is ask(const QJsonArray& children, const QString& logic = "AND") {
    const auto window = bars({98, 99, 100, 101, 102});
    const auto r = ConditionEvaluator::evaluate_group(children, logic, window);
    const auto full = ConditionEvaluator::evaluate_group(children, logic, window, true);
    // Evaluating everything for a status display must not change the answer.
    if (r.triggered != full.triggered || r.unknown != full.unknown || (r.triggered && r.unknown))
        qFatal("inconsistent result");
    return r.triggered ? Is::True : r.unknown ? Is::Open : Is::False;
}

} // namespace

class TstAlgoConditionEvaluator : public QObject {
    Q_OBJECT

  private slots:
    void missing_data_under_a_not_does_not_trigger() {
        // NOT (CLOSE > SMA200) with 5 bars of history used to buy.
        QCOMPARE(ask({group({kOpen}, "AND", true)}), Is::Open);
        QCOMPARE(ask({group({group({kOpen}, "OR", true)}, "AND", true)}), Is::Open);
    }

    void truth_tables() {
        QCOMPARE(ask({kTrue}), Is::True);
        QCOMPARE(ask({kFalse}), Is::False);
        QCOMPARE(ask({kOpen}), Is::Open);

        QCOMPARE(ask({kTrue, kTrue}), Is::True);
        QCOMPARE(ask({kTrue, kFalse}), Is::False);
        QCOMPARE(ask({kTrue, kOpen}), Is::Open);
        QCOMPARE(ask({kOpen, kFalse}), Is::False); // whatever the data says, it cannot be true
        QCOMPARE(ask({kFalse, kOpen}), Is::False);

        QCOMPARE(ask({kFalse, kTrue}, "OR"), Is::True);
        QCOMPARE(ask({kOpen, kTrue}, "OR"), Is::True);
        QCOMPARE(ask({kTrue, kOpen}, "OR"), Is::True);
        QCOMPARE(ask({kFalse, kOpen}, "OR"), Is::Open);
        QCOMPARE(ask({kFalse, kFalse}, "OR"), Is::False);

        QCOMPARE(ask({group({kTrue}, "AND", true)}), Is::False);
        QCOMPARE(ask({group({kFalse}, "AND", true)}), Is::True);
        QCOMPARE(ask({group({kOpen, kFalse}, "AND", true)}), Is::True); // NOT false, however the open one ends
        QCOMPARE(ask({group({kOpen, kTrue}, "OR", true)}), Is::False);
        QCOMPARE(ask({group({kTrue, kFalse}, "AND"), kTrue}, "OR"), Is::True);
    }

    void a_group_without_rules_never_triggers() {
        QCOMPARE(ask({}), Is::Open);
        QCOMPARE(ask({group({}, "AND", true)}), Is::Open);
        QCOMPARE(ask({kTrue, group({})}), Is::Open);
        QCOMPARE(ask({kTrue, group({})}, "OR"), Is::True);
    }

    void operators_that_need_the_bar_before() {
        const auto start = bars({101, 102}); // the shortest history a price has a value for
        for (const char* op : {"crosses_above", "crosses_below", "rising", "falling"}) {
            const auto r = ConditionEvaluator::evaluate_group({leaf(op, 100)}, "AND", start);
            QVERIFY2(r.unknown && !r.triggered, op);
            QVERIFY(!r.details.first().error.isEmpty());
        }
        // "==" is met while the price sits on the level, crossed or not; off it, the bar before decides.
        QVERIFY(ConditionEvaluator::evaluate_group({leaf("==", 102)}, "AND", start).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group({leaf("==", 100)}, "AND", start).unknown);
        QCOMPARE(ask({leaf("==", 101.5)}), Is::True); // 101 -> 102 passed it
        QCOMPARE(ask({leaf("==", 100.5)}), Is::False);

        QCOMPARE(ask({leaf("crosses_above", 101.5)}), Is::True);
        QCOMPARE(ask({leaf("crosses_above", 100.5)}), Is::False);
        QCOMPARE(ask({leaf("crosses_below", 101.5)}), Is::False);
        QCOMPARE(ask({leaf("rising", 0)}), Is::True);
        QCOMPARE(ask({leaf("falling", 0)}), Is::False);
        QCOMPARE(ask({leaf(">", 98.5, 3)}), Is::True); // 99, the oldest bar with one before it
        QCOMPARE(ask({leaf(">", 0, 4)}), Is::Open);
        QCOMPARE(ask({leaf("rising", 0, 3)}), Is::Open);
    }

    void unknown_names() {
        QCOMPARE(ask({leaf("!=", 5)}), Is::Open);
        QCOMPARE(ask({group({leaf("!=", 5)}, "AND", true)}), Is::Open);
        QJsonObject nope = kTrue;
        nope["indicator"] = "NOPE";
        QCOMPARE(ask({group({nope}, "AND", true)}), Is::Open);
        nope = kTrue;
        nope["field"] = "nope";
        QCOMPARE(ask({group({nope}, "AND", true)}), Is::Open);
    }

    // Per-tick mode: the last bar is still forming, and "before" is the window at the quote before.
    void a_forming_bar_crosses_at_the_quote_that_crosses() {
        const QJsonArray up{leaf("crosses_above", 105)};
        const auto at = [](double price) { return bars({98, 99, 100, 101, price}); };
        const auto first = at(104);
        const QVector<OhlcvCandle> none;
        QVERIFY(ConditionEvaluator::evaluate_group(up, "AND", first, false, &none).unknown); // no quote before
        const auto second = at(105.5);
        QVERIFY(ConditionEvaluator::evaluate_group(up, "AND", second, false, &first).triggered);
        // The next quote of the same bar is above as well: that is no second crossing, although
        // the bar as a whole still stands above a level the bar before was under.
        const auto third = at(106);
        QVERIFY(!ConditionEvaluator::evaluate_group(up, "AND", third, false, &second).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group(up, "AND", third).triggered); // bar to bar it did cross
        // Back under and over again: a new one.
        const auto back = at(104.5);
        QVERIFY(!ConditionEvaluator::evaluate_group(up, "AND", back, false, &third).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group(up, "AND", at(105.2), false, &back).triggered);
        // The first quote of a new bar follows the last one of the old bar.
        const auto next_bar = bars({98, 99, 100, 101, 104.5, 105.1});
        QVERIFY(ConditionEvaluator::evaluate_group(up, "AND", next_bar, false, &back).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group({leaf("falling", 0)}, "AND", at(103), false, &back).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group({leaf("==", 104)}, "AND", at(103), false, &back).triggered);
        // Offsets count bars, not quotes.
        QVERIFY(ConditionEvaluator::evaluate_group({leaf("==", 101, 1)}, "AND", second, false, &first).triggered);
    }

    void both_operands_are_taken_from_the_quote_before() {
        // CLOSE crosses above the 5-bar average, which moves with the forming bar too.
        const QJsonArray rule{QJsonObject{{"indicator", "CLOSE"},
                                          {"field", "value"},
                                          {"operator", "crosses_above"},
                                          {"compare_mode", "indicator"},
                                          {"compare_indicator", "SMA"},
                                          {"compare_params", QJsonObject{{"period", 5}}},
                                          {"compare_field", "value"}}};
        const auto under = bars({110, 108, 106, 104, 105}); // average 106.6
        const auto over = bars({110, 108, 106, 104, 108});  // average 107.2
        QVERIFY(!ConditionEvaluator::evaluate_group(rule, "AND", under, false, &under).triggered);
        QVERIFY(ConditionEvaluator::evaluate_group(rule, "AND", over, false, &under).triggered);
        QVERIFY(!ConditionEvaluator::evaluate_group(rule, "AND", over, false, &over).triggered);
        // Inside groups as well.
        QVERIFY(ConditionEvaluator::evaluate_group({group(rule, "OR")}, "AND", over, false, &under).triggered);
    }

    void details_say_which_ones_stand_under_a_not() {
        const auto r = ConditionEvaluator::evaluate_group(
            {kTrue, group({kFalse, group({kTrue}, "AND", true)}, "AND", true)}, "AND", bars({98, 99}), true);
        QCOMPARE(r.details.size(), 3);
        QVERIFY(!r.details[0].negated);
        QVERIFY(r.details[1].negated);
        QVERIFY(!r.details[2].negated); // NOT of a NOT
        QVERIFY(r.triggered);
    }
};

QTEST_APPLESS_MAIN(TstAlgoConditionEvaluator)
#include "tst_algo_condition_evaluator.moc"
