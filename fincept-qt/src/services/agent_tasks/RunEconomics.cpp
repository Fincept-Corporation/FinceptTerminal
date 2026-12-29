#include "services/agent_tasks/RunEconomics.h"

#include "services/analytics/SeriesStats.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::agent_tasks::economics {

namespace {

constexpr int kRecMinDecided = 5; // before a group is compared with another
constexpr double kRecZ95 = 1.959963984540054;

CostSpread rec_spread(QVector<double> v) {
    std::sort(v.begin(), v.end());
    const auto at = [&v](double q) { return services::analytics::quantile_sorted(v, q); };
    return {at(0), at(0.25), at(0.5), at(0.75), at(1)};
}

/// What two failures of one kind have in common: the first line, with every number masked.
QString rec_error_kind(const QString& error) {
    static const QRegularExpression number(QStringLiteral("\\d+"));
    QString line = error.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    line.replace(number, QStringLiteral("#"));
    return line.left(120);
}

/// A group while its runs are being counted.
struct RecTally {
    GroupStats stats;
    QVector<double> dollars;
    QVector<double> credits;
    QVector<double> minutes;

    void add(const FinishedRun& r) {
        const bool won = r.outcome == Outcome::Succeeded;
        ++(won ? stats.succeeded : r.outcome == Outcome::Failed ? stats.failed : stats.stopped);
        if (won && std::isfinite(r.minutes) && r.minutes >= 0)
            minutes.append(r.minutes);
        if (!std::isfinite(r.cost) || r.cost < 0) {
            ++stats.cost_unknown;
            return;
        }
        Spending& s = r.credits ? stats.credits : stats.dollars;
        s.total += r.cost;
        s.lost += won ? 0 : r.cost;
        ++s.runs;
        s.succeeded += won ? 1 : 0;
        s.at_least = s.at_least || r.at_least;
        (r.credits ? credits : dollars).append(r.cost);
    }
    GroupStats finish() {
        stats.dollar_runs = rec_spread(dollars);
        stats.credit_runs = rec_spread(credits);
        stats.median_minutes = rec_spread(minutes).median;
        return stats;
    }
};

/// The best and the worst of `groups` differ by more than chance (two-sided, 5 %). The more groups there
/// are, the further apart luck alone puts the extremes: the bar rises with the number of pairs.
bool rec_apart(const GroupStats& x, const GroupStats& y, int groups) {
    static constexpr double kBar[] = {kRecZ95, 2.394, 2.638, 2.807, 2.935}; // 2, 3, 4, 5, 6 groups
    const double bar = groups <= 6 ? kBar[std::max(0, groups - 2)] : 3.1;
    const double n = x.decided();
    const double m = y.decided();
    const double p = (x.succeeded + y.succeeded) / (n + m);
    const double error = std::sqrt(p * (1 - p) * (1 / n + 1 / m));
    return error > 0 && std::abs(x.rate() - y.rate()) / error > bar;
}

} // namespace

RunEconomics run_economics(const QVector<FinishedRun>& runs) {
    RunEconomics e;
    QHash<QString, RecTally> tallies;
    RecTally all;
    QHash<QString, int> errors;
    for (const FinishedRun& r : runs) {
        RecTally& t = tallies[r.group];
        t.stats.name = r.group;
        t.add(r);
        all.add(r);
        if (r.outcome == Outcome::Failed && !r.error.trimmed().isEmpty())
            ++errors[rec_error_kind(r.error)];
    }
    e.all = all.finish();
    for (RecTally& t : tallies)
        e.groups.append(t.finish());
    std::sort(e.groups.begin(), e.groups.end(), [](const GroupStats& a, const GroupStats& b) {
        return a.runs() != b.runs() ? a.runs() > b.runs() : a.name < b.name;
    });
    for (auto it = errors.constBegin(); it != errors.constEnd(); ++it) {
        if (it.value() > 1 &&
            (it.value() > e.common_error_runs || (it.value() == e.common_error_runs && it.key() < e.common_error))) {
            e.common_error = it.key();
            e.common_error_runs = it.value();
        }
    }
    return e;
}

QVector<RunCostFact> run_cost_facts(const RunEconomics& e) {
    using Kind = RunCostFact::Kind;
    QVector<RunCostFact> out;
    const auto add = [&out](Kind kind, double weight) -> RunCostFact& {
        RunCostFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (e.all.runs() == 0)
        return out;
    if (e.all.decided() < kRecMinDecided)
        add(Kind::FewRuns, 95).n = e.all.decided();

    // What a result costs, where two groups pay in the same unit and have results to show.
    for (const bool credits : {false, true}) {
        const GroupStats* cheap = nullptr;
        const GroupStats* dear = nullptr;
        const auto money = [credits](const GroupStats& g) -> const Spending& {
            return credits ? g.credits : g.dollars;
        };
        for (const GroupStats& g : e.groups) {
            if (money(g).runs < kRecMinDecided || money(g).succeeded < 3)
                continue;
            if (!cheap || money(g).per_result() < money(*cheap).per_result())
                cheap = &g;
            if (!dear || money(g).per_result() > money(*dear).per_result())
                dear = &g;
        }
        // A lower bound says nothing against a dearer one: what is missing may turn it round.
        if (cheap && dear && cheap != dear && !money(*cheap).at_least &&
            money(*dear).per_result() >= 1.25 * money(*cheap).per_result()) {
            RunCostFact& f = add(Kind::CheaperResult, credits ? 78 : 80);
            f.credits = credits;
            f.name = cheap->name;
            f.a = money(*cheap).per_result();
            f.other = dear->name;
            f.b = money(*dear).per_result();
            f.at_least = money(*dear).at_least;
            break; // one statement; the lists show the rest
        }
    }

    const GroupStats* best = nullptr;
    const GroupStats* worst = nullptr;
    int compared = 0;
    for (const GroupStats& g : e.groups) {
        if (g.decided() < kRecMinDecided)
            continue;
        ++compared;
        if (!best || g.rate() > best->rate())
            best = &g;
        if (!worst || g.rate() < worst->rate())
            worst = &g;
    }
    if (compared >= 2) {
        if (rec_apart(*best, *worst, compared)) {
            RunCostFact& f = add(Kind::MoreReliable, 85);
            f.name = best->name;
            f.a = best->rate();
            f.other = worst->name;
            f.b = worst->rate();
        } else {
            add(Kind::NoneMoreReliable, 45).n = compared;
        }
    }

    const bool in_credits = e.all.credits.runs > e.all.dollars.runs;
    const Spending& spent = in_credits ? e.all.credits : e.all.dollars;
    if (spent.lost_share() >= 0.1) {
        RunCostFact& f = add(Kind::Lost, 60 + std::min(25.0, 50 * spent.lost_share()));
        f.a = spent.lost_share();
        f.b = spent.lost;
        f.credits = in_credits;
        f.at_least = spent.at_least;
    }
    if (e.common_error_runs >= 3 && e.common_error_runs >= 0.25 * e.all.failed) {
        RunCostFact& f = add(Kind::CommonError, 70);
        f.name = e.common_error;
        f.n = e.common_error_runs;
        f.m = e.all.failed;
    }
    if (e.all.cost_unknown >= 0.1 * e.all.runs()) {
        RunCostFact& f = add(Kind::CostUnknown, 50);
        f.n = e.all.cost_unknown;
        f.m = e.all.runs();
        QStringList names;
        for (const GroupStats& g : e.groups) {
            if (g.cost_unknown > 0)
                names.append(g.name);
        }
        f.name = names.mid(0, 3).join(QStringLiteral(", "));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const RunCostFact& a, const RunCostFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::agent_tasks::economics
