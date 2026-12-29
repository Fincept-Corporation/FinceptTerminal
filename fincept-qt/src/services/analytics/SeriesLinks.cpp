#include "services/analytics/SeriesLinks.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace fincept::services::analytics {

namespace {

constexpr int kSerlnkSteps = 6;

/// A series at one spacing: a value per period, periods numbered without gaps.
struct SerlnkGrid {
    bool built = false;
    QVector<qint64> key;
    QVector<double> value;
    /// Usual change into each month (12) or quarter (4); empty = the calendar does not move it.
    QVector<double> usual;
};

struct SerlnkSeries {
    QVector<QPointF> points;
    LinkStep step = LinkStep::Year;
    ChangeIn in = ChangeIn::Percent;
    SeasonAdjustment adjustment = SeasonAdjustment::Unknown;
    std::array<SerlnkGrid, kSerlnkSteps> grids;
};

/// The two series of a pair on their common periods. Entries without a change on both sides are NaN,
/// so an index is always one step.
struct SerlnkPair {
    QVector<double> x;
    QVector<double> a;
    QVector<double> b;
    QVector<double> rank_a; ///< the same changes by their place in the order
    QVector<double> rank_b;
};

LinkStep serlnk_step(double gap_days) {
    if (gap_days <= 4.5)
        return LinkStep::Day;
    if (gap_days <= 10)
        return LinkStep::Week;
    if (gap_days <= 45)
        return LinkStep::Month;
    if (gap_days <= 120)
        return LinkStep::Quarter;
    return gap_days <= 250 ? LinkStep::HalfYear : LinkStep::Year;
}

qint64 serlnk_key(const QDate& d, LinkStep step) {
    switch (step) {
        case LinkStep::Day:
            return d.toJulianDay();
        case LinkStep::Week:
            return d.toJulianDay() / 7; // julian day 0 was a Monday
        case LinkStep::Month:
            return d.year() * 12LL + d.month() - 1;
        case LinkStep::Quarter:
            return d.year() * 4LL + (d.month() - 1) / 3;
        case LinkStep::HalfYear:
            return d.year() * 2LL + (d.month() - 1) / 6;
        case LinkStep::Year:
            break;
    }
    return d.year();
}

/// First day of a period, in epoch ms.
double serlnk_start(qint64 key, LinkStep step) {
    const auto month_of = [key](int per_year) {
        const int year = static_cast<int>(key / per_year);
        return series_ms(QDate(year, static_cast<int>(key % per_year) * (12 / per_year) + 1, 1));
    };
    switch (step) {
        case LinkStep::Day:
            return series_ms(QDate::fromJulianDay(key));
        case LinkStep::Week:
            return series_ms(QDate::fromJulianDay(key * 7));
        case LinkStep::Month:
            return month_of(12);
        case LinkStep::Quarter:
            return month_of(4);
        case LinkStep::HalfYear:
            return month_of(2);
        case LinkStep::Year:
            break;
    }
    return month_of(1);
}

SerlnkSeries serlnk_prepare(const ContextSeries& series, double now_ms) {
    SerlnkSeries s;
    s.points = reported_part(series, now_ms);
    s.step = serlnk_step(usual_gap_days(s.points));
    s.in = change_unit(s.points, series.kind);
    s.adjustment = series.adjustment;
    return s;
}

const SerlnkGrid& serlnk_grid(SerlnkSeries& s, LinkStep step) {
    SerlnkGrid& g = s.grids[static_cast<size_t>(step)];
    if (g.built)
        return g;
    g.built = true;
    const bool average = step > s.step;
    QVector<int> count;
    for (const QPointF& p : std::as_const(s.points)) {
        const qint64 key = serlnk_key(series_date(p.x()), step);
        if (g.key.isEmpty() || g.key.last() != key) {
            g.key.append(key);
            g.value.append(p.y());
            count.append(1);
        } else if (average) {
            ++count.last();
            g.value.last() += (p.y() - g.value.last()) / count.last();
        } else {
            g.value.last() = p.y(); // two dates in one period: the later one stands
        }
    }
    if (average && !count.isEmpty()) {
        // A month still running, or one with half its days missing, has an average of its own kind.
        QVector<double> sizes(count.cbegin(), count.cend());
        const double full = median(sizes);
        qsizetype kept = 0;
        for (qsizetype i = 0; i < count.size(); ++i) {
            if (count.at(i) < 0.8 * full)
                continue;
            g.key[kept] = g.key.at(i);
            g.value[kept++] = g.value.at(i);
        }
        g.key.resize(kept);
        g.value.resize(kept);
    }
    if (step == LinkStep::Month || step == LinkStep::Quarter) {
        QVector<QPointF> points;
        points.reserve(g.key.size());
        for (qsizetype i = 0; i < g.key.size(); ++i)
            points.append({serlnk_start(g.key.at(i), step), g.value.at(i)});
        const auto season = find_season(points, step == LinkStep::Month ? 30.4 : 91.3, s.in, s.adjustment);
        if (season.verdict == SeriesSeason::Verdict::Present) {
            for (const Effect& e : season.by_slot)
                g.usual.append(e.median);
        }
    }
    return g;
}

/// The place of every value in the order, counted from the middle: -1, 0, 1 for three. Equal values share
/// the mean of theirs, NaN stays NaN.
QVector<double> serlnk_ranks(const QVector<double>& v) {
    QVector<qsizetype> order;
    order.reserve(v.size());
    for (qsizetype i = 0; i < v.size(); ++i) {
        if (std::isfinite(v.at(i)))
            order.append(i);
    }
    std::sort(order.begin(), order.end(), [&v](qsizetype a, qsizetype b) { return v.at(a) < v.at(b); });
    QVector<double> out(v.size(), kNoStat);
    for (qsizetype i = 0, j = 0; i < order.size(); i = j) {
        while (j < order.size() && v.at(order.at(j)) == v.at(order.at(i)))
            ++j;
        for (qsizetype k = i; k < j; ++k)
            out[order.at(k)] = 0.5 * double(i + j - order.size());
    }
    return out;
}

SerlnkPair serlnk_changes(SerlnkSeries& sa, SerlnkSeries& sb, LinkStep step) {
    SerlnkPair out;
    const SerlnkGrid& ga = serlnk_grid(sa, step);
    const SerlnkGrid& gb = serlnk_grid(sb, step);
    qsizetype i = 0;
    qsizetype j = 0;
    qsizetype pi = -1;
    qsizetype pj = -1;
    while (i < ga.key.size() && j < gb.key.size()) {
        if (ga.key.at(i) != gb.key.at(j)) {
            ga.key.at(i) < gb.key.at(j) ? ++i : ++j;
            continue;
        }
        const qint64 key = ga.key.at(i);
        if (pi >= 0) {
            const qint64 apart = key - ga.key.at(pi);
            // Trading days follow each other over weekends and holidays; other periods must be neighbours.
            const bool next = step == LinkStep::Day ? apart <= 10 : apart == 1;
            if (step != LinkStep::Day) {
                for (qint64 k = ga.key.at(pi) + 1; k < key; ++k) {
                    out.x.append(serlnk_start(k, step));
                    out.a.append(kNoStat);
                    out.b.append(kNoStat);
                }
            }
            const auto change = [&](const SerlnkGrid& g, qsizetype from, qsizetype to, ChangeIn in) {
                const double c = next ? change_between(g.value.at(from), g.value.at(to), in) : kNoStat;
                return g.usual.isEmpty() ? c : c - g.usual.at(key % g.usual.size());
            };
            out.x.append(serlnk_start(key, step));
            out.a.append(change(ga, pi, i, sa.in));
            out.b.append(change(gb, pj, j, sb.in));
        }
        pi = i++;
        pj = j++;
    }
    if (const qsizetype over = out.x.size() - kLinkMaxPairs; over > 0) {
        out.x.remove(0, over);
        out.a.remove(0, over);
        out.b.remove(0, over);
    }
    out.rank_a = serlnk_ranks(out.a);
    out.rank_b = serlnk_ranks(out.b);
    return out;
}

/// The entries of `first` that lie `steps` before those of `then`, where both have one.
struct SerlnkShifted {
    QVector<qsizetype> at; ///< index of the entry of `then`
    QVector<double> first;
    QVector<double> then;
};
SerlnkShifted serlnk_shift(const QVector<double>& first, const QVector<double>& then, int steps) {
    SerlnkShifted out;
    for (qsizetype i = steps; i < then.size(); ++i) {
        const double from = first.at(i - steps);
        if (!std::isfinite(from) || !std::isfinite(then.at(i)))
            continue;
        out.at.append(i);
        out.first.append(from);
        out.then.append(then.at(i));
    }
    return out;
}

int serlnk_pairs(const SerlnkPair& p) {
    int n = 0;
    for (qsizetype i = 0; i < p.a.size(); ++i)
        n += std::isfinite(p.a.at(i)) && std::isfinite(p.b.at(i)) ? 1 : 0;
    return n;
}

/// Correlation of n pairs x[i], y[i]; entries that are NaN on either side do not count. One pass, because
/// every pair of series is asked at dozens of shifts. The values lie around zero (ranks from the middle,
/// changes), so nothing is lost to rounding.
double serlnk_corr(const double* x, const double* y, qsizetype n, int min_pairs) {
    double count = 0;
    double sx = 0;
    double sy = 0;
    double sxx = 0;
    double syy = 0;
    double sxy = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const double u = x[i];
        const double v = y[i];
        if (u != u || v != v)
            continue;
        count += 1;
        sx += u;
        sy += v;
        sxx += u * u;
        syy += v * v;
        sxy += u * v;
    }
    if (count < min_pairs)
        return kNoStat;
    const double vx = sxx - sx * sx / count;
    const double vy = syy - sy * sy / count;
    if (vx <= 1e-12 * sxx || vy <= 1e-12 * syy)
        return kNoStat; // one of them never moves
    return std::clamp((sxy - sx * sy / count) / std::sqrt(vx * vy), -1.0, 1.0);
}

