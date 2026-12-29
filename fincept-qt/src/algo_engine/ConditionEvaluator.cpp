// src/algo_engine/ConditionEvaluator.cpp
#include "algo_engine/ConditionEvaluator.h"

#include <QJsonObject>

#include <cmath>
#include <limits>

namespace fincept::algo {

using services::algo::ConditionDef;

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// A non-finite operand must fail every condition. std::isnan alone is not enough:
// std::isnan(inf) is false, so an ±inf indicator value (e.g. a % change against a
// zero reference price) satisfied `inf > threshold` and fired live entries. Every
// guard below tests this instead of std::isnan.
inline bool cond_non_finite(double v) {
    return !std::isfinite(v);
}

bool op_needs_prev(const QString& op) {
    return op == "crosses_above" || op == "crosses_below" || op == "rising" || op == "falling" ||
           // "==" is a level *touch*: it needs the previous sample to detect the
           // price passing through the target between two (polled) ticks.
           op == "==";
}
} // namespace

ConditionDef ConditionEvaluator::parse_condition(const QJsonObject& obj) {
    ConditionDef c;
    c.indicator = obj.value("indicator").toString();
    c.params = obj.value("params").toObject();
    c.field = obj.value("field").toString("value");
    c.op = obj.value("operator").toString(">");
    c.value = obj.value("value").toDouble(0);
    c.value2 = obj.value("value2").toDouble(0);
    c.compare_mode = obj.value("compare_mode").toString("value");
    c.compare_indicator = obj.value("compare_indicator").toString();
    c.compare_params = obj.value("compare_params").toObject();
    c.compare_field = obj.value("compare_field").toString("value");
    c.offset = obj.value("offset").toInt(0);
    c.compare_offset = obj.value("compare_offset").toInt(0);
    return c;
}

bool ConditionEvaluator::is_group_node(const QJsonObject& node) {
    return node.contains("children") || node.value("type").toString() == "group";
}

bool ConditionEvaluator::apply_comparison(double lhs, const QString& op, double rhs) {
    if (cond_non_finite(lhs) || cond_non_finite(rhs))
        return false;
    if (op == ">")
        return lhs > rhs;
    if (op == "<")
        return lhs < rhs;
    if (op == ">=")
        return lhs >= rhs;
    if (op == "<=")
        return lhs <= rhs;
    if (op == "==")
        return std::abs(lhs - rhs) < 1e-8;
    return false;
}

bool ConditionEvaluator::apply_crossing(double curr, double prev, double target_curr, double target_prev,
                                        const QString& op) {
    if (cond_non_finite(curr) || cond_non_finite(prev) || cond_non_finite(target_curr) ||
        cond_non_finite(target_prev))
        return false;
    if (op == "crosses_above")
        return prev <= target_prev && curr > target_curr;
    if (op == "crosses_below")
        return prev >= target_prev && curr < target_curr;
    return false;
}

double ConditionEvaluator::operand_value(const QString& indicator, const QJsonObject& params, const QString& field,
                                         int offset, const QVector<OhlcvCandle>& candles, QString* error) {
    if (offset < 0)
        offset = 0;
    QVector<OhlcvCandle> window = candles;
    if (offset > 0) {
        if (offset >= candles.size()) {
            if (error)
                *error = QStringLiteral("insufficient data for offset %1").arg(offset);
            return kNaN;
        }
        window = candles.mid(0, candles.size() - offset);
    }
    auto r = IndicatorEngine::compute(indicator, window, params, field);
    if (!r.valid) {
        if (error)
            *error = r.error;
        return kNaN;
    }
    // Single choke point for every operand: a non-finite indicator value is a data
    // defect, not a tradeable level. Normalise it to NaN + an error so no operator
    // downstream can compare against ±inf.
    const double v = r.current.value(field, kNaN);
    if (cond_non_finite(v)) {
        if (error)
            *error = QStringLiteral("%1 produced a non-finite value").arg(indicator);
        return kNaN;
    }
    return v;
}

