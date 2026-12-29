#include "services/analytics/SeriesContext.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace fincept::services::analytics {

namespace {

constexpr double kSerctxDay = 86'400'000.0;    // milliseconds
constexpr qint64 kSerctxEpochJulian = 2440588; // julian day of 1970-01-01
constexpr int kSerctxMinRank = 8;              // observations behind a percentile
constexpr int kSerctxSeasonYears = 20;         // a season changes over the decades
constexpr double kSerctxDrift = 0.8;           // rank correlation with time from which a level "keeps rising"

QVector<double> serctx_values(const QVector<QPointF>& points) {
    QVector<double> v;
    v.reserve(points.size());
    for (const QPointF& p : points)
        v.append(p.y());
    return v;
}

/// Ranks 1..n, equal values share the average of their places.
QVector<double> serctx_ranks(const QVector<double>& v) {
    const auto n = v.size();
    QVector<qsizetype> order(n);
    std::iota(order.begin(), order.end(), qsizetype(0));
    std::sort(order.begin(), order.end(), [&v](qsizetype a, qsizetype b) { return v.at(a) < v.at(b); });
    QVector<double> rank(n);
    for (qsizetype i = 0; i < n;) {
        qsizetype j = i;
        while (j + 1 < n && v.at(order.at(j + 1)) == v.at(order.at(i)))
            ++j;
        for (qsizetype k = i; k <= j; ++k)
            rank[order.at(k)] = 0.5 * double(i + j) + 1;
        i = j + 1;
    }
    return rank;
}

double serctx_years_before(double x, int years) {
    const QDate d = series_date(x);
    return series_ms(d.addYears(-years)) + (x - series_ms(d));
}

/// First day after the period that `x` stands for. Sources date a month by its first or its last day.
double serctx_period_end(double x, SeriesPace pace) {
    const QDate d = series_date(x);
    const bool last_day = d.day() == d.daysInMonth();
    const auto after = [&](int months) {
        return series_ms(last_day ? d.addDays(1) : QDate(d.year(), d.month(), 1).addMonths(months));
    };
    switch (pace) {
        case SeriesPace::Monthly:
            return after(1);
        case SeriesPace::Quarterly:
            return after(3);
        case SeriesPace::HalfYearly:
            return after(6);
        case SeriesPace::Yearly:
            return after(12);
        case SeriesPace::Weekly:
            return series_ms(d.addDays(7));
        case SeriesPace::Daily:
        case SeriesPace::Unknown:
            break;
    }
    return series_ms(d.addDays(1));
}

/// Days after the end of the latest period at which something newer would be out even from the slowest
/// regular source: daily rates published once a month, quarterly accounts half a year late, yearly
/// figures two years late. The same allowances as the "may have ended" note of the Economics tab.
double serctx_patience(SeriesPace pace, double gap_days) {
    double days = 0;
    switch (pace) {
        case SeriesPace::Daily:
            days = 45;
            break;
        case SeriesPace::Weekly:
            days = 60;
            break;
        case SeriesPace::Monthly:
            days = 150;
            break;
        case SeriesPace::Quarterly:
            days = 270;
            break;
        case SeriesPace::HalfYearly:
            days = 400;
            break;
        case SeriesPace::Yearly:
            days = 3 * 365;
            break;
        case SeriesPace::Unknown:
            return kNoStat; // decisions, censuses: nobody knows when the next one is due
    }
    return std::max(days, 2 * gap_days);
}

SeriesStanding serctx_standing(const QVector<QPointF>& points, qsizetype from, double latest, int years) {
    SeriesStanding s;
    s.years = years;
    const QVector<QPointF> part = points.mid(from);
    s.n = static_cast<int>(part.size());
    s.from = part.first().x();
    s.low = s.high = part.first().y();
    s.low_x = s.high_x = part.first().x();
    for (const QPointF& p : part) { // of equal extremes the last one
        if (p.y() <= s.low) {
            s.low = p.y();
            s.low_x = p.x();
        }
        if (p.y() >= s.high) {
            s.high = p.y();
            s.high_x = p.x();
        }
    }
    QVector<double> v = serctx_values(part);
    s.sd = stdev(v);
    s.rank = percentile_rank(v, latest);
    s.z = zscore(v, latest);
    std::sort(v.begin(), v.end());
    s.q05 = quantile_sorted(v, 0.05);
    s.q25 = quantile_sorted(v, 0.25);
    s.q50 = quantile_sorted(v, 0.50);
    s.q75 = quantile_sorted(v, 0.75);
    s.q95 = quantile_sorted(v, 0.95);
    // One standard deviation is about a third of the way from peak to trough of a regular cycle:
    // small enough to catch every cycle of the window, too large for its noise.
    s.turns = turning_points(part, s.sd, &s.pending);
    return s;
}

SeriesMeasure serctx_measure(const QVector<QPointF>& points, double latest_x, double gap_days) {
    SeriesMeasure m;
    m.points = points;
    if (points.isEmpty() || points.last().x() != latest_x)
        return m;
    m.latest = points.last().y();
    for (qsizetype i = points.size() - 2; i >= 0; --i) {
        const QPointF& p = points.at(i);
        if (m.last_as_high != m.last_as_high && p.y() >= m.latest)
            m.last_as_high = p.x();
        if (m.last_as_low != m.last_as_low && p.y() <= m.latest)
            m.last_as_low = p.x();
        if (m.last_as_high == m.last_as_high && m.last_as_low == m.last_as_low)
            break;
    }
    if (points.size() < kSerctxMinRank)
        return m;
    const double slack = 1.5 * std::max(1.0, gap_days) * kSerctxDay;
    for (int years : {1, 3, 5, 10}) {
        const double start = serctx_years_before(latest_x, years);
        if (points.first().x() > start + slack)
            break; // the history does not reach back that far, nor any further
        const auto it = std::upper_bound(points.cbegin(), points.cend(), start,
                                         [](double x, const QPointF& p) { return x < p.x(); });
        const qsizetype from = it - points.cbegin();
        const qsizetype n = points.size() - from;
        // Nearly the whole history would be listed twice.
        if (n >= kSerctxMinRank && n < 0.95 * double(points.size()))
            m.windows.append(serctx_standing(points, from, m.latest, years));
    }
    m.windows.append(serctx_standing(points, 0, m.latest, 0));
    return m;
}

/// Change over a year at the speed of a change over three months.
double serctx_yearly_rate(double quarter_change, ChangeIn in) {
    if (in != ChangeIn::Percent)
        return 4 * quarter_change;
    const double r = (std::pow(1 + quarter_change / 100, 4) - 1) * 100;
    return std::isfinite(r) ? r : kNoStat;
}

SeriesHeading serctx_heading(const QVector<QPointF>& clean, const QVector<double>& year, double gap_days, ChangeIn in,
                             SeriesPace pace, bool seasonal) {
    SeriesHeading h;
    const bool yearly = gap_days > 100;
    h.months = yearly ? 12 : 3;
    h.year = year.last();
    const QVector<int> back = earlier_index(clean, h.months, gap_days);
    const bool short_pace = !yearly && !seasonal;
    QVector<double> gaps(clean.size(), kNoStat);
    for (qsizetype i = 0; i < clean.size(); ++i) {
        const int j = back.at(i);
        if (j < 0)
            continue;
        if (short_pace) {
            const double recent = change_between(clean.at(j).y(), clean.at(i).y(), in);
            gaps[i] = serctx_yearly_rate(recent, in) - year.at(i);
        } else {
            gaps[i] = year.at(i) - year.at(j);
        }
    }
    h.gap = gaps.last();
    if (!std::isfinite(h.gap))
        return h;
    const int j = back.last();
    if (short_pace) {
        h.basis = SeriesHeading::Basis::ShortPace;
        h.recent = change_between(clean.at(j).y(), clean.last().y(), in);
        h.recent_yearly = serctx_yearly_rate(h.recent, in);
        h.annualised = in == ChangeIn::Percent && (pace == SeriesPace::Monthly || pace == SeriesPace::Quarterly);
    } else {
        h.basis = SeriesHeading::Basis::YearlyShift;
        h.year_earlier = year.at(j);
    }
    gaps.removeLast();
    for (double& g : gaps)
        g = std::abs(g);
    const QVector<double> sizes = finite_only(gaps);
    h.samples = static_cast<int>(sizes.size());
    h.usual_gap = median(sizes);
    return h;
}

SeriesStep serctx_last_step(const QVector<QPointF>& clean, double gap_days, ChangeIn in, SeriesPace pace,
                            const SeriesSeason& season) {
    SeriesStep s;
    const qsizetype n = clean.size();
    if (n < 2)
        return s;
    // A step over a missing period is longer than a step: neither it nor its size is comparable.
    const double widest = (gap_days <= 4 ? 10.0 : 1.6 * gap_days) * kSerctxDay;
    const auto step = [&](qsizetype i) {
        return clean.at(i).x() - clean.at(i - 1).x() <= widest
                   ? change_between(clean.at(i - 1).y(), clean.at(i).y(), in)
                   : kNoStat;
    };
    s.change = step(n - 1);
    if (!std::isfinite(s.change))
        return s;
    s.same_slot = season.verdict == SeriesSeason::Verdict::Present &&
                  (pace == SeriesPace::Monthly || pace == SeriesPace::Quarterly);
    const int slot_months = season.parts == 4 ? 3 : 1;
    const auto slot = [&](qsizetype i) { return (series_date(clean.at(i).x()).month() - 1) / slot_months; };
    const double since = serctx_years_before(clean.last().x(), s.same_slot ? kSerctxSeasonYears : 10);
    QVector<double> steps;
    QVector<int> places;
    for (qsizetype i = 1; i < n - 1; ++i) {
        const double c = clean.at(i).x() >= since ? step(i) : kNoStat;
        if (!std::isfinite(c))
            continue;
        steps.append(c);
        places.append(s.same_slot ? slot(i) : 0);
    }
    const int own = s.same_slot ? slot(n - 1) : 0;
    QHash<int, double> usual;
    for (int k : std::as_const(places)) {
        if (usual.contains(k))
            continue;
        QVector<double> same;
        for (qsizetype i = 0; i < steps.size(); ++i) {
            if (places.at(i) == k)
                same.append(steps.at(i));
        }
        usual.insert(k, median(same));
    }
    if (!usual.contains(own))
        return s;
    s.usual = usual.value(own);
    s.surprise = s.change - s.usual;
    QVector<double> sizes;
    sizes.reserve(steps.size());
    for (qsizetype i = 0; i < steps.size(); ++i)
        sizes.append(std::abs(steps.at(i) - usual.value(places.at(i))));
    s.samples = static_cast<int>(sizes.size());
    s.rank = percentile_rank(sizes, std::abs(s.surprise));
    if (gap_days > 0)
        s.unusual_from = std::clamp(100 - 100 * gap_days / 365.25, 95.0, 99.6);
    return s;
}

} // namespace