/// Correlation of a series with itself `lag` steps earlier.
double serlnk_echo(const QVector<double>& v, int lag) {
    return serlnk_corr(v.constData() + lag, v.constData(), v.size() - lag, 8);
}

/// lead_lag() of the kit for long lists: the same answer, without copying them for every shift.
LeadLag serlnk_lags(const QVector<double>& a, const QVector<double>& b, int longest) {
    LeadLag out;
    for (int lag = -longest; lag <= longest; ++lag) {
        const int k = std::abs(lag);
        const double c = serlnk_corr(a.constData() + (lag > 0 ? k : 0), b.constData() + (lag > 0 ? 0 : k), a.size() - k,
                                     kLinkMinPairs);
        out.lag.append(lag);
        out.corr.append(c);
        if (lag == 0)
            out.at_zero = c;
        const double ahead = std::isfinite(out.best) ? std::abs(c) - std::abs(out.best) : 1;
        // Ties go to the shortest shift.
        if (std::isfinite(c) && (ahead > 1e-12 || (ahead >= -1e-12 && std::abs(lag) < std::abs(out.best_lag)))) {
            out.best = c;
            out.best_lag = lag;
        }
    }
    return out;
}

/// Longest shift worth asking about: a month of days, a quarter of weeks, a year of months, ...
int serlnk_longest_lag(LinkStep step) {
    switch (step) {
        case LinkStep::Day:
            return 20;
        case LinkStep::Week:
            return 13;
        case LinkStep::Month:
            return 12;
        case LinkStep::Quarter:
            return 8;
        case LinkStep::HalfYear:
            return 4;
        case LinkStep::Year:
            break;
    }
    return 3;
}

