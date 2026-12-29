#include "services/analytics/PeerComparison.h"

#include <QMap>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::analytics {

namespace {

constexpr int kPcmpYear = 12; // periods are counted in months
constexpr int kPcmpFive = 60;
constexpr int kPcmpTen = 120;

using PcmpMonths = QMap<int, double>;

int pcmp_key(double x) {
    const QDate d = series_date(x);
    return d.year() * 12 + d.month() - 1;
}

double pcmp_ms(int key) {
    return series_ms(QDate(key / 12, key % 12 + 1, 1));
}

double pcmp_at(const PcmpMonths& m, int key) {
    const auto it = m.constFind(key);
    return it == m.constEnd() ? kNoStat : *it;
}

/// The newest period that three quarters of the usual number of series have; 0 = none with three.
int pcmp_common(const QMap<int, int>& count) {
    if (count.isEmpty())
        return 0;
    const int newest = count.lastKey();
    int most = 0;
    for (auto it = count.upperBound(newest - kPcmpTen); it != count.constEnd(); ++it)
        most = std::max(most, it.value());
    for (auto it = count.constEnd(); it != count.constBegin();) {
        --it;
        if (it.key() <= newest - kPcmpTen)
            break;
        if (it.value() >= 3 && it.value() * 4 >= most * 3)
            return it.key();
    }
    return 0;
}

/// Ranks by `value`, 1 = highest, equal values sharing the better one. NaN gets 0.
QVector<int> pcmp_ranks(const QVector<double>& value) {
    QVector<double> sorted = finite_only(value);
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    QVector<int> out(value.size(), 0);
    for (qsizetype i = 0; i < value.size(); ++i) {
        if (std::isfinite(value.at(i)))
            out[i] = static_cast<int>(std::lower_bound(sorted.cbegin(), sorted.cend(), value.at(i), std::greater<>()) -
                                      sorted.cbegin()) +
                     1;
    }
    return out;
}

PeerRow pcmp_row(int series, const PcmpMonths& m, int at, ChangeIn in) {
    PeerRow r;
    r.series = series;
    r.value = pcmp_at(m, at);
    r.change = change_between(pcmp_at(m, at - kPcmpYear), r.value, in);
    r.before = pcmp_at(m, at - kPcmpFive);
    QVector<double> own;
    for (auto it = m.upperBound(at - kPcmpTen); it != m.constEnd() && it.key() <= at; ++it)
        own.append(it.value());
    if (own.size() >= 3) {
        std::sort(own.begin(), own.end());
        r.low = own.first();
        r.middle = quantile_sorted(own, 0.5);
        r.high = own.last();
    }
    if (!m.isEmpty() && m.lastKey() > at) {
        r.newest = m.last();
        r.newest_x = pcmp_ms(m.lastKey());
    }
    return r;
}

void pcmp_spread(PeerComparison& c, const QVector<PcmpMonths>& months, int at, SeriesKind kind) {
    // The same series throughout: those that have today's period and the one it is compared with.
    const auto core_of = [&](int back) {
        QVector<int> core;
        for (const PeerRow& r : std::as_const(c.rows)) {
            if (std::isfinite(pcmp_at(months.at(r.series), at - back)))
                core.append(r.series);
        }
        return core;
    };
    const auto enough = [&c](const QVector<int>& core) {
        return core.size() >= 3 && core.size() * 5 >= c.rows.size() * 3;
    };
    int back = kPcmpTen;
    QVector<int> core = core_of(back);
    if (!enough(core)) {
        back = kPcmpFive;
        core = core_of(back);
        if (!enough(core))
            return;
    }
    c.spread_series = static_cast<int>(core.size());
    c.full_range = core.size() < 8;
    c.then = pcmp_ms(at - back);

    QMap<int, QVector<double>> by_period;
    for (const int s : std::as_const(core)) {
        const PcmpMonths& m = months.at(s);
        for (auto it = m.constBegin(); it != m.constEnd() && it.key() <= at; ++it)
            by_period[it.key()].append(it.value());
    }
    const auto spread_of = [&c](QVector<double> v, int key) {
        std::sort(v.begin(), v.end());
        PeerSpread s;
        s.x = pcmp_ms(key);
        s.low = c.full_range ? v.first() : quantile_sorted(v, 0.25);
        s.middle = quantile_sorted(v, 0.5);
        s.high = c.full_range ? v.last() : quantile_sorted(v, 0.75);
        return s;
    };
    for (auto it = by_period.constBegin(); it != by_period.constEnd(); ++it) {
        if (it.value().size() * 10 >= core.size() * 9) // a gap here and there does not change the picture
            c.spread.append(spread_of(it.value(), it.key()));
    }

    const PeerSpread now = spread_of(by_period.value(at), at);
    const PeerSpread then = spread_of(by_period.value(at - back), at - back);
    const bool ratio = c.by_ratio && now.low > 0 && then.low > 0;
    c.width = ratio ? now.high / now.low : now.high - now.low;
    c.width_then = ratio ? then.high / then.low : then.high - then.low;
    const auto off = [ratio](double v, double middle) { return std::abs(ratio ? std::log(v / middle) : v - middle); };
    for (const int s : std::as_const(core)) {
        const double was = off(pcmp_at(months.at(s), at - back), then.middle);
        const double is = off(pcmp_at(months.at(s), at), now.middle);
        c.further += is > was ? 1 : 0;
        c.closer += is < was ? 1 : 0;
    }
    // Levels lie further apart in dollars or tonnes as the world grows. Only their ratio can tell, and a
    // trade balance or a list with zeros has none.
    if (c.full_range || (kind == SeriesKind::Level && !ratio))
        return;
    const double w = ratio ? std::log(c.width) : c.width;
    const double w_then = ratio ? std::log(c.width_then) : c.width_then;
    const bool sure = sign_test(std::max(c.further, c.closer), c.further + c.closer) < 0.05;
    if (sure && c.further > c.closer && w >= 1.15 * w_then)
        c.apart = PeerComparison::Apart::Wider;
    else if (sure && c.closer > c.further && w * 1.15 <= w_then)
        c.apart = PeerComparison::Apart::Narrower;
    else
        c.apart = PeerComparison::Apart::Same;
}

} // namespace