SeasonAdjustment adjustment_from_text(const QString& text) {
    const QString t = text.simplified().toLower();
    const auto word = [&t](const char* pattern) {
        return t.contains(QRegularExpression(QStringLiteral("\\b(?:%1)\\b").arg(QLatin1String(pattern))));
    };
    // The denials first: they contain the words of the opposite.
    if (word("neither|unadjusted|unadj|non-adjusted|nsa|not seasonally|non-seasonally|not adjusted|without seasonal"))
        return SeasonAdjustment::NotAdjusted;
    if (word("seasonally|deseasonalized|deseasonalised|seas|sa|saar|swda|swa|sca|trend-cycle"))
        return SeasonAdjustment::Adjusted;
    // Corrected for working days alone, Christmas is still in it.
    return word("calendar adjusted|working day adjusted") ? SeasonAdjustment::NotAdjusted : SeasonAdjustment::Unknown;
}

// ── Shared helpers ───────────────────────────────────────────────────────────

QDate series_date(double x_ms) {
    return QDate::fromJulianDay(kSerctxEpochJulian + static_cast<qint64>(std::floor(x_ms / kSerctxDay)));
}

double series_ms(const QDate& date) {
    return double(date.toJulianDay() - kSerctxEpochJulian) * kSerctxDay;
}