SeriesLink serlnk_link(SerlnkSeries& a, SerlnkSeries& b, SerlnkPair* changes, LeadLag* lags) {
    SeriesLink link;
    link.step = std::max(a.step, b.step);
    *changes = serlnk_changes(a, b, link.step);
    link.pairs = serlnk_pairs(*changes);
    link.a_deseasoned = !serlnk_grid(a, link.step).usual.isEmpty();
    link.b_deseasoned = !serlnk_grid(b, link.step).usual.isEmpty();
    link.corr = correlation(changes->rank_a, changes->rank_b, kLinkMinPairs);
    if (!link.usable())
        return link;
    link.effective = effective_pairs(changes->rank_a, changes->rank_b);
    const double sure = 1 / std::sqrt(link.effective);
    link.noise = 2 * sure;
    const int longest = std::min(serlnk_longest_lag(link.step), link.pairs / 4);
    *lags = serlnk_lags(changes->rank_a, changes->rank_b, longest);
    lags->pairs = link.pairs;
    lags->noise = link.noise;
    // The best of many shifts is large by luck more often than any single one: each has to clear a
    // hurdle that all of them together miss in 99 of 100 cases (Bonferroni). Simulated on unrelated
    // series of 30 to 240 steps, with and without echoes, fewer than 1 % were taken for a lead.
    link.best_noise = two_sided_z(0.01 / (2 * longest + 1)) * sure;
    const double best = std::abs(lags->best);
    if (lags->best_lag != 0 && best >= link.best_noise && best - std::abs(link.corr) >= sure) {
        link.lead = lags->best_lag;
        link.lead_corr = lags->best;
    }
    const bool b_first = link.lead > 0;
    const SerlnkShifted s =
        serlnk_shift(b_first ? changes->b : changes->a, b_first ? changes->a : changes->b, std::abs(link.lead));
    link.by_size = correlation(s.first, s.then, kLinkMinPairs);
    if (std::isfinite(link.by_size)) {
        const double rank = std::abs(link.used());
        const double size = link.used() < 0 ? -link.by_size : link.by_size; // negative: the opposite direction
        const bool other_story =
            link.related() ? size < link.noise || std::abs(size - rank) >= 0.25 : std::abs(size) >= link.noise;
        link.swayed = other_story && std::abs(size - rank) >= sure;
    }
    return link;
}

int serlnk_window(LinkStep step) {
    switch (step) {
        case LinkStep::Day:
            return 120;
        case LinkStep::Week:
            return 52;
        case LinkStep::Month:
            return 36;
        case LinkStep::Quarter:
            return 20;
        case LinkStep::HalfYear:
        case LinkStep::Year:
            break;
    }
    return 15;
}

} // namespace

double two_sided_z(double p) {
    if (!(p > 0) || !(p < 1))
        return kNoStat;
    double lo = 0;
    double hi = 40;
    for (int i = 0; i < 100; ++i) {
        const double z = 0.5 * (lo + hi);
        // normal_cdf(-z) keeps its accuracy far out, 1 - normal_cdf(z) would not.
        (2 * normal_cdf(-z) > p ? lo : hi) = z;
    }
    return 0.5 * (lo + hi);
}

double effective_pairs(const QVector<double>& a, const QVector<double>& b) {
    const qsizetype size = std::min(a.size(), b.size());
    int n = 0;
    for (qsizetype i = 0; i < size; ++i)
        n += std::isfinite(a.at(i)) && std::isfinite(b.at(i)) ? 1 : 0;
    if (n < 8)
        return n;
    double sum = 0;
    const int longest = std::min(12, n / 4);
    for (int k = 1; k <= longest; ++k) {
        const double product = serlnk_echo(a, k) * serlnk_echo(b, k);
        if (std::isfinite(product))
            sum += (1 - double(k) / n) * product;
    }
    return std::clamp(n / std::max(1.0, 1 + 2 * sum), 4.0, double(n));
}

double SeriesLink::clearness() const {
    return usable() ? std::abs(used()) / (lead != 0 ? best_noise : noise) : 0;
}

const SeriesLink* SeriesLinks::find(int a, int b) const {
    for (const SeriesLink& l : links) {
        if ((l.a == a && l.b == b) || (l.a == b && l.b == a))
            return &l;
    }
    return nullptr;
}

