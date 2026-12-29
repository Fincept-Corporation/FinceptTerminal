// src/services/agent_tasks/RunEconomics.h
//
// What agent runs cost and how often they succeed, by engine and model: the share that succeeds with
// the range it can really lie in, what one result costs with the failures paid for, what the failures
// cost, and which differences are more than chance.
//
// Two rules hold everywhere: dollars and credits are never added, and a cost nobody reported is
// unknown, not zero. Pure (Qt Core only), unit-tested by tests/tst_run_economics.cpp.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::agent_tasks::economics {

inline constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

enum class Outcome {
    Succeeded,
    Failed,
    Stopped, ///< cancelled, or cut off when the app closed: neither a success nor a failure
};

/// A run that is over.
struct FinishedRun {
    QString group{}; ///< engine and model, as shown
    Outcome outcome = Outcome::Failed;
    double cost = kUnknown;    ///< NaN = not reported
    bool credits = false;      ///< the cost is in credits, else in US dollars
    bool at_least = false;     ///< some of it was not reported: the cost is a lower bound
    double minutes = kUnknown; ///< time it worked
    QString error{};
};

/// The money of one unit.
struct Spending {
    double total = 0;
    double lost = 0;   ///< of it on runs that did not succeed
    int runs = 0;      ///< with a known cost
    int succeeded = 0; ///< of these
    bool at_least = false;
    /// What a result costs: all that was spent on these runs, failures included, for each that succeeded.
    double per_result() const { return succeeded > 0 ? total / succeeded : kUnknown; }
    double lost_share() const { return total > 0 ? lost / total : kUnknown; }
};

/// Cost of the single runs of a group, in one unit.
struct CostSpread {
    double low = kUnknown;
    double q1 = kUnknown;
    double median = kUnknown;
    double q3 = kUnknown;
    double high = kUnknown;
};

struct GroupStats {
    QString name{};
    int succeeded = 0;
    int failed = 0;
    int stopped = 0;
    Spending dollars;
    Spending credits;
    int cost_unknown = 0;
    CostSpread dollar_runs;
    CostSpread credit_runs;
    double median_minutes = kUnknown; ///< of the runs that succeeded

    int runs() const { return succeeded + failed + stopped; }
    int decided() const { return succeeded + failed; }
    double rate() const { return decided() > 0 ? double(succeeded) / decided() : kUnknown; }
};

struct RunEconomics {
    QVector<GroupStats> groups; ///< most runs first
    GroupStats all;
    QString common_error{}; ///< the most frequent one, numbers masked, when it came up more than once
    int common_error_runs = 0;
};
RunEconomics run_economics(const QVector<FinishedRun>& runs);

/// A fact about the runs, ready to be put into words. `weight` orders them, highest first.
struct RunCostFact {
    enum class Kind {
        FewRuns,          ///< n decided: too few to compare
        CheaperResult,    ///< a result costs a with name, b with other (same unit; credits says which)
        MoreReliable,     ///< name succeeds in a, other in b of its runs, by more than chance
        NoneMoreReliable, ///< the engines' rates differ by no more than chance; n of them compared
        Lost,             ///< b (unit: credits) went to runs without a result, a = its share
        CommonError,      ///< name came up in n of m failed runs
        CostUnknown,      ///< n of m runs did not report a cost; name = the groups
    };
    Kind kind = Kind::FewRuns;
    double weight = 0;
    double a = kUnknown;
    double b = kUnknown;
    int n = 0;
    int m = 0;
    bool credits = false;
    bool at_least = false;
    QString name{};
    QString other{};
};
QVector<RunCostFact> run_cost_facts(const RunEconomics& e);

} // namespace fincept::agent_tasks::economics
