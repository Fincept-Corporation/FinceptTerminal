#include "services/analytics/NormalDay.h"

#include "core/market/MarketSessions.h"
#include "services/equity/EquityTechnicalMath.h"

#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace fincept::services::analytics {

namespace {

bool nday_price(double v) {
    return std::isfinite(v) && v > 0;
}

/// Minutes of `d` that have passed at `at`, the midday break left out; the whole session for a late `at`.
double nday_minutes(const core::market::DaySchedule& d, const QDateTime& at) {
    const auto part = [&at](const QDateTime& from, const QDateTime& to) {
        return std::max<double>(0, double(from.secsTo(std::min(to, at))) / 60);
    };
    if (d.lunch_start_utc.isValid() && d.lunch_end_utc.isValid())
        return part(d.open_utc, d.lunch_start_utc) + part(d.lunch_end_utc, d.close_utc);
    return part(d.open_utc, d.close_utc);
}

} // namespace

QDate bar_session(qint64 bar_timestamp) {
    return QDate(1970, 1, 1).addDays(equity::tmath::daily_utc_midnight(bar_timestamp) / 86'400);
}

DailySeries daily_series(const QVector<HistoryPoint>& bars) {
    QVector<QPair<QDate, int>> order;
    order.reserve(bars.size());
    for (int i = 0; i < bars.size(); ++i) {
        if (bars.at(i).timestamp > 0 && nday_price(bars.at(i).close))
            order.append({bar_session(bars.at(i).timestamp), i});
    }
    const auto by_day = [](const QPair<QDate, int>& a, const QPair<QDate, int>& b) { return a.first < b.first; };
    if (!std::is_sorted(order.cbegin(), order.cend(), by_day))
        std::stable_sort(order.begin(), order.end(), by_day);
    DailySeries s;
    s.day.reserve(order.size());
    for (QVector<double>* column : {&s.close, &s.price, &s.high, &s.volume})
        column->reserve(order.size());
    for (int k = 0; k < order.size(); ++k) {
        if (k + 1 < order.size() && order.at(k + 1).first == order.at(k).first)
            continue;
        const HistoryPoint& bar = bars.at(order.at(k).second);
        const HistoryPoint traded = bar.as_traded();
        s.day.append(order.at(k).first);
        s.close.append(bar.close);
        s.price.append(traded.close);
        s.high.append(nday_price(traded.high) ? std::max(traded.high, traded.close) : traded.close);
        s.volume.append(double(std::max<qint64>(0, bar.volume)));
    }
    return s;
}

QDate quote_session(const QuoteData& quote) {
    const QDate said = QDate::fromString(quote.market_date, Qt::ISODate);
    if (said.isValid())
        return said;
    if (quote.market_time <= 0 || quote.exchange_timezone.isEmpty())
        return {};
    const QTimeZone zone(quote.exchange_timezone.toUtf8());
    return zone.isValid() ? QDateTime::fromSecsSinceEpoch(quote.market_time, zone).date() : QDate();
}

int sessions_before(const DailySeries& s, const QuoteData& quote) {
    const QDate session = quote_session(quote);
    if (session.isValid())
        return static_cast<int>(std::lower_bound(s.day.cbegin(), s.day.cend(), session) - s.day.cbegin());
    if (s.size() == 0)
        return 0;
    // An undated quote: its change is measured from the session before it.
    const bool last_is_before =
        nday_price(quote.previous_close) && std::abs(s.price.last() / quote.previous_close - 1) < 5e-4;
    return last_is_before ? s.size() : s.size() - 1;
}

UsualMoves usual_moves(const DailySeries& s, int sessions) {
    UsualMoves u;
    const int n = std::clamp(sessions, 0, s.size());
    if (n < 2)
        return u;
    const QDate from = s.day.at(n - 1).addYears(-1);
    QVector<double> moves;
    moves.reserve(n);
    for (int i = 1; i < n; ++i) {
        if (s.day.at(i) > from)
            moves.append((s.close.at(i) / s.close.at(i - 1) - 1) * 100);
    }
    u.days = static_cast<int>(moves.size());
    u.recent = std::min(u.days, kNormalDays);
    if (u.days < kFewestMoves)
        return u;
    const double sd = stdev(moves.last(u.recent));
    // A price that does not move (a money fund, a pegged rate) has no normal day to measure in.
    if (sd > 1e-6)
        u.normal = sd;
    // How often a day like that comes along: every day against the 60 before it. Running sums, since a list
    // of 200 names asks for this with every quote.
    int judged = 0;
    int beyond = 0;
    double sum = 0;
    double squares = 0;
    for (int i = 0; i < moves.size(); ++i) {
        const double m = moves.at(i);
        if (i >= kNormalDays) {
            const double variance = (squares - sum * sum / kNormalDays) / (kNormalDays - 1);
            if (variance > 1e-12) {
                ++judged;
                beyond += m * m > 4 * variance ? 1 : 0;
            }
            const double gone = moves.at(i - kNormalDays);
            sum -= gone;
            squares -= gone * gone;
        }
        sum += m;
        squares += m * m;
    }
    if (judged >= kFewestMoves)
        u.busy = 100.0 * beyond / judged;
    std::sort(moves.begin(), moves.end());
    u.p05 = quantile_sorted(moves, 0.05);
    u.p25 = quantile_sorted(moves, 0.25);
    u.p50 = quantile_sorted(moves, 0.50);
    u.p75 = quantile_sorted(moves, 0.75);
    u.p95 = quantile_sorted(moves, 0.95);
    u.moves = moves;
    return u;
}

MoveReading read_move(const UsualMoves& usual, const QuoteData& quote) {
    MoveReading r;
    // A change of exactly 0 without a previous close is a missing figure, not an unchanged price.
    if (!nday_price(quote.price) || !std::isfinite(quote.change_pct) ||
        (quote.change_pct == 0 && !nday_price(quote.previous_close)))
        return r;
    r.move = quote.change_pct;
    if (std::isfinite(usual.normal))
        r.times = r.move / usual.normal;
    if (usual.moves.isEmpty())
        return r;
    r.rank = percentile_rank(usual.moves, r.move);
    if (r.move != 0) {
        const bool fall = r.move < 0;
        int larger = 0;
        int same_side = 0;
        for (double m : usual.moves) {
            same_side += (fall ? m < 0 : m > 0) ? 1 : 0;
            larger += (fall ? m < r.move : m > r.move) ? 1 : 0;
        }
        r.place = larger + 1;
        r.side = same_side + 1;
    }
    return r;
}

VolumeReading read_volume(const DailySeries& s, int sessions, const QuoteData& quote, const QDateTime& now_utc) {
    VolumeReading r;
    if (nday_price(quote.average_volume)) {
        r.average = quote.average_volume;
    } else {
        QVector<double> recent;
        const int n = std::clamp(sessions, 0, s.size());
        for (int i = std::max(0, n - kNormalDays); i < n; ++i) {
            if (s.volume.at(i) > 0)
                recent.append(s.volume.at(i));
        }
        if (recent.size() >= kFewestMoves)
            r.average = mean(recent);
    }
    if (!nday_price(quote.volume))
        return r;
    r.volume = quote.volume;
    if (std::isfinite(r.average))
        r.times = r.volume / r.average;

    const core::market::Venue* venue = core::market::venue_for_symbol(quote.symbol, quote.exchange);
    if (!venue || venue->is_24x7())
        return r; // a coin's volume is that of the last 24 hours, always a full day
    const core::market::SessionStatus now = core::market::session_status(*venue, now_utc);
    if (now.state != core::market::SessionState::Open && now.state != core::market::SessionState::Lunch)
        return r;
    const QDate session = quote_session(quote);
    if (session.isValid() && session != now.trading_date)
        return r; // the volume of an earlier, finished session
    const core::market::DaySchedule day = core::market::day_schedule(*venue, now.trading_date);
    const double whole = nday_minutes(day, day.close_utc);
    if (!(whole > 0))
        return r;
    r.running = true;
    r.minutes_left = static_cast<int>(std::lround(whole - nday_minutes(day, now_utc)));
    // The volume is as old as the last trade in it: many exchanges report 15 minutes late.
    const QDateTime traded = QDateTime::fromSecsSinceEpoch(quote.market_time, QTimeZone::UTC);
    const bool dated = quote.market_time > 0 && traded > day.open_utc && traded < now_utc;
    r.elapsed = 100 * nday_minutes(day, dated ? traded : now_utc) / whole;
    return r;
}

YearReading read_year(const DailySeries& s, const QuoteData& quote) {
    YearReading r;
    const bool live = nday_price(quote.price);
    const QDate session = quote_session(quote);
    const QDate last = session.isValid() ? session : s.size() > 0 ? s.day.last() : QDate();
    const QDate from = last.isValid() ? last.addYears(-1) : QDate();

    // The closes of the year, the current price in place of the quote's own bar.
    QVector<QDate> day;
    QVector<double> level;
    for (int i = 0; i < s.size(); ++i) {
        if (from.isValid() && s.day.at(i) <= from)
            continue;
        if (!nday_price(r.high) || s.high.at(i) > r.high) {
            r.high = s.high.at(i);
            r.high_day = s.day.at(i);
        }
        if (live && session.isValid() && s.day.at(i) >= session)
            continue;
        day.append(s.day.at(i));
        level.append(s.close.at(i));
    }
    if (live && session.isValid()) {
        day.append(session);
        level.append(quote.price);
    }
    // The quote's own yearly high knows days the bars may not.
    if (nday_price(quote.fifty_two_week_high) && !(r.high >= quote.fifty_two_week_high * (1 - 1e-4))) {
        r.high = quote.fifty_two_week_high;
        r.high_day = {};
    }
    const double price = live ? quote.price : s.size() > 0 ? s.price.last() : kNoStat;
    if (nday_price(r.high) && nday_price(price)) {
        if (price >= r.high) {
            r.high = price;
            r.high_day = last;
        }
        r.from_high = std::min(0.0, (price / r.high - 1) * 100);
    }
    if (level.size() < 2)
        return r;
    r.worst = 0;
    const QVector<DrawdownEpisode> falls = drawdown_episodes(level);
    for (const DrawdownEpisode& f : falls) {
        if (f.depth * 100 >= r.worst)
            continue;
        r.worst = f.depth * 100;
        r.worst_from = day.at(f.peak);
        r.worst_to = day.at(f.trough);
        r.regained = f.open() ? QDate() : day.at(f.recovery);
    }
    return r;
}

} // namespace fincept::services::analytics