SeriesLinks series_links(const QVector<ContextSeries>& series, double now_ms) {
    SeriesLinks out;
    const int n = static_cast<int>(series.size());
    QVector<SerlnkSeries> ready;
    ready.reserve(n);
    for (const ContextSeries& s : series)
        ready.append(serlnk_prepare(s, now_ms));
    out.matrix = QVector<QVector<double>>(n, QVector<double>(n, kNoStat));
    for (int i = 0; i < n; ++i) {
        out.matrix[i][i] = 1;
        for (int j = i + 1; j < n; ++j) {
            SerlnkPair changes;
            LeadLag lags;
            SeriesLink link = serlnk_link(ready[i], ready[j], &changes, &lags);
            link.a = i;
            link.b = j;
            out.matrix[i][j] = out.matrix[j][i] = link.corr;
            out.links.append(link);
        }
    }
    if (n >= 2) {
        const auto fewest =
            std::min_element(out.links.cbegin(), out.links.cend(),
                             [](const SeriesLink& x, const SeriesLink& y) { return x.pairs < y.pairs; });
        out.independent = effective_count(out.matrix, fewest->pairs);
    }
    return out;
}

SeriesLinkDetail series_link_detail(const QVector<ContextSeries>& series, int a, int b, double now_ms) {
    SeriesLinkDetail d;
    if (a < 0 || b < 0 || a >= series.size() || b >= series.size() || a == b)
        return d;
    SerlnkSeries sa = serlnk_prepare(series.at(a), now_ms);
    SerlnkSeries sb = serlnk_prepare(series.at(b), now_ms);
    SerlnkPair changes;
    d.link = serlnk_link(sa, sb, &changes, &d.lags);
    d.link.a = a;
    d.link.b = b;
    if (!d.link.usable())
        return d;
    const int lead = d.link.lead;
    const bool b_first = lead > 0;
    d.leader = b_first ? b : a;
    d.follower = b_first ? a : b;
    d.leader_in = b_first ? sb.in : sa.in;
    d.follower_in = b_first ? sa.in : sb.in;
    const SerlnkShifted s =
        serlnk_shift(b_first ? changes.b : changes.a, b_first ? changes.a : changes.b, std::abs(lead));
    for (const qsizetype i : s.at)
        d.x.append(changes.x.at(i));
    d.leader_change = s.first;
    d.follower_change = s.then;
    d.fit = line_fit(d.leader_change, d.follower_change);
    if (d.link.swayed) {
        const double mx = mean(s.first);
        const double my = mean(s.then);
        const double way = d.link.by_size > d.link.used() ? 1 : -1;
        double most = 0;
        for (qsizetype i = 0; i < s.at.size(); ++i) {
            const double pull = way * (s.first.at(i) - mx) * (s.then.at(i) - my);
            if (pull > most) {
                most = pull;
                d.largest = static_cast<int>(i);
            }
        }
    }

    const int window = serlnk_window(d.link.step);
    if (d.x.size() * 2 >= qsizetype{3} * window) {
        d.window = window;
        d.rolling_noise = 2 / std::sqrt(window * d.link.effective / d.link.pairs);
        const SerlnkShifted ranks = serlnk_shift(b_first ? changes.rank_b : changes.rank_a,
                                                 b_first ? changes.rank_a : changes.rank_b, std::abs(lead));
        const QVector<double> r = rolling_correlation(ranks.first, ranks.then, window);
        for (qsizetype i = 0; i < r.size(); ++i) {
            if (std::isfinite(r.at(i)))
                d.rolling.append({d.x.at(i), r.at(i)});
        }
    }
    return d;
}

QVector<LinkFact> link_facts(const SeriesLinkDetail& d, const SeriesLinks& all) {
    using Kind = LinkFact::Kind;
    QVector<LinkFact> out;
    const auto add = [&out](Kind kind, double weight, double a, double b, int n) {
        LinkFact f;
        f.kind = kind;
        f.weight = weight;
        f.a = a;
        f.b = b;
        f.n = n;
        out.append(f);
    };
    if (d.link.a < 0)
        return out;
    if (!d.link.usable()) {
        add(Kind::TooFew, 60, kNoStat, kNoStat, d.link.pairs);
    } else {
        const bool related = d.link.related();
        if (d.link.lead != 0) {
            add(Kind::Leads, 70, d.link.lead_corr, d.link.corr, std::abs(d.link.lead));
            out.last().first = d.leader;
            out.last().then = d.follower;
        } else {
            add(!related          ? Kind::Unrelated
                : d.link.corr > 0 ? Kind::Together
                                  : Kind::Against,
                65, d.link.corr, d.link.noise, d.link.pairs);
        }
        if (d.link.swayed)
            add(Kind::Extremes, 62, d.link.by_size, d.link.used(), d.largest);
        // A slope is worth quoting only for a link that is there, and that no extreme change tilts.
        if (related && !d.link.swayed && std::isfinite(d.fit.slope))
            add(Kind::Response, 50, d.fit.slope, d.fit.r2, d.fit.n);
        if (related && !d.rolling.isEmpty()) {
            const double all_of_it = d.link.used();
            const double now = d.rolling.last().y();
            int same = 0;
            for (const QPointF& p : d.rolling)
                same += (p.y() > 0) == (all_of_it > 0) ? 1 : 0;
            const double share = double(same) / double(d.rolling.size());
            // In the latest window the link is no longer distinguishable from chance, or it has turned.
            if ((all_of_it > 0 ? now : -now) < d.rolling_noise)
                add(Kind::Fading, 58, now, all_of_it, d.window);
            else if (share >= 0.9)
                add(Kind::Lasting, 40, share, now, d.window);
        }
    }
    // The clearest leads in the other pairs: the matrix shows only what happens at the same time.
    QVector<const SeriesLink*> others;
    for (const SeriesLink& l : all.links) {
        const bool this_one = (l.a == d.link.a && l.b == d.link.b) || (l.a == d.link.b && l.b == d.link.a);
        if (l.lead != 0 && !this_one)
            others.append(&l);
    }
    std::stable_sort(others.begin(), others.end(),
                     [](const SeriesLink* x, const SeriesLink* y) { return x->clearness() > y->clearness(); });
    for (qsizetype i = 0; i < std::min<qsizetype>(2, others.size()); ++i) {
        const SeriesLink& l = *others.at(i);
        add(Kind::Elsewhere, 48 - double(i), l.lead_corr, l.corr, std::abs(l.lead));
        out.last().first = l.lead > 0 ? l.b : l.a;
        out.last().then = l.lead > 0 ? l.a : l.b;
    }
    const int series = static_cast<int>(all.matrix.size());
    if (series >= 3 && all.independent <= 0.6 * series)
        add(Kind::OneTheme, 45, all.independent, kNoStat, series);
    std::stable_sort(out.begin(), out.end(), [](const LinkFact& a, const LinkFact& b) { return a.weight > b.weight; });
    return out;
}

QStringList distinct_names(const QStringList& names) {
    if (names.size() < 2)
        return names;
    static const QRegularExpression kParts(QStringLiteral("\\s+[–—|·-]\\s+|[,;:]\\s+"));
    QVector<QStringList> parts;
    for (const QString& n : names)
        parts.append(n.simplified().split(kParts, Qt::SkipEmptyParts));
    QStringList out;
    for (const QStringList& own : std::as_const(parts)) {
        QStringList kept;
        for (const QString& p : own) {
            const bool shared =
                std::all_of(parts.cbegin(), parts.cend(), [&p](const QStringList& other) { return other.contains(p); });
            if (!shared)
                kept.append(p);
        }
        out.append(kept.join(QStringLiteral(" · ")));
    }
    QStringList unique = out;
    unique.removeDuplicates();
    return out.contains(QString()) || unique.size() != out.size() ? names : out;
}

} // namespace fincept::services::analytics