QVector<QPointF> clean_series(const QVector<QPointF>& points) {
    QVector<QPointF> out;
    out.reserve(points.size());
    for (const QPointF& p : points) {
        if (std::isfinite(p.x()) && std::isfinite(p.y()))
            out.append(p);
    }
    const auto earlier = [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); };
    if (!std::is_sorted(out.cbegin(), out.cend(), earlier))
        std::stable_sort(out.begin(), out.end(), earlier);
    qsizetype kept = 0;
    for (qsizetype i = 0; i < out.size(); ++i) {
        if (kept > 0 && out.at(kept - 1).x() == out.at(i).x())
            out[kept - 1] = out.at(i); // the later one replaces it
        else
            out[kept++] = out.at(i);
    }
    out.resize(kept);
    return out;
}

QVector<QPointF> reported_part(const ContextSeries& series, double now_ms, QVector<QPointF>* ahead) {
    const QVector<QPointF> all = clean_series(series.points);
    double limit = std::isfinite(now_ms) ? now_ms + kSerctxDay : std::numeric_limits<double>::infinity();
    if (std::isfinite(series.projected_from))
        limit = std::min(limit, series.projected_from - 1);
    const auto cut =
        std::upper_bound(all.cbegin(), all.cend(), limit, [](double x, const QPointF& p) { return x < p.x(); });
    if (ahead)
        *ahead = all.sliced(cut - all.cbegin());
    return all.first(cut - all.cbegin());
}

