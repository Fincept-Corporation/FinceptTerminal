#include "services/analytics/ListDynamics.h"

#include "core/instrument/QuoteMeaning.h"
#include "core/market/MarketSessions.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::services::analytics {

namespace {

constexpr int kLdynPastDays = 60;     ///< days of its own past a correlation is compared with
constexpr int kLdynFewestShared = 30; ///< daily moves behind a correlation
constexpr int kLdynMaxPairs = 6;
constexpr int kLdynReach = 365 + kTogetherDays; ///< days of history looked at: a year of 90-day windows
constexpr double kLdynHole = std::numeric_limits<double>::quiet_NaN();

/// Something that can be held. The return of a yield or a volatility gauge is nobody's.
bool ldyn_held(const QString& symbol) {
    return !core::instrument::is_yield(symbol) && !core::instrument::is_volatility_gauge(symbol);
}

/// The last close on or before `day`; NaN when the series starts later.
double ldyn_close_on(const DailySeries& s, QDate day) {
    const auto after = std::upper_bound(s.day.cbegin(), s.day.cend(), day);
    return after == s.day.cbegin() ? kNoStat : s.close.at(static_cast<int>(after - s.day.cbegin()) - 1);
}

/// The latest session any usable quote is of.
QDate ldyn_newest_session(const QVector<ListMember>& members) {
    QDate newest;
    for (const ListMember& m : members) {
        if (!m.quoted)
            continue;
        const QDate session = quote_session(m.quote);
        if (session.isValid() && (!newest.isValid() || session > newest))
            newest = session;
    }
    return newest;
}

// ── Moving together ──────────────────────────────────────────────────────────

/// Log closes of one name by day, counted from the first day looked at; NaN = not traded.
struct LdynPath {
    int member = 0;
    bool every_day = false; ///< trades at weekends too
    int first = -1;
    int last = -1;
    QVector<double> level{};
};

/// Pearson's correlation of the moves that end in [from, to]. Both are measured from one day that both
/// traded to the next, so that they cover the same time (as the watchlist's matrix does).
double ldyn_pair(const LdynPath& a, const LdynPath& b, int from, int to) {
    const double* x = a.level.constData();
    const double* y = b.level.constData();
    const int start = std::max({0, a.first, b.first});
    int before = -1; // the last day both traded before the window
    for (int d = std::min(from, to + 1) - 1; d >= start; --d) {
        if (!std::isnan(x[d]) && !std::isnan(y[d])) {
            before = d;
            break;
        }
    }
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    int n = 0;
    const int end = std::min({to, a.last, b.last});
    for (int d = std::max(from, start); d <= end; ++d) {
        if (std::isnan(x[d]) || std::isnan(y[d]))
            continue;
        if (before >= 0) {
            const double p = x[d] - x[before];
            const double q = y[d] - y[before];
            sx += p;
            sy += q;
            sxx += p * p;
            syy += q * q;
            sxy += p * q;
            ++n;
        }
        before = d;
    }
    if (n < kLdynFewestShared)
        return kNoStat;
    const double vx = sxx - sx * sx / n;
    const double vy = syy - sy * sy / n;
    if (!(vx > 1e-14) || !(vy > 1e-14))
        return kNoStat;
    return std::clamp((sxy - sx * sy / n) / std::sqrt(vx * vy), -1.0, 1.0);
}

struct LdynAverage {
    double value = kNoStat;
    int names = 0;
    int days = 0;
};

/// The average correlation of all pairs over the moves [from, to] (columns of `moves`). With every move
/// scaled to unit length, the squared sum over the names holds every pair once in each order; where a name
/// misses a day, `reach` says how much of a pair the shared days make up. That replaces N² correlations a
/// day by N.
LdynAverage ldyn_average(const QVector<QVector<double>>& moves, int from, int to) {
    LdynAverage out;
    out.days = to - from + 1;
    const int need = std::max(kLdynFewestShared, static_cast<int>(std::ceil(out.days * 2.0 / 3)));
    QVector<double> sums(out.days, 0.0);
    QVector<double> reaches(out.days, 0.0);
    double* const sum = sums.data();
    double* const reach = reaches.data();
    for (const QVector<double>& column : moves) {
        const double* const r = column.constData();
        double total = 0;
        double squares = 0;
        int n = 0;
        for (int t = from; t <= to; ++t) {
            const double v = r[t];
            if (std::isnan(v))
                continue;
            total += v;
            squares += v * v;
            ++n;
        }
        const double spread = n > 0 ? squares - total * total / n : 0;
        if (n < need || !(spread > 1e-14))
            continue;
        const double average = total / n;
        const double scale = 1 / std::sqrt(spread);
        const double share = 1 / std::sqrt(double(n));
        for (int t = from; t <= to; ++t) {
            if (std::isnan(r[t]))
                continue;
            sum[t - from] += (r[t] - average) * scale;
            reach[t - from] += share;
        }
        ++out.names;
    }
    if (out.names < 2)
        return out;
    double shared = 0;
    double possible = 0;
    for (int t = 0; t < out.days; ++t) {
        shared += sum[t] * sum[t];
        possible += reach[t] * reach[t];
    }
    if (possible > out.names)
        out.value = std::clamp((shared - out.names) / (possible - out.names), -1.0, 1.0);
    return out;
}

/// Whether some of the names' markets close more than four hours apart on `day`.
bool ldyn_apart(const QVector<ListMember>& members, const QVector<LdynPath>& paths, QDate day) {
    double earliest = std::numeric_limits<double>::infinity();
    double latest = -earliest;
    const QDateTime midnight(day, QTime(0, 0), QTimeZone::UTC);
    QVector<const core::market::Venue*> seen;
    for (const LdynPath& p : paths) {
        const ListMember& m = members.at(p.member);
        const core::market::Venue* venue = core::market::venue_for_symbol(m.symbol, m.quote.exchange);
        if (!venue || seen.contains(venue))
            continue;
        seen.append(venue);
        const double close =
            venue->is_24x7() ? 24 * 3600 : double(midnight.secsTo(core::market::day_schedule(*venue, day).close_utc));
        earliest = std::min(earliest, close);
        latest = std::max(latest, close);
    }
    return latest - earliest > 4 * 3600;
}

} // namespace

