#include "services/news/HeadlineReaction.h"

#include "core/market/MarketSessions.h"
#include "services/analytics/SeriesStats.h"

#include <QDate>
#include <QDateTime>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::services::news_analytics {

namespace {

constexpr qint64 kHlrHour = 3600;
constexpr qint64 kHlrDay = 86400;
constexpr qint64 kHlrNight = 3 * kHlrHour; // a longer gap than any midday break: another session
constexpr int kHlrMinOrdinary = 10;        // ordinary moves of a kind before a size is compared with them
constexpr double kHlrIn19Of20 = 0.95;
constexpr int kHlrNotYet = -1;
constexpr int kHlrDayOver = -2;

bool hlr_price(double v) {
    return std::isfinite(v) && v > 0;
}

/// Whether trading simply went on from bar i-1 to bar i, across midnight too.
bool hlr_goes_on(const QVector<ReactionBar>& bars, int i, int bar_seconds) {
    return i > 0 && bars.at(i).start - bars.at(i - 1).end < std::min<qint64>(bar_seconds, kHlrHour);
}

/// Where the move of a headline at `ts` begins.
struct HlrStart {
    bool ok = false;     ///< there is a price before `ts`
    bool coarse = false; ///< but it is too old to be "just before" while the market trades
    bool closed = false;
    int from = -1;  ///< last bar that ended before the move; -1 when it begins at the very first open
    int first = -1; ///< first bar of the move; may be one past the last bar
    double price = kNoMove;
    qint64 time = 0;
};

HlrStart hlr_start(const QVector<ReactionBar>& bars, int bar_seconds, qint64 ts) {
    HlrStart s;
    const auto after =
        std::upper_bound(bars.cbegin(), bars.cend(), ts, [](qint64 t, const ReactionBar& b) { return t < b.start; });
    const int i = static_cast<int>(after - bars.cbegin()) - 1;
    if (i < 0)
        return s;
    const ReactionBar& bar = bars.at(i);
    if (ts < bar.end) {
        const bool goes_on = hlr_goes_on(bars, i, bar_seconds);
        const bool from_open = !goes_on && hlr_price(bar.open);
        if (!from_open && i == 0)
            return s;
        s.from = i - 1;
        s.first = i;
        s.price = from_open ? bar.open : bars.at(i - 1).close;
        s.time = from_open ? bar.start : bars.at(i - 1).end;
    } else {
        s.from = i;
        s.first = i + 1;
        s.price = bar.close;
        s.time = bar.end;
        s.closed = i + 1 >= bars.size() || (bars.at(i + 1).day != bar.day && !hlr_goes_on(bars, i + 1, bar_seconds));
    }
    s.ok = true;
    s.coarse = !s.closed && (bar_seconds > kHlrHour || ts - s.time > kHlrHour);
    return s;
}

/// First bar from `first` on, within one stretch of trading, that ends at or after `target`.
int hlr_until(const QVector<ReactionBar>& bars, int bar_seconds, int first, qint64 target, qint64 now) {
    int i = first;
    for (; i < bars.size(); ++i) {
        if (i > first && bars.at(i).day != bars.at(i - 1).day && !hlr_goes_on(bars, i, bar_seconds))
            return kHlrDayOver;
        if (bars.at(i).end >= target)
            return i;
    }
    const qint64 session_end = bars.last().session_end;
    return session_end > 0 && now >= session_end ? kHlrDayOver : kHlrNotYet;
}

int hlr_first_of_day(const QVector<ReactionBar>& bars, int i) {
    while (i > 0 && bars.at(i - 1).day == bars.at(i).day)
        --i;
    return i;
}

int hlr_last_of_day(const QVector<ReactionBar>& bars, int i) {
    while (i + 1 < bars.size() && bars.at(i + 1).day == bars.at(i).day)
        ++i;
    return i;
}

/// Bar whose close ends the hour after `ts`.
int hlr_hour_end(const QVector<ReactionBar>& bars, int bar_seconds, const HlrStart& s, qint64 ts, qint64 now) {
    if (s.first >= bars.size())
        return kHlrNotYet;
    const qint64 from = s.closed ? bars.at(s.first).start : ts;
    return hlr_until(bars, bar_seconds, s.first, from + kHlrHour, now);
}

/// Bar whose close ends the trading day after `ts`: the same time of the next session, or the close
/// of the next session for a headline that came while the market was closed.
int hlr_day_end(const QVector<ReactionBar>& bars, const HlrStart& s, qint64 ts, qint64 now) {
    if (s.first >= bars.size())
        return kHlrNotYet;
    int next = s.first;
    qint64 into = std::numeric_limits<qint64>::max();
    if (!s.closed) {
        into = ts - bars.at(hlr_first_of_day(bars, s.first)).start;
        next = hlr_last_of_day(bars, s.first) + 1;
        if (next >= bars.size())
            return kHlrNotYet;
    }
    const int last = hlr_last_of_day(bars, next);
    if (!s.closed) {
        const qint64 target = bars.at(next).start + into;
        for (int i = next; i <= last; ++i) {
            if (bars.at(i).end >= target)
                return i;
        }
    }
    // The close, or a session shorter than the one before: its last price, once the day is over.
    const bool over = last + 1 < bars.size() || (bars.at(last).session_end > 0 && now >= bars.at(last).session_end);
    return over ? last : kHlrNotYet;
}

double hlr_move(const QVector<ReactionBar>& bars, const HlrStart& s, int to) {
    return to >= 0 ? (bars.at(to).close / s.price - 1) * 100 : kNoMove;
}

/// One measured headline over one horizon.
struct HlrRow {
    int sign = 0;
    bool closed = false;
    double move = 0;
    int from = 0;
    int to = 0;
    QString event{};
};

/// What any other moment of the same prices gives over one horizon.
struct HlrOrdinary {
    int n = 0;
    double up = kNoMove; ///< shares, 0..1
    double down = kNoMove;
    double usual_open = kNoMove; ///< median size while trading / over a closed market
    double usual_closed = kNoMove;
    QVector<double> multiples; ///< sizes as multiples of the usual one of their kind, ascending
};

HlrOrdinary hlr_ordinary(const QVector<double>& trading, const QVector<double>& closed, bool one_kind) {
    HlrOrdinary o;
    const auto sizes = [](const QVector<double>& moves) {
        QVector<double> out;
        out.reserve(moves.size());
        for (double m : moves)
            out.append(std::abs(m));
        return out;
    };
    int up = 0;
    int down = 0;
    for (const QVector<double>* side : {&trading, &closed}) {
        for (double m : *side) {
            up += m > 0 ? 1 : 0;
            down += m < 0 ? 1 : 0;
        }
    }
    o.n = static_cast<int>(trading.size() + closed.size());
    if (o.n > 0) {
        o.up = double(up) / o.n;
        o.down = double(down) / o.n;
    }
    // Over a day every move holds one night; over an hour only those over a closed market do.
    const QVector<double> open_sizes = one_kind ? sizes(trading) + sizes(closed) : sizes(trading);
    const QVector<double> closed_sizes = one_kind ? QVector<double>() : sizes(closed);
    const auto add = [&o](const QVector<double>& kind, double* usual) {
        if (kind.size() < kHlrMinOrdinary)
            return;
        *usual = analytics::median(kind);
        if (!(*usual > 0))
            return;
        for (double s : kind)
            o.multiples.append(s / *usual);
    };
    add(open_sizes, &o.usual_open);
    add(closed_sizes, &o.usual_closed);
    if (one_kind)
        o.usual_closed = o.usual_open;
    std::sort(o.multiples.begin(), o.multiples.end());
    return o;
}

/// Separate stretches of time the rows fall into, and how many independent ones they are worth:
/// rows that begin before the first move of a stretch has ended share it. `rows` in time order.
void hlr_weigh(const QVector<const HlrRow*>& rows, int* episodes, double* effective) {
    int open_until = std::numeric_limits<int>::min();
    double squares = 0;
    int size = 0;
    *episodes = 0;
    for (const HlrRow* r : rows) {
        if (*episodes == 0 || r->from >= open_until) {
            squares += double(size) * size;
            size = 0;
            ++*episodes;
            open_until = r->to;
        }
        ++size;
    }
    squares += double(size) * size;
    *effective = squares > 0 ? double(rows.size()) * double(rows.size()) / squares : 0;
}

/// Standard deviations around chance that `tests` results stay within, all of them together, in 19 of
/// 20 cases: 1.96 for one, 2.39 for three, 2.73 for eight.
double hlr_width(int tests) {
    const double wanted = 1 - (1 - kHlrIn19Of20) / (2.0 * std::max(1, tests));
    double lo = 0;
    double hi = 10;
    for (int i = 0; i < 80; ++i) {
        const double mid = (lo + hi) / 2;
        (analytics::normal_cdf(mid) < wanted ? lo : hi) = mid;
    }
    return (lo + hi) / 2;
}

/// How often luck alone gets `distance` standard deviations or more away, in one of `tests` results.
double hlr_luck(double distance, int tests) {
    return std::min(1.0, 2.0 * std::max(1, tests) * (1 - analytics::normal_cdf(std::abs(distance))));
}

/// `direction_tests`, `size_tests`: how many groups are judged side by side.
ReactionRecord hlr_record(const QVector<const HlrRow*>& rows, const HlrOrdinary& usual, int direction_tests = 1,
                          int size_tests = 1) {
    ReactionRecord out;
    out.headlines = static_cast<int>(rows.size());

    QVector<const HlrRow*> directed;
    double chance = 0;
    for (const HlrRow* r : rows) {
        if (r->sign == 0)
            continue;
        directed.append(r);
        out.with_tone += r->move * r->sign > 0 ? 1 : 0;
        chance += r->sign > 0 ? usual.up : usual.down;
    }
    out.directed = static_cast<int>(directed.size());
    if (out.directed > 0) {
        hlr_weigh(directed, &out.episodes, &out.effective);
        out.share = 100.0 * out.with_tone / out.directed;
        chance /= out.directed;
        if (std::isfinite(chance)) {
            const double sd = std::sqrt(chance * (1 - chance) / out.effective);
            const double half = hlr_width(direction_tests) * sd;
            out.chance = 100 * chance;
            out.chance_low = 100 * std::max(0.0, chance - half);
            out.chance_high = 100 * std::min(1.0, chance + half);
            if (out.episodes >= kMinEpisodes) {
                out.direction = out.share > out.chance_high  ? ReactionVerdict::Above
                                : out.share < out.chance_low ? ReactionVerdict::Below
                                                             : ReactionVerdict::Chance;
                if (sd > 0)
                    out.by_luck = hlr_luck((out.share / 100 - chance) / sd, direction_tests);
            }
        }
    }

    QVector<const HlrRow*> sized;
    QVector<double> multiples;
    for (const HlrRow* r : rows) {
        const double ordinary = r->closed ? usual.usual_closed : usual.usual_open;
        if (!(ordinary > 0))
            continue;
        sized.append(r);
        multiples.append(std::abs(r->move) / ordinary);
    }
    out.sized = static_cast<int>(sized.size());
    if (out.sized > 0 && !usual.multiples.isEmpty()) {
        double effective = 0;
        hlr_weigh(sized, &out.size_episodes, &effective);
        out.size = analytics::median(multiples);
        // The median of n draws lies between these quantiles of what it is drawn from.
        const double half = 0.5 * hlr_width(size_tests) / std::sqrt(effective);
        out.size_low = analytics::quantile_sorted(usual.multiples, 0.5 - half);
        out.size_high = analytics::quantile_sorted(usual.multiples, 0.5 + half);
        if (out.size_episodes >= kMinEpisodes) {
            out.extent = out.size > out.size_high  ? ReactionVerdict::Above
                         : out.size < out.size_low ? ReactionVerdict::Below
                                                   : ReactionVerdict::Chance;
            const double rank = analytics::percentile_rank(usual.multiples, out.size) / 100;
            out.size_by_luck = hlr_luck((rank - 0.5) * 2 * std::sqrt(effective), size_tests);
        }
    }
    return out;
}

void hlr_read(HorizonReading* reading, QVector<HlrRow> rows, const HlrOrdinary& usual) {
    std::stable_sort(rows.begin(), rows.end(),
                     [](const HlrRow& a, const HlrRow& b) { return a.from != b.from ? a.from < b.from : a.to < b.to; });
    reading->ordinary = usual.n;
    reading->usual = usual.usual_open;
    QVector<const HlrRow*> all;
    QStringList events;
    for (const HlrRow& r : std::as_const(rows)) {
        all.append(&r);
        if (!events.contains(r.event))
            events.append(r.event);
    }
    reading->all = hlr_record(all, usual);
    const auto of_type = [&all](const QString& event) {
        QVector<const HlrRow*> some;
        for (const HlrRow* r : all) {
            if (r->event == event)
                some.append(r);
        }
        return some;
    };
    // Only what can be judged at all is a chance for luck.
    for (const QString& event : std::as_const(events)) {
        const ReactionRecord plain = hlr_record(of_type(event), usual);
        reading->judged_types += plain.episodes >= kMinEpisodes ? 1 : 0;
        reading->sized_types += plain.size_episodes >= kMinEpisodes ? 1 : 0;
    }
    for (const QString& event : std::as_const(events)) {
        ReactionRecord record = hlr_record(of_type(event), usual, reading->judged_types, reading->sized_types);
        record.event_type = event;
        reading->by_event.append(record);
    }
    std::stable_sort(reading->by_event.begin(), reading->by_event.end(),
                     [](const ReactionRecord& a, const ReactionRecord& b) { return a.headlines > b.headlines; });
}

} // namespace

QVector<ReactionBar> reaction_bars(const QVector<HistoryPoint>& points, int bar_seconds,
                                   const core::market::Venue* venue, qint64 now) {
    QVector<ReactionBar> out;
    if (bar_seconds <= 0 || bar_seconds > kHlrDay)
        return out;
    QVector<HistoryPoint> sorted;
    sorted.reserve(points.size());
    for (const HistoryPoint& p : points) {
        if (p.timestamp > 0 && hlr_price(p.close))
            sorted.append(p);
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const HistoryPoint& a, const HistoryPoint& b) { return a.timestamp < b.timestamp; });

    const bool daily = bar_seconds == kHlrDay;
    QDate date;
    qint64 opens = 0;
    qint64 closes = 0; // 0 = unknown
    qint64 break_from = 0;
    int day = -1;
    for (const HistoryPoint& p : std::as_const(sorted)) {
        ReactionBar b;
        b.open = hlr_price(p.open) ? p.open : kNoMove;
        b.close = p.close;
        b.start = p.timestamp;
        b.end = p.timestamp + bar_seconds;
        bool next_day = day < 0;
        if (venue) {
            // A daily bar is stamped at its session's local midnight; half a day later is inside that
            // date for every time zone.
            const QDateTime at = QDateTime::fromSecsSinceEpoch(p.timestamp + (daily ? kHlrDay / 2 : 0), QTimeZone::UTC);
            const QDate session = daily ? at.date() : core::market::trading_date(*venue, at);
            if (day < 0 || session != date) {
                const core::market::DaySchedule plan = core::market::day_schedule(*venue, session);
                const bool known = plan.open_utc.isValid() && plan.close_utc.isValid();
                opens = known ? plan.open_utc.toSecsSinceEpoch() : 0;
                closes = known ? plan.close_utc.toSecsSinceEpoch() : 0;
                break_from = known && plan.lunch_start_utc.isValid() ? plan.lunch_start_utc.toSecsSinceEpoch() : 0;
                date = session;
                next_day = true;
            }
            if (closes > 0) {
                b.session_end = closes;
                if (daily) {
                    b.start = opens;
                    b.end = closes;
                } else {
                    if (break_from > 0 && b.start < break_from)
                        b.end = std::min(b.end, break_from);
                    b.end = std::max(b.start, std::min(b.end, closes));
                }
            }
        } else if (daily) {
            next_day = true;
        } else if (!out.isEmpty() && b.start - out.last().end > kHlrNight) {
            next_day = true;
        }
        if (b.end > now)
            break; // still running, and so is everything after it
        day += next_day ? 1 : 0;
        b.day = day;
        if (!out.isEmpty() && out.last().start == b.start)
            out.last() = b;
        else
            out.append(b);
    }
    return out;
}

HeadlineReaction headline_reaction(const QVector<HeadlineInput>& headlines, const QVector<ReactionBar>& bars,
                                   int bar_seconds, qint64 now) {
    HeadlineReaction out;
    out.headlines = static_cast<int>(headlines.size());
    out.hour.possible = bar_seconds > 0 && bar_seconds <= kHlrHour;
    out.day.possible = bar_seconds > 0;

    // The same measurement at every other moment.
    QVector<double> hours_open, hours_closed, days_open, days_closed;
    const auto ordinary_at = [&](qint64 ts, bool closed) {
        const HlrStart s = hlr_start(bars, bar_seconds, ts);
        if (!s.ok || s.coarse || s.closed != closed)
            return;
        const double hour =
            out.hour.possible ? hlr_move(bars, s, hlr_hour_end(bars, bar_seconds, s, ts, now)) : kNoMove;
        const double day = hlr_move(bars, s, hlr_day_end(bars, s, ts, now));
        if (std::isfinite(hour))
            (closed ? hours_closed : hours_open).append(hour);
        if (std::isfinite(day))
            (closed ? days_closed : days_open).append(day);
    };
    for (int i = 0; i < bars.size(); ++i) {
        const ReactionBar& b = bars.at(i);
        if (b.end > b.start)
            ordinary_at(b.start + (b.end - b.start) / 2, false);
        if (i + 1 < bars.size() && bars.at(i + 1).day != b.day)
            ordinary_at(b.end, true);
    }

    QVector<HlrRow> hour_rows;
    QVector<HlrRow> day_rows;
    for (int k = 0; k < headlines.size(); ++k) {
        const HeadlineInput& h = headlines.at(k);
        if (h.undated) {
            ++out.undated;
            continue;
        }
        if (!std::isfinite(h.tone)) {
            ++out.unscored;
            continue;
        }
        const HlrStart s = hlr_start(bars, bar_seconds, h.ts);
        if (!s.ok) {
            ++out.without_price;
            continue;
        }
        if (s.coarse) {
            ++out.coarse;
            continue;
        }
        HeadlineMove m;
        m.index = k;
        m.tone_sign = h.tone >= kClearTone ? 1 : h.tone <= -kClearTone ? -1 : 0;
        m.closed = s.closed;
        m.base = s.price;
        m.base_time = s.time;
        const auto row = [&](int to, double move) {
            return HlrRow{m.tone_sign, s.closed, move, s.from, to, h.event_type};
        };
        if (out.hour.possible) {
            const int to = hlr_hour_end(bars, bar_seconds, s, h.ts, now);
            m.hour = hlr_move(bars, s, to);
            if (to >= 0)
                hour_rows.append(row(to, m.hour));
            else
                ++(to == kHlrNotYet ? out.hour.pending : out.hour.cut_short);
        }
        const int to = hlr_day_end(bars, s, h.ts, now);
        m.day = hlr_move(bars, s, to);
        if (to >= 0)
            day_rows.append(row(to, m.day));
        else
            ++out.day.pending;
        out.moves.append(m);
    }
    std::stable_sort(out.moves.begin(), out.moves.end(), [&headlines](const HeadlineMove& a, const HeadlineMove& b) {
        return headlines.at(a.index).ts < headlines.at(b.index).ts;
    });
    hlr_read(&out.hour, hour_rows, hlr_ordinary(hours_open, hours_closed, false));
    hlr_read(&out.day, day_rows, hlr_ordinary(days_open, days_closed, true));
    return out;
}

ToneMatch tone_match(double mean_tone, int scored, double change) {
    if (scored < 3 || !(std::abs(mean_tone) >= kClearTone) || !(std::abs(change) >= 0.5))
        return ToneMatch::Unclear;
    return (mean_tone > 0) == (change > 0) ? ToneMatch::Agree : ToneMatch::Disagree;
}

} // namespace fincept::services::news_analytics