double usual_gap_days(const QVector<QPointF>& clean) {
    QVector<double> gaps;
    gaps.reserve(clean.size());
    for (qsizetype i = 1; i < clean.size(); ++i)
        gaps.append((clean.at(i).x() - clean.at(i - 1).x()) / kSerctxDay);
    return median(gaps);
}

SeriesPace pace_of_gap(double gap_days) {
    const auto within = [gap_days](double lo, double hi) { return gap_days >= lo && gap_days <= hi; };
    if (within(1e-9, 4.5))
        return SeriesPace::Daily;
    if (within(5, 10))
        return SeriesPace::Weekly;
    if (within(26, 35))
        return SeriesPace::Monthly;
    if (within(85, 98))
        return SeriesPace::Quarterly;
    if (within(170, 195))
        return SeriesPace::HalfYearly;
    if (within(350, 380))
        return SeriesPace::Yearly;
    return SeriesPace::Unknown;
}

ChangeIn change_unit(const QVector<QPointF>& clean, SeriesKind kind) {
    switch (kind) {
        case SeriesKind::Percent:
            return ChangeIn::Points;
        case SeriesKind::BasisPoints:
            return ChangeIn::BasisPoints;
        case SeriesKind::Points:
            return ChangeIn::OwnUnit;
        case SeriesKind::Level:
            break;
    }
    if (clean.isEmpty())
        return ChangeIn::Percent;
    const double since = serctx_years_before(clean.last().x(), 10);
    for (qsizetype i = clean.size() - 1; i >= 0 && clean.at(i).x() >= since; --i) {
        if (clean.at(i).y() <= 0)
            return ChangeIn::OwnUnit; // a balance: minus 5 after plus 1 is no percentage
    }
    return ChangeIn::Percent;
}

double change_between(double from, double to, ChangeIn in) {
    if (!std::isfinite(from) || !std::isfinite(to))
        return kNoStat;
    if (in != ChangeIn::Percent)
        return to - from;
    return from > 0 && to > 0 ? (to / from - 1) * 100 : kNoStat;
}

QVector<int> earlier_index(const QVector<QPointF>& clean, int months, double gap_days) {
    const int n = static_cast<int>(clean.size());
    QVector<int> out(n, -1);
    if (months <= 0 || !(gap_days > 0))
        return out;
    // Daily data looks back over up to ten days of holidays; wider spacings allow a date to shift a
    // little, but never so much that the neighbouring period would pass for a missing one.
    const double later = std::max(4.0, 0.45 * gap_days) * kSerctxDay;
    const double before = gap_days <= 4.5 ? 10 * kSerctxDay : later;
    int next = 0; // the first observation after the target
    for (int i = 0; i < n; ++i) {
        const double x = clean.at(i).x();
        const QDate d = series_date(x);
        const double target = series_ms(d.addMonths(-months)) + (x - series_ms(d));
        while (next < n && clean.at(next).x() <= target)
            ++next;
        if (next > 0 && target - clean.at(next - 1).x() <= before)
            out[i] = next - 1;
        else if (next < i && clean.at(next).x() - target <= later)
            out[i] = next;
    }
    return out;
}

// ── Turning points ───────────────────────────────────────────────────────────

