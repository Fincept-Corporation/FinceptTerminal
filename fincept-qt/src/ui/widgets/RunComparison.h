#pragma once
// RunComparison — what a change of the inputs did: two runs of one calculation side by side. Which
// inputs differ, which figures moved and by how much, and, when a single number was changed, how much
// each figure moves per step of it.
//
// Pure (Qt Core only), unit-tested by tests/tst_run_comparison.cpp. Paths are dotted key paths from the
// root ("greeks.delta"). Series and tables are not compared: only single figures are.

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::ui::result {

struct InputChange {
    QString path{};
    QJsonValue before{};
    QJsonValue after{};
};

struct FigureChange {
    QString path{};
    double before = 0;
    double after = 0;
    double change() const { return after - before; }
    /// Percent of the figure before; NaN from zero, or across it.
    double percent() const;
};

struct RunComparison {
    QVector<InputChange> inputs;
    QVector<FigureChange> figures; ///< those that moved, the largest relative change first
    int unmoved = 0;               ///< figures that did not
    /// Exactly one number differs among the inputs: its change is what moved the figures.
    bool single() const;
    /// Size of that change; NaN otherwise.
    double step() const;
    /// Change of figure `i` per `unit` of the one input that changed, near this point; NaN otherwise.
    double per(int i, double unit) const;
    /// A round step of the size of the change: 0.02 -> 0.01, 7 -> 5, 100 -> 100.
    double round_step() const;
    bool worth_showing() const { return !inputs.isEmpty() && !figures.isEmpty(); }
};

/// Empty when the two are not the same calculation: other inputs or other figures.
RunComparison compare_runs(const QJsonObject& request_before, const QJsonValue& result_before,
                           const QJsonObject& request_after, const QJsonValue& result_after);

} // namespace fincept::ui::result