// ── Places and moves ─────────────────────────────────────────────────────────

ListState list_state(const QVector<ListMember>& members) {
    ListState out;
    const int n = static_cast<int>(members.size());
    QVector<DailySeries> series;
    series.reserve(n);
    QDate newest_bar;
    for (const ListMember& m : members) {
        series.append(daily_series(m.bars));
        const DailySeries& s = series.last();
        if (s.size() > 0 && (!newest_bar.isValid() || s.day.last() > newest_bar))
            newest_bar = s.day.last();
    }
    const QDate newest_session = ldyn_newest_session(members);

    // Returns over three months and one, now (column 0) and k weeks ago.
    constexpr int kSteps = kTrailWeeks + 1;
    QVector<QVector<double>> quarter(kSteps, QVector<double>(n, kNoStat));
    QVector<QVector<double>> month(kSteps, QVector<double>(n, kNoStat));
    double expected = 0;
    int with_busy = 0;
    for (int i = 0; i < n; ++i) {
        const ListMember& m = members.at(i);
        const DailySeries& s = series.at(i);
        ListName name;
        name.symbol = m.symbol;
        name.name = m.name;
        // A price from an earlier week is not today's move, whoever still calls it that.
        const QDate session = m.quoted ? quote_session(m.quote) : QDate();
        const bool recent = m.quoted && (!session.isValid() || session >= newest_session.addDays(-4));
        name.usual = usual_moves(s, m.quoted ? sessions_before(s, m.quote) : s.size());
        if (recent)
            name.today = read_move(name.usual, m.quote);
        if (name.today.known()) {
            ++out.judged;
            out.unusual += std::abs(name.today.times) > kOutOfLine ? 1 : 0;
            if (std::isfinite(name.usual.busy)) {
                expected += name.usual.busy / 100;
                ++with_busy;
            }
        }
        // Halted for weeks: where its last price stands says nothing about today.
        if (ldyn_held(m.symbol) && s.size() > 0 && s.day.last() >= newest_bar.addDays(-14)) {
            const QDate end = s.day.last();
            const bool live = m.quoted && std::isfinite(m.quote.price) && m.quote.price > 0;
            for (int k = 0; k < kSteps; ++k) {
                const QDate at = end.addDays(qint64{-7} * k);
                const double to = k == 0 && live ? m.quote.price : ldyn_close_on(s, at);
                quarter[k][i] = (to / ldyn_close_on(s, at.addMonths(-3)) - 1) * 100;
                month[k][i] = (to / ldyn_close_on(s, at.addMonths(-1)) - 1) * 100;
            }
            name.three_months = quarter.at(0).at(i);
            name.one_month = month.at(0).at(i);
        }
        out.names.append(name);
    }
    if (with_busy > 0)
        out.expected = expected * out.judged / with_busy;

    // Places against the median of the names that have a return on that day.
    double mid_quarter[kSteps];
    double mid_month[kSteps];
    for (int k = 0; k < kSteps; ++k) {
        const auto middle = [](const QVector<double>& v) {
            return finite_only(v).size() >= kFewestToRank ? median(v) : kNoStat;
        };
        mid_quarter[k] = middle(quarter.at(k));
        mid_month[k] = middle(month.at(k));
    }
    out.median_3m = mid_quarter[0];
    out.median_1m = mid_month[0];
    for (int i = 0; i < n; ++i) {
        ListName& name = out.names[i];
        name.ahead_3m = quarter.at(0).at(i) - mid_quarter[0];
        name.ahead_1m = month.at(0).at(i) - mid_month[0];
        if (!std::isfinite(name.ahead_3m) || !std::isfinite(name.ahead_1m)) {
            out.unplaced += ldyn_held(name.symbol) ? 1 : 0;
            continue;
        }
        ++out.placed;
        name.place = name.ahead_3m > 0 ? (name.ahead_1m > 0 ? ListPlace::Leading : ListPlace::Fading)
                                       : (name.ahead_1m > 0 ? ListPlace::Improving : ListPlace::Lagging);
        out.leading += name.place == ListPlace::Leading ? 1 : 0;
        for (int k = kTrailWeeks; k > 0; --k) {
            const QPointF p(quarter.at(k).at(i) - mid_quarter[k], month.at(k).at(i) - mid_month[k]);
            if (std::isfinite(p.x()) && std::isfinite(p.y()))
                name.trail.append(p);
        }
    }
    return out;
}