QVector<TurningPoint> turning_points(const QVector<QPointF>& clean, double min_move, TurningPoint* pending) {
    QVector<TurningPoint> out;
    if (pending)
        *pending = TurningPoint();
    if (clean.size() < 3 || !(min_move > 0) || !std::isfinite(min_move))
        return out;
    QPointF high = clean.first();
    QPointF low = clean.first();
    int way = 0; // 1 = rising, looking for a high; -1 = falling; 0 = not known yet
    for (const QPointF& p : clean) {
        if (way >= 0 && p.y() >= high.y())
            high = p;
        if (way <= 0 && p.y() <= low.y())
            low = p;
        // Before the first full move nothing has been turned from yet: that extreme is left out.
        if (way >= 0 && high.y() - p.y() >= min_move) {
            if (way > 0)
                out.append({high.x(), high.y(), true});
            way = -1;
            low = p;
        } else if (way <= 0 && p.y() - low.y() >= min_move) {
            if (way < 0)
                out.append({low.x(), low.y(), false});
            way = 1;
            high = p;
        }
    }
    if (pending && way != 0) {
        const QPointF& extreme = way > 0 ? high : low;
        *pending = {extreme.x(), extreme.y(), way > 0};
    }
    return out;
}

// ── Standing ─────────────────────────────────────────────────────────────────

const SeriesStanding* SeriesMeasure::window(int years) const {
    for (const SeriesStanding& s : windows) {
        if (s.years == years)
            return &s;
    }
    return nullptr;
}

const SeriesStanding* SeriesMeasure::headline() const {
    const SeriesStanding* ten = window(10);
    return ten ? ten : window(0);
}

// ── Season ───────────────────────────────────────────────────────────────────

double chi_square_tail(double x, int df) {
    if (df <= 0 || !std::isfinite(x))
        return kNoStat;
    if (x <= 0)
        return 1;
    // Whole degrees of freedom have a closed form: a finite sum, plus a normal tail when df is odd.
    const double half = x / 2;
    if (df % 2 == 0) {
        double term = 1;
        double sum = 1;
        for (int r = 1; r < df / 2; ++r) {
            term *= half / r;
            sum += term;
        }
        return std::min(1.0, std::exp(-half) * sum);
    }
    const double root = std::sqrt(x);
    double term = root;
    double sum = df > 1 ? root : 0;
    for (int k = 3; k < df; k += 2) {
        term *= x / k;
        sum += term;
    }
    constexpr double kInvSqrt2Pi = 0.39894228040143267794;
    return std::min(1.0, std::erfc(root / std::sqrt(2.0)) + 2 * kInvSqrt2Pi * std::exp(-half) * sum);
}

SeriesSeason find_season(const QVector<QPointF>& clean, double gap_days, ChangeIn in, SeasonAdjustment adjustment) {
    SeriesSeason s;
    const SeriesPace pace = pace_of_gap(gap_days);
    const bool finer = pace == SeriesPace::Daily || pace == SeriesPace::Weekly;
    if (adjustment == SeasonAdjustment::Adjusted || clean.isEmpty() ||
        !(finer || pace == SeriesPace::Monthly || pace == SeriesPace::Quarterly))
        return s;
    s.parts = pace == SeriesPace::Quarterly ? 4 : 12;
    const int slot_months = 12 / s.parts;

    // One value per month or quarter (the last one), numbered through the years.
    struct Period {
        int key = 0;
        double value = kNoStat;
    };
    QVector<Period> periods;
    for (const QPointF& p : clean) {
        const QDate d = series_date(p.x());
        const int key = d.year() * s.parts + (d.month() - 1) / slot_months;
        if (!periods.isEmpty() && periods.last().key == key)
            periods.last().value = p.y();
        else
            periods.append({key, p.y()});
    }
    const QDate last = series_date(clean.last().x());
    if (finer && last.day() < last.daysInMonth() - 6)
        periods.removeLast(); // a month still running has no last value yet
    if (periods.size() < 2)
        return s;
    s.latest_slot = periods.last().key % s.parts;
    s.next_slot = (s.latest_slot + 1) % s.parts;

    QVector<QVector<double>> by_slot(s.parts);
    QVector<double> all;
    QVector<int> slot_of;
    const int oldest = periods.last().key - kSerctxSeasonYears * s.parts;
    for (qsizetype i = 1; i < periods.size(); ++i) {
        const Period& p = periods.at(i);
        if (p.key <= oldest || p.key != periods.at(i - 1).key + 1)
            continue;
        const double change = change_between(periods.at(i - 1).value, p.value, in);
        if (!std::isfinite(change))
            continue;
        const int slot = p.key % s.parts;
        by_slot[slot].append(change);
        all.append(change);
        slot_of.append(slot);
    }
    s.changes = static_cast<int>(all.size());
    s.years = static_cast<int>(std::lround(double(s.changes) / s.parts));
    s.by_slot.reserve(s.parts);
    int fewest = s.changes;
    for (const QVector<double>& sample : std::as_const(by_slot)) {
        s.by_slot.append(effect_of(sample));
        fewest = std::min(fewest, static_cast<int>(sample.size()));
    }
    if (s.changes < 5 * s.parts - 1 || fewest < 4) {
        s.verdict = SeriesSeason::Verdict::TooShort;
        return s;
    }

    const QVector<double> rank = serctx_ranks(all);
    QVector<double> rank_sum(s.parts, 0.0);
    for (qsizetype i = 0; i < rank.size(); ++i)
        rank_sum[slot_of.at(i)] += rank.at(i);
    const double n = s.changes;
    double spread = 0;
    for (int k = 0; k < s.parts; ++k)
        spread += rank_sum.at(k) * rank_sum.at(k) / double(by_slot.at(k).size());
    double h = 12 / (n * (n + 1)) * spread - 3 * (n + 1);
    // Equal changes share a rank, which makes the plain statistic too small.
    QVector<double> sorted = all;
    std::sort(sorted.begin(), sorted.end());
    double ties = 0;
    for (qsizetype i = 0; i < sorted.size();) {
        qsizetype j = i;
        while (j < sorted.size() && sorted.at(j) == sorted.at(i))
            ++j;
        const double t = double(j - i);
        ties += t * t * t - t;
        i = j;
    }
    const double correction = 1 - ties / (n * n * n - n);
    s.verdict = SeriesSeason::Verdict::None;
    if (correction < 1e-9)
        return s; // it never changes, or always by the same amount
    h /= correction;
    const int df = s.parts - 1;
    s.chance = chi_square_tail(h, df);
    s.explained = std::clamp((h - df) / (n - s.parts), 0.0, 1.0);
    // Two hurdles: not by chance, and large enough to matter. Over hundreds of months chance alone
    // would let through patterns nobody could use.
    if (s.chance < 0.001 && s.explained >= 0.1)
        s.verdict = SeriesSeason::Verdict::Present;
    return s;
}

// ── All of it ────────────────────────────────────────────────────────────────

SeriesContext series_context(const ContextSeries& series, double now_ms) {
    SeriesContext c;
    const QVector<QPointF> clean = reported_part(series, now_ms, &c.ahead);
    c.observations = static_cast<int>(clean.size());
    if (clean.isEmpty())
        return c;
    c.first_x = clean.first().x();
    c.latest_x = clean.last().x();
    c.latest = clean.last().y();
    c.gap_days = usual_gap_days(clean);
    c.pace = pace_of_gap(c.gap_days);
    c.change_in = change_unit(clean, series.kind);
    if (std::isfinite(now_ms)) {
        c.days_old = std::max(0.0, (now_ms - serctx_period_end(c.latest_x, c.pace)) / kSerctxDay);
        c.overdue = c.days_old > serctx_patience(c.pace, c.gap_days);
    }
    c.level = serctx_measure(clean, c.latest_x, c.gap_days);
    if (clean.size() < 2)
        return c;

    const QVector<int> year_ago = earlier_index(clean, 12, c.gap_days);
    QVector<double> year(clean.size(), kNoStat);
    QVector<QPointF> year_points;
    for (qsizetype i = 0; i < clean.size(); ++i) {
        if (year_ago.at(i) < 0)
            continue;
        year[i] = change_between(clean.at(year_ago.at(i)).y(), clean.at(i).y(), c.change_in);
        if (std::isfinite(year.at(i)))
            year_points.append({clean.at(i).x(), year.at(i)});
    }
    c.year = serctx_measure(year_points, c.latest_x, c.gap_days);

    if (clean.size() >= kSerctxMinRank) {
        QVector<double> time(clean.size());
        std::iota(time.begin(), time.end(), 0.0);
        c.drift = correlation(time, serctx_ranks(serctx_values(clean)), kSerctxMinRank);
    }
    c.lead_with_change = series.kind == SeriesKind::Level && std::abs(c.drift) >= kSerctxDrift && c.year.headline();

    c.season = find_season(clean, c.gap_days, c.change_in, series.adjustment);
    // "Not adjusted" is printed on every market rate as well; whether there is a season to beware of
    // is the test's decision, and the label's only where the history is too short for the test.
    const bool seasonal = c.season.verdict == SeriesSeason::Verdict::Present ||
                          (c.season.verdict == SeriesSeason::Verdict::TooShort &&
                           (series.adjustment == SeasonAdjustment::NotAdjusted || c.gap_days > 10));
    c.heading = serctx_heading(clean, year, c.gap_days, c.change_in, c.pace, seasonal);
    c.step = serctx_last_step(clean, c.gap_days, c.change_in, c.pace, c.season);
    return c;
}