double sign_test(int one_side, int n) {
    if (n <= 0 || n > 1000) // 2^-n would leave the range of a double
        return kNoStat;
    const int k = std::max(one_side, n - one_side);
    double term = std::pow(0.5, n); // all n on one side
    double tail = 0;
    for (int i = n; i >= k; --i) {
        tail += term;
        term *= double(i) / double(n - i + 1);
    }
    return std::min(1.0, 2 * tail);
}

const PeerRow* PeerComparison::row_of(int series) const {
    for (const QVector<PeerRow>* list : {&rows, &groups}) {
        for (const PeerRow& r : *list) {
            if (r.series == series)
                return &r;
        }
    }
    return nullptr;
}

PeerComparison compare_peers(const QVector<PeerSeries>& series, SeriesKind kind, double projected_from, double now_ms) {
    PeerComparison c;
    QVector<PcmpMonths> months(series.size());
    QMap<int, int> count;
    QVector<double> gaps;
    for (qsizetype i = 0; i < series.size(); ++i) {
        ContextSeries s;
        s.points = series.at(i).points;
        s.projected_from = projected_from;
        const QVector<QPointF> points = reported_part(s, now_ms);
        for (const QPointF& p : points)
            months[i].insert(pcmp_key(p.x()), p.y()); // of a month the last value stands
        if (series.at(i).group)
            continue;
        for (auto it = months.at(i).constBegin(); it != months.at(i).constEnd(); ++it)
            ++count[it.key()];
        gaps.append(usual_gap_days(points));
    }
    const int at = pcmp_common(count);
    if (at == 0)
        return c;
    c.at = pcmp_ms(at);
    c.pace = pace_of_gap(median(finite_only(gaps)));

    // One unit for the changes of all. A few zeros (no emissions, no exports) do not make it a balance.
    int members = 0;
    int above = 0;
    for (qsizetype i = 0; i < series.size(); ++i) {
        const double v = series.at(i).group ? kNoStat : pcmp_at(months.at(i), at);
        members += std::isfinite(v) ? 1 : 0;
        above += v > 0 ? 1 : 0;
    }
    const bool level = kind == SeriesKind::Level;
    c.in = level ? (above * 10 >= members * 9 ? ChangeIn::Percent : ChangeIn::OwnUnit) : change_unit({}, kind);
    c.by_ratio = level && above == members;

    for (int i = 0; i < series.size(); ++i) {
        const bool here = std::isfinite(pcmp_at(months.at(i), at));
        if (here)
            (series.at(i).group ? c.groups : c.rows).append(pcmp_row(i, months.at(i), at, c.in));
        else if (!series.at(i).group)
            c.missing.append(i);
    }
    std::stable_sort(c.rows.begin(), c.rows.end(),
                     [](const PeerRow& a, const PeerRow& b) { return a.value > b.value; });
    std::stable_sort(c.groups.begin(), c.groups.end(),
                     [](const PeerRow& a, const PeerRow& b) { return a.value > b.value; });

    QVector<double> now;
    QVector<double> now_both;
    QVector<double> before;
    for (const PeerRow& r : std::as_const(c.rows)) {
        const bool both = std::isfinite(r.before);
        now.append(r.value);
        now_both.append(both ? r.value : kNoStat);
        before.append(r.before);
        c.with_both += both ? 1 : 0;
    }
    const QVector<int> rank = pcmp_ranks(now);
    const QVector<int> rank_among = pcmp_ranks(now_both);
    const QVector<int> rank_before = pcmp_ranks(before);
    for (qsizetype i = 0; i < c.rows.size(); ++i) {
        c.rows[i].rank = rank.at(i);
        c.rows[i].rank_among = rank_among.at(i);
        c.rows[i].rank_before = rank_before.at(i);
    }
    c.lower = quantile(now, 0.25);
    c.middle = quantile(now, 0.5);
    c.upper = quantile(now, 0.75);
    pcmp_spread(c, months, at, kind);
    return c;
}