ListTogether list_together(const QVector<ListMember>& members) {
    ListTogether out;

    // Up to the last day that is over everywhere: half a session is no day.
    QDate through;
    const QDate newest = ldyn_newest_session(members);
    for (const ListMember& m : members) {
        if (!m.quoted || m.quote.market_state != QLatin1String("REGULAR"))
            continue;
        const QDate session = quote_session(m.quote);
        if (session.isValid() && session >= newest.addDays(-1) && (!through.isValid() || session.addDays(-1) < through))
            through = session.addDays(-1);
    }

    QVector<DailySeries> series;
    QVector<int> owner;
    QDate last;
    for (int i = 0; i < members.size(); ++i) {
        if (!ldyn_held(members.at(i).symbol))
            continue;
        DailySeries s = daily_series(members.at(i).bars);
        if (s.size() == 0)
            continue;
        const QDate end = through.isValid() ? std::min(through, s.day.last()) : s.day.last();
        if (!last.isValid() || end > last)
            last = end;
        series.append(std::move(s));
        owner.append(i);
    }
    if (series.size() < 2)
        return out;

    const QDate first = last.addDays(-kLdynReach);
    QVector<LdynPath> paths;
    for (int i = 0; i < series.size(); ++i) {
        const DailySeries& s = series.at(i);
        LdynPath p;
        p.member = owner.at(i);
        p.level = QVector<double>(kLdynReach + 1, kLdynHole);
        int weekend = 0;
        for (int k = 0; k < s.size(); ++k) {
            if (s.day.at(k) < first || s.day.at(k) > last)
                continue;
            const int d = static_cast<int>(first.daysTo(s.day.at(k)));
            p.level[d] = std::log(s.close.at(k));
            weekend += s.day.at(k).dayOfWeek() >= 6 ? 1 : 0;
            if (p.first < 0)
                p.first = d;
            p.last = d;
        }
        if (p.first < 0)
            continue;
        p.every_day = weekend > (p.last - p.first) / 14; // more than one day of most weekends
        paths.append(p);
    }

    // The list's trading days: those on which at least half of the names that keep sessions traded. Coins
    // trade on them too; a move is measured from one of these days to the next for everybody.
    const bool only_coins = std::all_of(paths.cbegin(), paths.cend(), [](const LdynPath& p) { return p.every_day; });
    QVector<int> day;
    for (int d = 0; d <= kLdynReach; ++d) {
        int there = 0;
        int traded = 0;
        for (const LdynPath& p : std::as_const(paths)) {
            if (d < p.first || d > p.last || (p.every_day && !only_coins))
                continue;
            ++there;
            traded += std::isnan(p.level.at(d)) ? 0 : 1;
        }
        if (traded > 0 && 2 * traded >= there)
            day.append(d);
    }
    if (day.size() < 2)
        return out;
    QVector<QVector<double>> moves;
    for (const LdynPath& p : std::as_const(paths)) {
        QVector<double> r(day.size(), kLdynHole);
        for (int t = 1; t < day.size(); ++t)
            r[t] = p.level.at(day.at(t)) - p.level.at(day.at(t - 1)); // a hole on either side is a hole
        moves.append(r);
    }

    // Now, and on every earlier day whose 90 days are all there.
    const auto window_start = [&day](int t) {
        const int from = day.at(t) - kTogetherDays;
        return std::max(1, static_cast<int>(std::lower_bound(day.cbegin(), day.cend(), from) - day.cbegin()));
    };
    const int end = static_cast<int>(day.size()) - 1;
    const LdynAverage now = ldyn_average(moves, window_start(end), end);
    out.names = now.names;
    out.days = now.days;
    out.average = now.value;
    if (!std::isfinite(now.value))
        return out;
    const double together = 1 + (now.names - 1) * now.value;
    out.independent = together > 1 ? now.names / together : now.names;
    for (int t = 1; t <= end; ++t) {
        if (day.at(t) - kTogetherDays < day.first())
            continue;
        const LdynAverage then = t == end ? now : ldyn_average(moves, window_start(t), t);
        if (!std::isfinite(then.value) || then.names < 0.8 * now.names)
            continue; // another list than today's
        out.day.append(first.addDays(day.at(t)));
        out.past.append(then.value);
    }
    if (out.past.size() >= kLdynPastDays) {
        out.usual = median(out.past);
        out.rank = percentile_rank(out.past, out.average);
    }

    // The pairs, each on the days the two have in common.
    const int to = day.at(end);
    const int from = to - kTogetherDays;
    struct Pair {
        int a = 0;
        int b = 0;
        double value = 0;
    };
    QVector<Pair> pairs;
    QVector<double> total(paths.size(), 0.0);
    QVector<int> partners(paths.size(), 0);
    for (int i = 0; i < paths.size(); ++i) {
        for (int j = i + 1; j < paths.size(); ++j) {
            const double c = ldyn_pair(paths.at(i), paths.at(j), from, to);
            if (!std::isfinite(c))
                continue;
            pairs.append({i, j, c});
            total[i] += c;
            total[j] += c;
            ++partners[i];
            ++partners[j];
            out.nearly_one += c >= kNearlyOne ? 1 : 0;
        }
    }
    out.pairs = static_cast<int>(pairs.size());
    const int shown = std::min(kLdynMaxPairs, out.pairs);
    std::partial_sort(pairs.begin(), pairs.begin() + shown, pairs.end(),
                      [](const Pair& x, const Pair& y) { return x.value > y.value; });
    for (int k = 0; k < shown; ++k) {
        const LdynPath& a = paths.at(pairs.at(k).a);
        const LdynPath& b = paths.at(pairs.at(k).b);
        ListPair p;
        p.a = members.at(a.member).symbol;
        p.b = members.at(b.member).symbol;
        p.now = pairs.at(k).value;
        QVector<double> year;
        const int start = std::max(a.first, b.first);
        for (int d = start + kTogetherDays; d <= to; ++d) {
            if (std::isnan(a.level.at(d)) || std::isnan(b.level.at(d)))
                continue;
            const double c = ldyn_pair(a, b, d - kTogetherDays, d);
            if (std::isfinite(c))
                year.append(c);
        }
        if (year.size() >= kLdynPastDays) {
            std::sort(year.begin(), year.end());
            p.low = year.first();
            p.q1 = quantile_sorted(year, 0.25);
            p.mid = quantile_sorted(year, 0.5);
            p.q3 = quantile_sorted(year, 0.75);
            p.high = year.last();
        }
        out.closest.append(p);
    }
    for (int i = 0; i < paths.size(); ++i) {
        if (partners.at(i) < 3)
            continue; // least related of three names means little
        const double average = total.at(i) / partners.at(i);
        if (out.loner.isEmpty() || average < out.loner_average) {
            out.loner = members.at(paths.at(i).member).symbol;
            out.loner_average = average;
        }
    }
    out.apart = ldyn_apart(members, paths, first.addDays(to));
    return out;
}

