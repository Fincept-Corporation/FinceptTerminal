#include "services/equity/CalendarScore.h"

#include "services/analytics/SeriesStats.h"

#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr double kCalscHalfCent = 0.005;

QString calsc_key(double v) {
    return std::isfinite(v) ? QString::number(v, 'g', 10) : QStringLiteral("-");
}

/// The announcement and the call of one report are two events with the same figures.
QString calsc_report_key(const ReportRow& r) {
    const QString figures = calsc_key(r.estimate) + QLatin1Char('|') + calsc_key(r.actual);
    const QString who = r.symbol.isEmpty() ? r.company : r.symbol;
    return who.trimmed().toUpper() + QLatin1Char('|') +
           (std::isfinite(r.actual) ? figures : r.day.toString(Qt::ISODate));
}

ReportScore calsc_report(const ReportRow& r) {
    ReportScore s;
    if (!std::isfinite(r.actual))
        return s;
    const bool estimated = std::isfinite(r.estimate);
    const double difference = estimated ? r.actual - r.estimate : kNoScore;
    double surprise = std::isfinite(r.surprise) ? r.surprise : kNoScore;
    // A percentage that contradicts the two figures beside it is not believed.
    const bool contradicts =
        estimated && std::abs(difference) >= kCalscHalfCent && std::isfinite(surprise) && surprise * difference < 0;
    if ((!std::isfinite(surprise) || contradicts) && estimated)
        surprise = std::abs(r.estimate) > 0 ? 100 * difference / std::abs(r.estimate) : kNoScore;
    s.small_estimate = estimated && std::abs(r.estimate) < kSmallEstimate;
    if (s.small_estimate || !std::isfinite(surprise)) {
        s.outcome = !estimated                              ? ReportOutcome::NoEstimate
                    : std::abs(difference) < kCalscHalfCent ? ReportOutcome::InLine
                    : difference > 0                        ? ReportOutcome::Beat
                                                            : ReportOutcome::Missed;
        return s;
    }
    s.surprise = surprise;
    s.outcome = std::abs(surprise) <= kInLinePct + 1e-9 ? ReportOutcome::InLine
                : surprise > 0                          ? ReportOutcome::Beat
                                                        : ReportOutcome::Missed;
    return s;
}

/// Equal for the digits a release is published with (0.3 - 0.2 is not quite 0.1).
bool calsc_same(double a, double b) {
    return std::abs(a - b) <= 1e-9 * std::max({1.0, std::abs(a), std::abs(b)});
}

} // namespace

EarningsScore earnings_score(const QVector<ReportRow>& reports) {
    EarningsScore out;
    QSet<QString> seen;
    QVector<double> surprises;
    for (int i = 0; i < reports.size(); ++i) {
        const ReportRow& r = reports.at(i);
        const QString key = calsc_report_key(r);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        ++out.companies;
        ReportScore s = calsc_report(r);
        s.index = i;

        ReportDay* day = nullptr;
        if (r.day.isValid()) {
            const auto at = std::lower_bound(out.days.begin(), out.days.end(), r.day,
                                             [](const ReportDay& d, const QDate& wanted) { return d.day < wanted; });
            const auto position = at - out.days.begin();
            if (at == out.days.end() || at->day != r.day) {
                ReportDay fresh;
                fresh.day = r.day;
                out.days.insert(position, fresh);
            }
            day = &out.days[position];
        }
        const auto count = [day](int* total, int ReportDay::*on_day) {
            ++*total;
            if (day)
                ++(day->*on_day);
        };
        switch (s.outcome) {
            case ReportOutcome::Waiting:
                count(&out.waiting, &ReportDay::waiting);
                break;
            case ReportOutcome::NoEstimate:
                count(&out.no_estimate, &ReportDay::no_estimate);
                break;
            case ReportOutcome::Beat:
                count(&out.beat, &ReportDay::beat);
                break;
            case ReportOutcome::InLine:
                count(&out.in_line, &ReportDay::in_line);
                break;
            case ReportOutcome::Missed:
                count(&out.missed, &ReportDay::missed);
                break;
        }
        out.small_estimates += s.small_estimate ? 1 : 0;
        if (std::isfinite(s.surprise)) {
            surprises.append(s.surprise);
            out.by_surprise.append(static_cast<int>(out.rows.size()));
        }
        out.rows.append(s);
    }
    std::stable_sort(out.by_surprise.begin(), out.by_surprise.end(),
                     [&out](int a, int b) { return out.rows.at(a).surprise > out.rows.at(b).surprise; });
    out.measured = static_cast<int>(surprises.size());
    out.median = analytics::median(surprises);
    if (out.measured >= 4) {
        out.q1 = analytics::quantile(surprises, 0.25);
        out.q3 = analytics::quantile(surprises, 0.75);
    }
    return out;
}

ReleaseScore release_score(const QVector<ReleaseRow>& releases) {
    ReleaseScore out;
    for (int i = 0; i < releases.size(); ++i) {
        const ReleaseRow& r = releases.at(i);
        const bool has_actual = std::isfinite(r.actual);
        const bool has_consensus = std::isfinite(r.consensus);
        const bool has_prior = std::isfinite(r.prior);
        if (!has_actual && !has_consensus && !has_prior)
            continue;
        ++out.releases;
        out.released += has_actual ? 1 : 0;
        ReleaseScoreRow row;
        row.index = i;
        if (has_actual && has_consensus) {
            ++out.compared;
            const bool same = calsc_same(r.actual, r.consensus);
            row.gap = same ? 0 : r.actual - r.consensus;
            ++(same ? out.as_expected : row.gap > 0 ? out.above : out.below);
            out.gaps.append(row);
        }
        if (has_prior && std::isfinite(r.revised_from) && !calsc_same(r.prior, r.revised_from)) {
            row.revision = r.prior - r.revised_from;
            ++(row.revision > 0 ? out.revised_up : out.revised_down);
            out.revisions.append(row);
        }
    }
    const auto latest_first = [&releases](const ReleaseScoreRow& a, const ReleaseScoreRow& b) {
        const QDateTime& x = releases.at(a.index).at;
        const QDateTime& y = releases.at(b.index).at;
        if (x.isValid() != y.isValid())
            return x.isValid(); // without a time last
        return x.isValid() && x > y;
    };
    std::stable_sort(out.gaps.begin(), out.gaps.end(), latest_first);
    std::stable_sort(out.revisions.begin(), out.revisions.end(), latest_first);
    return out;
}

} // namespace fincept::services::equity