QVector<PeerFact> peer_facts(const PeerComparison& c, int picked) {
    using Kind = PeerFact::Kind;
    QVector<PeerFact> out;
    if (!c.usable())
        return out;
    const auto add = [&out](Kind kind, double weight, int series, double a, double b, int n, int k, int m) {
        PeerFact f;
        f.kind = kind;
        f.weight = weight;
        f.series = series;
        f.a = a;
        f.b = b;
        f.n = n;
        f.k = k;
        f.m = m;
        out.append(f);
    };
    const int count = static_cast<int>(c.rows.size());
    const PeerRow* own = nullptr;
    const PeerRow* climb = nullptr;
    const PeerRow* drop = nullptr;
    const PeerRow* rise = nullptr;
    const PeerRow* fall = nullptr;
    for (const PeerRow& r : c.rows) {
        if (r.series == picked)
            own = &r;
        if (r.climbed() > (climb ? climb->climbed() : 0))
            climb = &r;
        if (r.climbed() < (drop ? drop->climbed() : 0))
            drop = &r;
        if (r.change > (rise ? rise->change : 0))
            rise = &r;
        if (r.change < (fall ? fall->change : 0))
            fall = &r;
    }
    // Among a handful a place or two says nothing; of many, a tenth of the list does.
    const int places = std::max(3, c.with_both / 10);
    if (own) {
        add(Kind::Place, 70, picked, own->value, c.middle, own->rank, 0, count);
        if (c.with_both >= 8 && own->rank_before > 0)
            add(Kind::PlaceMoved, 62, picked, kNoStat, kNoStat, own->rank_before, own->rank_among, c.with_both);
    }
    if (c.with_both >= 8) {
        if (climb && climb != own && climb->climbed() >= places)
            add(Kind::Climb, 55, climb->series, kNoStat, kNoStat, climb->rank_before, climb->rank_among, c.with_both);
        if (drop && drop != own && -drop->climbed() >= places)
            add(Kind::Drop, 54, drop->series, kNoStat, kNoStat, drop->rank_before, drop->rank_among, c.with_both);
    }
    if (rise)
        add(Kind::Rise, 50, rise->series, rise->change, rise->value, 0, 0, count);
    if (fall)
        add(Kind::Fall, 49, fall->series, fall->change, fall->value, 0, 0, count);
    if (std::isfinite(c.width) && std::isfinite(c.width_then)) {
        const int compared = c.further + c.closer;
        switch (c.apart) {
            case PeerComparison::Apart::Wider:
                add(Kind::Apart, 66, -1, c.width, c.width_then, c.further, 0, compared);
                break;
            case PeerComparison::Apart::Narrower:
                add(Kind::Closer, 66, -1, c.width, c.width_then, c.closer, 0, compared);
                break;
            case PeerComparison::Apart::Same:
                add(Kind::SameWidth, 45, -1, c.width, c.width_then, c.further, 0, compared);
                break;
            case PeerComparison::Apart::Unknown:
                add(Kind::Width, 45, -1, c.width, c.width_then, 0, 0, c.spread_series);
                break;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const PeerFact& a, const PeerFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::services::analytics