// ── Facts ────────────────────────────────────────────────────────────────────

QVector<ListFact> list_facts(const ListState& state, const ListTogether& together) {
    using Kind = ListFact::Kind;
    QVector<ListFact> out;
    const auto add = [&out](Kind kind, double weight) -> ListFact& {
        ListFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };

    // The day of the list as a whole, then its most unusual member.
    if (state.judged >= 5 && std::isfinite(state.expected)) {
        const bool lively = state.unusual > state.expected + 1;
        ListFact& f = state.busy() ? add(Kind::BusyDay, 70)
                      : lively     ? add(Kind::LivelyDay, 54)
                                   : add(Kind::CalmDay, 30);
        f.a = state.expected;
        f.n = state.unusual;
        f.m = state.judged;
    }
    const ListName* farthest = nullptr;
    for (const ListName& n : state.names) {
        if (n.today.known() && std::abs(n.today.times) > kOutOfLine &&
            (!farthest || std::abs(n.today.times) > std::abs(farthest->today.times)))
            farthest = &n;
    }
    if (farthest) {
        ListFact& f = add(Kind::FurthestOut, std::abs(farthest->today.times) >= 3 ? 65 : 50);
        f.names = QStringList{farthest->symbol};
        f.a = farthest->today.move;
        f.b = farthest->today.times;
        f.n = std::max(0, farthest->today.place - 1);
    }

    // Who leads, and whose last month contradicts its quarter: by more than names usually are apart, so that
    // no sentence is spent on someone standing next to the line.
    if (state.placed >= kFewestToRank) {
        QVector<double> wide;
        QVector<double> high;
        for (const ListName& n : state.names) {
            if (n.place != ListPlace::None) {
                wide.append(std::abs(n.ahead_3m));
                high.append(std::abs(n.ahead_1m));
            }
        }
        const double far_3m = median(wide);
        const double far_1m = median(high);
        const auto pick = [&](ListPlace place, Kind kind, double weight, auto score) {
            QVector<QPair<double, QString>> hits;
            for (const ListName& n : state.names) {
                if (n.place == place && std::abs(n.ahead_3m) >= far_3m && std::abs(n.ahead_1m) >= far_1m)
                    hits.append({score(n), n.symbol});
            }
            if (hits.isEmpty())
                return;
            std::stable_sort(hits.begin(), hits.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
            ListFact& f = add(kind, weight);
            f.n = place == ListPlace::Leading ? state.leading : static_cast<int>(hits.size());
            f.m = state.placed;
            for (int i = 0; i < hits.size() && i < 3; ++i)
                f.names.append(hits.at(i).second);
        };
        pick(ListPlace::Leading, Kind::Leaders, 58, [](const ListName& n) { return n.ahead_3m; });
        pick(ListPlace::Fading, Kind::Fading, 48, [](const ListName& n) { return -n.ahead_1m; });
        pick(ListPlace::Improving, Kind::Improving, 46, [](const ListName& n) { return n.ahead_1m; });
    }

    // How much of the variety is real.
    if (together.names >= 3 && std::isfinite(together.independent)) {
        ListFact& f = add(Kind::Spread, 60);
        f.a = together.independent;
        f.n = together.names;
    }
    if (together.names >= 3 && std::isfinite(together.rank) && std::abs(together.average - together.usual) >= 0.05 &&
        (together.rank >= 90 || together.rank <= 10)) {
        const bool closer = together.rank >= 90;
        ListFact& f = add(closer ? Kind::Closer : Kind::Looser, closer ? 56 : 40);
        f.a = together.average;
        f.b = closer ? together.rank : 100 - together.rank;
    }
    if (together.nearly_one > 0 && !together.closest.isEmpty()) {
        ListFact& f = add(Kind::NearlyOne, 45);
        f.names = QStringList{together.closest.first().a, together.closest.first().b};
        f.a = together.closest.first().now;
        f.n = together.nearly_one;
        f.m = together.pairs;
    }
    if (!together.loner.isEmpty() && together.loner_average <= 0.25 &&
        together.average - together.loner_average >= 0.15) {
        ListFact& f = add(Kind::OnItsOwn, 35);
        f.names = QStringList{together.loner};
        f.a = together.loner_average;
    }
    std::stable_sort(out.begin(), out.end(), [](const ListFact& x, const ListFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics
