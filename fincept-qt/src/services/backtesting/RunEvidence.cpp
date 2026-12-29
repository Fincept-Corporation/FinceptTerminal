#include "services/backtesting/RunEvidence.h"

#include <QDateTime>
#include <QMap>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::backtest {

namespace {

constexpr int kRevMinPairs = 20;   // returns before anything is measured
constexpr double kRevAsOne = 0.95; // correlation from which two runs are one strategy
constexpr double kRevRare = 0.05;  // "more than luck" starts here

/// Inverse of the standard normal distribution (bisection: it is called a handful of times).
double rev_normal_quantile(double p) {
    double lo = -12;
    double hi = 12;
    for (int i = 0; i < 100; ++i) {
        const double mid = (lo + hi) / 2;
        (analytics::normal_cdf(mid) < p ? lo : hi) = mid;
    }
    return (lo + hi) / 2;
}

/// The mean of a record whose returns follow each other is known less well than its length suggests:
/// by √((1 + r) / (1 − r)) for a correlation r from one return to the next (Lo 2002).
analytics::SharpeEvidence rev_widen(analytics::SharpeEvidence e, double factor) {
    if (e.n == 0 || !(factor > 1))
        return e;
    e.error *= factor;
    e.above_zero = analytics::normal_cdf(e.sharpe / e.error);
    if (std::isfinite(e.years_needed)) {
        const double one = e.years / e.n; // a single return
        e.years_needed = one + (e.years_needed - one) * factor * factor;
    }
    return e;
}

/// The factor for rev_widen(); 1 when the returns do not follow each other by more than chance.
double rev_repeat_factor(const QVector<double>& r, double* repeat, bool* repeats) {
    const qsizetype n = r.size();
    const double rho = analytics::correlation(r.mid(1), r.mid(0, n - 1), kRevMinPairs);
    const bool more = std::isfinite(rho) && rho > 2 / std::sqrt(double(n - 1));
    if (repeat)
        *repeat = rho;
    if (repeats)
        *repeats = more;
    return more ? std::sqrt((1 + std::min(rho, 0.95)) / (1 - std::min(rho, 0.95))) : 1;
}

double rev_per_period(double yearly, double periods_per_year) {
    return std::isfinite(yearly) && yearly > -1 ? std::pow(1 + yearly, 1 / periods_per_year) - 1 : 0;
}

RunOutcome rev_outcome(const QVector<double>& r, double years, double periods_per_year, double risk_free) {
    RunOutcome o;
    double level = 1;
    double high = 1;
    o.max_drawdown = 0;
    for (double v : r) {
        level = std::max(0.0, level * (1 + v));
        high = std::max(high, level);
        o.max_drawdown = std::min(o.max_drawdown, level / high - 1);
    }
    o.total = level - 1;
    if (years >= 1)
        o.annual = std::pow(level, 1 / years) - 1;
    const double sd = analytics::stdev(r);
    o.volatility = sd * std::sqrt(periods_per_year);
    if (sd > 1e-12)
        o.sharpe =
            (analytics::mean(r) - rev_per_period(risk_free, periods_per_year)) / sd * std::sqrt(periods_per_year);
    return o;
}

/// The last positive value of each UTC day.
QMap<QDate, double> rev_daily(const ComparedRun& run) {
    QMap<QDate, double> out;
    const qsizetype n = std::min(run.t.size(), run.equity.size());
    for (qsizetype i = 0; i < n; ++i) {
        const double v = run.equity.at(i);
        if (std::isfinite(run.t.at(i)) && std::isfinite(v) && v > 0)
            out.insert(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(run.t.at(i)), QTimeZone::UTC).date(), v);
    }
    return out;
}

} // namespace

// ── One run ──────────────────────────────────────────────────────────────────

double lucky_best(int tries, int returns, double periods_per_year) {
    if (tries < 2 || returns < 2 || !(periods_per_year > 0))
        return kNoEvidence;
    constexpr double kEuler = 0.5772156649015329;
    constexpr double kE = 2.718281828459045;
    const double highest =
        (1 - kEuler) * rev_normal_quantile(1 - 1.0 / tries) + kEuler * rev_normal_quantile(1 - 1 / (tries * kE));
    return highest * std::sqrt(periods_per_year / (returns - 1));
}

double lucky_best_chance(const analytics::SharpeEvidence& e, int tries) {
    return e.n > 0 && tries > 0 ? 1 - std::pow(e.above_zero, tries) : kNoEvidence;
}