// ── What stands out ──────────────────────────────────────────────────────────

QVector<ContextFact> context_facts(const SeriesContext& c) {
    using Kind = ContextFact::Kind;
    QVector<ContextFact> out;
    if (!c.usable())
        return out;
    const auto add = [&out](Kind kind, double weight) -> ContextFact& {
        ContextFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (c.overdue)
        add(Kind::Overdue, 90).a = c.days_old;

    const SeriesMeasure& lead = c.lead();
    const SeriesStanding* now = lead.headline();
    if (!now || !std::isfinite(now->rank)) {
        add(Kind::TooFew, 60).n = c.observations;
        return out;
    }

    const SeriesStanding* one = lead.window(1);
    const bool low_long = now->rank <= 20;
    const bool high_long = now->rank >= 80;
    const auto standing = [&](Kind kind, double weight) -> ContextFact& {
        ContextFact& f = add(kind, weight);
        f.a = now->rank;
        f.b = now->z;
        f.n = now->n;
        f.years = now->years;
        f.value = lead.latest;
        return f;
    };
    // The last year against the long window, when the two disagree, replaces the plain statement.
    if (one && one->years != now->years && one->rank >= 80 && low_long) {
        ContextFact& f = standing(Kind::HighNowLowLong, 72);
        f.a = one->rank;
        f.b = now->rank;
    } else if (one && one->years != now->years && one->rank <= 20 && high_long) {
        ContextFact& f = standing(Kind::LowNowHighLong, 72);
        f.a = one->rank;
        f.b = now->rank;
    } else if (high_long) {
        standing(Kind::High, 60 + (now->rank - 80) / 2).x = lead.last_as_high;
    } else if (low_long) {
        standing(Kind::Low, 60 + (20 - now->rank) / 2).x = lead.last_as_low;
    } else {
        standing(Kind::Middle, 59);
    }

    if (!c.lead_with_change) {
        const SeriesStanding* y = c.year.headline();
        if (y && std::isfinite(y->rank) && (y->rank >= 90 || y->rank <= 10)) {
            ContextFact& f = add(Kind::BigYearMove, 52);
            f.a = y->rank;
            f.value = c.year.latest;
            f.n = y->n;
            f.years = y->years;
        }
    }
    if (c.heading.notable())
        add(Kind::Speeding, 58).value = c.heading.gap;

    if (!now->turns.isEmpty()) {
        const TurningPoint& t = now->turns.last();
        ContextFact& f = add(t.high ? Kind::TurnedDown : Kind::TurnedUp, 50);
        f.x = t.x;
        f.value = t.value;
        f.a = lead.latest - t.value;
        f.years = now->years;
    }
    if (c.step.unusual()) {
        ContextFact& f = add(Kind::UnusualStep, 66);
        f.a = c.step.rank;
        f.value = c.step.change;
        f.b = c.step.usual;
        f.n = c.step.samples;
    }
    if (c.season.verdict == SeriesSeason::Verdict::Present) {
        ContextFact& f = add(Kind::SeasonAhead, 55);
        f.n = c.season.next_slot;
        f.a = c.season.explained;
        f.years = c.season.years;
        f.value = c.season.by_slot.at(c.season.next_slot).median;
    } else if (c.season.verdict == SeriesSeason::Verdict::None) {
        ContextFact& f = add(Kind::NoSeason, 10);
        f.years = c.season.years;
        f.n = c.season.changes;
        f.a = c.season.chance;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ContextFact& a, const ContextFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::services::analytics
