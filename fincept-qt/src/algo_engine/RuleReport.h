#pragma once
// RuleReport — what an evaluation of a rule says, comparison by comparison: for the rule status of a
// deployment, a scan's matches and an alert's text. One reading for all of them, because a comparison
// under a NOT speaks for the rule when it is not met, and one without data speaks for nothing.

#include "algo_engine/AlgoEngineTypes.h"
#include "services/algo_trading/AlgoRuleLogic.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QVector>

namespace fincept::algo::report {

/// The comparisons of a rule tree, depth first: the order in which ConditionEvaluator lists its
/// details when it is asked for all of them.
inline QVector<QJsonObject> rule_leaves(const QJsonArray& nodes) {
    QVector<QJsonObject> out;
    for (const auto& value : nodes) {
        const QJsonObject node = value.toObject();
        if (node.contains(QStringLiteral("children")) ||
            node.value(QStringLiteral("type")).toString() == QLatin1String("group"))
            out += rule_leaves(node.value(QStringLiteral("children")).toArray());
        else
            out.append(node);
    }
    return out;
}

/// Does this comparison say what the rule wants of it?
inline bool holds(const ConditionResult& d) {
    return !d.unknown && d.met != d.negated;
}

/// "RSI(14) < 30", "not (Close > SMA(200))".
inline QString leaf_text(const QJsonObject& leaf, bool negated) {
    const QString text = services::algo::rules::condition_text(leaf);
    return negated ? QCoreApplication::translate("fincept::algo::report", "not (%1)").arg(text) : text;
}

/// The comparisons that made a rule true, for a match's text. `all` must come from an evaluation
/// with full details.
inline QStringList holding_texts(const QVector<QJsonObject>& leaves, const GroupEvalResult& all) {
    QStringList out;
    for (int i = 0; i < all.details.size() && i < leaves.size(); ++i)
        if (holds(all.details[i]))
            out << leaf_text(leaves[i], all.details[i].negated);
    return out;
}

/// Why a rule could not be decided: the first comparison without data, and what it is missing.
inline QString undecided_reason(const GroupEvalResult& result) {
    for (const auto& d : result.details)
        if (d.unknown)
            return d.error.isEmpty() ? d.indicator : QStringLiteral("%1: %2").arg(d.indicator, d.error);
    return {};
}

} // namespace fincept::algo::report