RunEvidence run_evidence(const QVector<double>& returns, const QVector<double>& benchmark, double risk_free,
                         double periods_per_year) {
    RunEvidence e;
    if (!(periods_per_year > 0))
        return e;
    const double cash = rev_per_period(risk_free, periods_per_year);
    QVector<double> excess;
    QVector<double> active;
    // The first bar has nothing to be a return from.
    for (qsizetype i = 1; i < returns.size(); ++i) {
        const double r = returns.at(i);
        if (!std::isfinite(r))
            continue;
        excess.append(r - cash);
        const double from = benchmark.value(i - 1, kNoEvidence);
        const double to = benchmark.value(i, kNoEvidence);
        if (r > -1 && from > 0 && to > 0)
            active.append(std::log1p(r) - std::log(to / from));
    }
    e.returns = static_cast<int>(excess.size());
    const double widen = rev_repeat_factor(excess, &e.repeat, &e.repeats);
    e.over_cash = rev_widen(analytics::sharpe_evidence(excess, periods_per_year), widen);
    e.over_benchmark =
        rev_widen(analytics::sharpe_evidence(active, periods_per_year), rev_repeat_factor(active, nullptr, nullptr));
    e.lucky_10 = widen * lucky_best(10, e.returns, periods_per_year);
    e.lucky_100 = widen * lucky_best(100, e.returns, periods_per_year);
    return e;
}

// ── Several runs ─────────────────────────────────────────────────────────────

RunComparison compare_runs(const QVector<ComparedRun>& runs, int baseline, double risk_free) {
    RunComparison c;
    if (runs.size() < 2)
        return c;
    QVector<QMap<QDate, double>> daily;
    daily.reserve(runs.size());
    for (const ComparedRun& run : runs)
        daily.append(rev_daily(run));
    QVector<QDate> days;
    for (auto it = daily.first().constKeyValueBegin(); it != daily.first().constKeyValueEnd(); ++it) {
        const QDate day = it->first;
        if (std::all_of(daily.cbegin(), daily.cend(), [&day](const QMap<QDate, double>& m) { return m.contains(day); }))
            days.append(day);
    }
    c.returns = std::max(0, static_cast<int>(days.size()) - 1);
    if (c.returns == 0)
        return c;
    c.from = days.first();
    c.to = days.last();
    const double years = c.from.daysTo(c.to) / 365.25;
    c.periods_per_year = c.returns / years;
    if (c.returns < kRevMinPairs)
        return c;

    QVector<QVector<double>> r;
    for (const QMap<QDate, double>& m : std::as_const(daily)) {
        QVector<double> own;
        own.reserve(c.returns);
        for (qsizetype i = 1; i < days.size(); ++i)
            own.append(m.value(days.at(i)) / m.value(days.at(i - 1)) - 1);
        c.runs.append(rev_outcome(own, years, c.periods_per_year, risk_free));
        r.append(own);
    }
    QVector<double> mix(c.returns, 0.0);
    for (const QVector<double>& own : std::as_const(r)) {
        for (int i = 0; i < c.returns; ++i)
            mix[i] += own.at(i) / static_cast<double>(r.size());
    }
    c.mix = rev_outcome(mix, years, c.periods_per_year, risk_free);
    c.correlation = analytics::correlation_matrix(r, kRevMinPairs);
    c.average_correlation = analytics::average_correlation(c.correlation);
    c.effective_count = analytics::effective_count(c.correlation, c.returns);
    for (int k = 0; k < static_cast<int>(r.size()); ++k) {
        QVector<double> lead;
        if (k != baseline && baseline >= 0 && baseline < r.size()) {
            for (int i = 0; i < c.returns; ++i)
                lead.append(std::log1p(r.at(k).at(i)) - std::log1p(r.at(baseline).at(i)));
        }
        c.versus_baseline.append(
            rev_widen(analytics::sharpe_evidence(lead, c.periods_per_year), rev_repeat_factor(lead, nullptr, nullptr)));
    }
    return c;
}

// ── What is worth saying ─────────────────────────────────────────────────────

