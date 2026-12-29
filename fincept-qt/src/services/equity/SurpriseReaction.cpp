#include "services/equity/SurpriseReaction.h"

#include "services/analytics/SeriesStats.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr int kSrctMinReports = 8;
constexpr int kSrctMinSide = 3;
constexpr double kSrctByChance = 0.10;

double srct_surprise(const EarningsEvent& e) {
    if (std::isfinite(e.surprise_pct))
        return e.surprise_pct;
    if (std::isfinite(e.eps_actual) && std::isfinite(e.eps_estimate) && e.eps_estimate != 0)
        return 100 * (e.eps_actual - e.eps_estimate) / std::abs(e.eps_estimate);
    return std::nan("");
}

double srct_log_choose(int n, int k) {
    return analytics::log_gamma(n + 1.0) - analytics::log_gamma(k + 1.0) - analytics::log_gamma(n - k + 1.0);
}

/// The chance that `hits` or more of `drawn` are among the `marked` of `all`.
double srct_at_least(int hits, int drawn, int marked, int all) {
    double sum = 0;
    for (int k = hits; k <= std::min(drawn, marked); ++k) {
        if (drawn - k <= all - marked)
            sum += std::exp(srct_log_choose(marked, k) + srct_log_choose(all - marked, drawn - k) -
                            srct_log_choose(all, drawn));
    }
    return std::min(1.0, sum);
}

} // namespace

SurpriseReaction surprise_reaction(const tmath::Bars& daily, const tmath::Bars& index,
                                   const QVector<EarningsEvent>& reports) {
    SurpriseReaction out;
    struct Pair {
        SurprisePoint own{};
        double less_index = 0;
    };
    QVector<Pair> pairs;
    QVector<bool> near_report(daily.size(), false); // the two days around one, for the ordinary moves
    int first = -1;
    for (const EarningsEvent& e : reports) {
        const double surprise = srct_surprise(e);
        if (!std::isfinite(surprise) || !e.report_date.isValid())
            continue;
        if (e.date_estimated) {
            ++out.left_out;
            continue;
        }
        const tmath::EventMove w = tmath::move_around(daily, e.report_date, 1, 1);
        if (!std::isfinite(w.move))
            continue; // the prices do not reach that far
        const int before =
            static_cast<int>(std::lower_bound(daily.time.cbegin(), daily.time.cend(), w.from) - daily.time.cbegin());
        first = first < 0 ? before : std::min(first, before);
        for (int i = std::max(0, before - 1); i < std::min(daily.size(), before + 4); ++i)
            near_report[i] = true;
        pairs.append({{e.report_date, surprise, w.move}, w.move - tmath::return_between(index, w.from, w.to)});
    }
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.own.day < b.own.day; });
    out.against_index = !pairs.isEmpty() && std::all_of(pairs.cbegin(), pairs.cend(),
                                                        [](const Pair& p) { return std::isfinite(p.less_index); });

    QVector<double> sizes, surprises, up_side, down_side;
    int ups = 0;
    for (const Pair& p : std::as_const(pairs)) {
        SurprisePoint point = p.own;
        point.move = out.against_index ? p.less_index : p.own.move;
        out.points.append(point);
        sizes.append(std::abs(point.move));
        surprises.append(std::abs(point.surprise));
        if (point.surprise > 0)
            up_side.append(point.move);
        else if (point.surprise < 0)
            down_side.append(point.move);
        if (point.surprise == 0 || point.move == 0)
            continue;
        ups += point.move > 0 ? 1 : 0;
        if (point.surprise > 0) {
            ++out.beats;
            out.beats_up += point.move > 0 ? 1 : 0;
        } else {
            ++out.misses;
            out.misses_down += point.move < 0 ? 1 : 0;
        }
    }
    if (out.points.isEmpty())
        return out;
    out.typical = analytics::median(sizes);
    const double wide = 2 * analytics::quantile(surprises, 0.75);
    out.surprise_limit = std::max(1.0, std::min(wide, *std::max_element(surprises.cbegin(), surprises.cend())) * 1.05);
    if (up_side.size() >= kSrctMinSide)
        out.after_beat = analytics::median(up_side);
    if (down_side.size() >= kSrctMinSide)
        out.after_miss = analytics::median(down_side);

    const int n = out.counted();
    if (out.beats > 0 && out.misses > 0 && ups > 0 && ups < n) {
        out.expected = 2.0 * out.beats * ups / n + out.misses - ups;
        out.chance = srct_at_least(out.beats_up, out.beats, ups, n);
    }

    // The same two-day window on every other day since the first report.
    QVector<double> ordinary;
    for (int i = std::max(1, first); i + 1 < daily.size(); ++i) {
        if (near_report.at(i - 1) || near_report.at(i) || near_report.at(i + 1) || !(daily.close.at(i - 1) > 0))
            continue;
        double move = daily.close.at(i + 1) / daily.close.at(i - 1) - 1;
        if (out.against_index)
            move -= tmath::return_between(index, daily.time.at(i - 1), daily.time.at(i + 1));
        if (std::isfinite(move))
            ordinary.append(std::abs(move));
    }
    if (ordinary.size() >= 20)
        out.ordinary = analytics::median(ordinary);
    return out;
}

QVector<SurpriseFact> surprise_facts(const SurpriseReaction& r) {
    using Kind = SurpriseFact::Kind;
    QVector<SurpriseFact> out;
    if (r.counted() < kSrctMinReports)
        return out;
    SurpriseFact f;
    f.weight = 90;
    if (r.beats == 0 || r.misses == 0) {
        f.kind = Kind::OneWay;
        f.n = r.misses == 0 ? r.beats_up : r.misses - r.misses_down;
        f.m = r.counted();
        f.a = r.misses == 0 ? 1 : -1; // the sign they share
    } else {
        f.kind = r.chance <= kSrctByChance ? Kind::Follows : Kind::NoLink; // NaN: not shown to be linked
        f.n = r.same();
        f.m = r.counted();
        f.a = r.expected;
        f.b = r.chance;
    }
    out.append(f);

    f = SurpriseFact();
    f.weight = 80;
    f.a = r.after_beat;
    f.b = r.after_miss;
    if (std::isfinite(f.a) || std::isfinite(f.b)) {
        f.kind = !std::isfinite(f.b) ? Kind::AfterBeat : !std::isfinite(f.a) ? Kind::AfterMiss : Kind::AfterBoth;
        out.append(f);
    }
    if (std::isfinite(r.typical) && r.ordinary > 0) {
        f = SurpriseFact();
        f.kind = Kind::Size;
        f.weight = 70;
        f.a = r.typical;
        f.b = r.ordinary;
        out.append(f);
    }
    return out;
}

} // namespace fincept::services::equity