ConditionResult ConditionEvaluator::evaluate_single(const ConditionDef& condition, const QVector<OhlcvCandle>& candles,
                                                    const QVector<OhlcvCandle>* previous) {

    ConditionResult result;
    result.indicator = condition.indicator;
    result.field = condition.field;
    result.op = condition.op;

    // Without its data a condition is neither met nor not met: "not met" would count as met under a NOT.
    const auto undecided = [&result](const QString& why) {
        result.unknown = true;
        result.error = why;
        return result;
    };

    const bool needs_prev = op_needs_prev(condition.op);
    // The sample before: the same operand at the quote before, or one bar further back.
    const QVector<OhlcvCandle>& prev_candles = previous ? *previous : candles;
    const int prev_step = previous ? 0 : 1;

    QString err;
    double lhs_curr =
        operand_value(condition.indicator, condition.params, condition.field, condition.offset, candles, &err);
    if (!err.isEmpty())
        return undecided(err);
    result.computed_value = lhs_curr;

    QString prev_err; // the sample before is missing
    double lhs_prev = needs_prev ? operand_value(condition.indicator, condition.params, condition.field,
                                                 condition.offset + prev_step, prev_candles, &prev_err)
                                 : kNaN;

    double rhs_curr, rhs_prev;
    if (condition.compare_mode == "indicator") {
        rhs_curr = operand_value(condition.compare_indicator, condition.compare_params, condition.compare_field,
                                 condition.compare_offset, candles, &err);
        if (!err.isEmpty())
            return undecided(err);
        rhs_prev = needs_prev
                       ? operand_value(condition.compare_indicator, condition.compare_params, condition.compare_field,
                                       condition.compare_offset + prev_step, prev_candles, &prev_err)
                       : kNaN;
    } else {
        rhs_curr = condition.value;
        rhs_prev = condition.value;
    }
    result.target_value = rhs_curr;

    // "==" alone can do without the sample before: when the level is met right now.
    if (!prev_err.isEmpty() && condition.op != "==")
        return undecided(prev_err);

    if (condition.op == "crosses_above" || condition.op == "crosses_below") {
        result.met = apply_crossing(lhs_curr, lhs_prev, rhs_curr, rhs_prev, condition.op);
    } else if (condition.op == "rising") {
        result.met = lhs_curr > lhs_prev;
    } else if (condition.op == "falling") {
        result.met = lhs_curr < lhs_prev;
    } else if (condition.op == "between") {
        result.met = !cond_non_finite(lhs_curr) && lhs_curr >= condition.value && lhs_curr <= condition.value2;
        result.target_value = condition.value2;
    } else if (condition.op == "==") {
        // Level touch / equality cross. A live price polled every few seconds skips
        // the exact value (280.35 → 280.45 never equals 280.40), so plain float ==
        // never fires. Instead, trigger when the operands meet OR cross between the
        // previous and current sample — i.e. lhs−rhs is ~0 now, or changed sign
        // since the last sample (passed through equality, from either direction).
        double tol = std::abs(rhs_curr) * 1e-7;
        if (tol < 1e-9)
            tol = 1e-9;
        const double curr_diff = lhs_curr - rhs_curr;
        const double prev_diff = lhs_prev - rhs_prev;
        if (std::abs(curr_diff) <= tol)
            result.met = true; // sitting on the level (within float tolerance)
        else if (!prev_err.isEmpty())
            return undecided(prev_err); // it may have crossed since the last sample
        else
            result.met = (prev_diff < 0) != (curr_diff < 0); // crossed through the level since the last sample
    } else if (condition.op == ">" || condition.op == "<" || condition.op == ">=" || condition.op == "<=") {
        result.met = apply_comparison(lhs_curr, condition.op, rhs_curr);
    } else {
        return undecided(QStringLiteral("Unknown operator '%1'").arg(condition.op));
    }

    return result;
}

GroupEvalResult ConditionEvaluator::evaluate_group(const QJsonArray& children, const QString& logic,
                                                   const QVector<OhlcvCandle>& candles, bool full_details,
                                                   const QVector<OhlcvCandle>* previous) {

    GroupEvalResult group;
    group.logic = logic;

    if (children.isEmpty()) {
        group.unknown = true; // no rule at all: never true, under a NOT either
        return group;
    }

    // Three-valued: one definite false settles an AND, one definite true settles an OR. Otherwise a
    // condition without data leaves the group open, and only a definite true triggers.
    const bool is_and = (logic.toUpper() != "OR"); // default AND
    bool settled = false;
    bool any_unknown = false;

    for (const auto& val : children) {
        const QJsonObject node = val.toObject();

        bool met;
        bool unknown;
        if (is_group_node(node)) {
            auto sub = evaluate_group(node.value("children").toArray(),
                                      node.value("logic").toString(node.value("op").toString("AND")), candles,
                                      full_details, previous);
            const bool negate = node.value("negate").toBool(false);
            unknown = sub.unknown;
            met = !unknown && sub.triggered != negate;
            for (auto& d : sub.details) { // flatten nested detail for reporting
                d.negated = d.negated != negate;
                group.details.append(d);
            }
        } else {
            auto cond = parse_condition(node);
            auto r = evaluate_single(cond, candles, previous);
            group.details.append(r);
            unknown = r.unknown;
            met = r.met;
        }

        any_unknown = any_unknown || unknown;
        if (!unknown && met != is_and) {
            settled = true;
            if (!full_details)
                break; // short-circuit
        }
    }

    group.triggered = settled ? !is_and : is_and && !any_unknown;
    group.unknown = !settled && any_unknown;
    return group;
}

} // namespace fincept::algo