QVector<RunFact> run_facts(const RunEvidence& e, bool synthetic) {
    using Kind = RunFact::Kind;
    QVector<RunFact> out;
    const auto add = [&out](Kind kind, double weight, double a = kNoEvidence, double b = kNoEvidence,
                            double c = kNoEvidence) {
        RunFact f;
        f.kind = kind;
        f.weight = weight;
        f.a = a;
        f.b = b;
        f.c = c;
        out.append(f);
    };
    if (synthetic)
        add(Kind::MadeUpPrices, 100);
    if (!e.judged()) {
        add(Kind::TooShort, 95);
        out.last().n = e.returns;
    } else {
        const analytics::SharpeEvidence& own = e.over_cash;
        if (own.sharpe > 0) {
            add(Kind::ByLuck, 90, 1 - own.above_zero, own.years, own.years_needed);
            // How many variants were tried is not on record, so it is said for two numbers of them.
            add(Kind::ManyTries, 80, lucky_best_chance(own, 10), lucky_best_chance(own, 100));
        } else {
            add(Kind::NoReturn, 90, kNoEvidence, own.years);
        }
        const analytics::SharpeEvidence& lead = e.over_benchmark;
        if (lead.n > 0) {
            if (lead.sharpe > 0)
                add(Kind::LeadByLuck, 85, 1 - lead.above_zero, lead.years, lead.years_needed);
            else
                add(lead.above_zero <= kRevRare ? Kind::LagBeyondLuck : Kind::NoLead, 85, lead.above_zero, lead.years);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const RunFact& x, const RunFact& y) { return x.weight > y.weight; });
    return out;
}

QVector<RunFact> comparison_facts(const RunComparison& c, int baseline) {
    using Kind = RunFact::Kind;
    QVector<RunFact> out;
    const auto add = [&out](Kind kind, double weight) -> RunFact& {
        RunFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (!c.valid()) {
        add(Kind::FewDays, 100).n = c.returns;
        return out;
    }
    const int runs = static_cast<int>(c.runs.size());

    // The run with the steadiest lead over the baseline. Nobody named it beforehand: luck had a try with every
    // run, so it has to do better than the best of that many worthless ones.
    int best = -1;
    int tries = 0;
    for (int i = 0; i < runs; ++i) {
        const analytics::SharpeEvidence& e = c.versus_baseline.at(i);
        tries += e.n > 0 ? 1 : 0;
        if (e.n > 0 && e.sharpe > 0 && (best < 0 || e.above_zero > c.versus_baseline.at(best).above_zero))
            best = i;
    }
    if (best >= 0) {
        const analytics::SharpeEvidence& e = c.versus_baseline.at(best);
        const double one = e.years / e.n; // a single return
        const double bar = rev_normal_quantile(std::pow(1 - kRevRare, 1.0 / tries)) / rev_normal_quantile(1 - kRevRare);
        RunFact& f = add(Kind::BestVersusBase, 90);
        f.n = best;
        f.m = baseline;
        f.tries = tries;
        f.a = lucky_best_chance(e, tries);
        f.b = e.years;
        f.c = one + (e.years_needed - one) * bar * bar;
    } else {
        add(Kind::NoneBeatsBase, 90).m = baseline;
    }

    // Two runs that are one: comparing them tells nothing.
    double closest = kRevAsOne;
    int first = -1;
    int second = -1;
    for (int i = 0; i < runs; ++i) {
        for (int j = i + 1; j < runs; ++j) {
            const double r = c.correlation.at(i).at(j);
            if (std::isfinite(r) && r >= closest) {
                closest = r;
                first = i;
                second = j;
            }
        }
    }
    if (first >= 0) {
        RunFact& f = add(Kind::AsOne, 70);
        f.a = closest;
        f.n = first;
        f.m = second;
    } else if (runs == 2 && std::isfinite(c.average_correlation)) {
        add(Kind::Pair, 70).a = c.average_correlation;
    }
    if (runs > 2 && std::isfinite(c.effective_count)) {
        RunFact& f = add(Kind::HowMany, 75);
        f.a = c.effective_count;
        f.m = runs;
    }

    int single = -1;
    for (int i = 0; i < runs; ++i) {
        const double s = c.runs.at(i).sharpe;
        if (std::isfinite(s) && (single < 0 || s > c.runs.at(single).sharpe))
            single = i;
    }
    if (single >= 0 && std::isfinite(c.mix.sharpe)) {
        RunFact& f = add(c.mix.sharpe > c.runs.at(single).sharpe ? Kind::MixHelps : Kind::MixDoesNot, 60);
        f.a = c.mix.sharpe;
        f.b = c.runs.at(single).sharpe;
        f.c = c.mix.volatility;
        f.n = single;
    }
    std::stable_sort(out.begin(), out.end(), [](const RunFact& x, const RunFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::backtest
