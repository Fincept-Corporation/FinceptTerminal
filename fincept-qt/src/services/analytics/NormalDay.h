#pragma once
// NormalDay — is a name's latest move out of the ordinary? Measured against the name itself: the size of
// its normal day, how its past year moved, its usual volume, its yearly high and its worst fall.
//
// Everything comes from what a screen already holds: a year of daily bars
// (MarketDataService::performance_history_topic) and the quote. Pure (Qt Core only, the caller passes the
// time), unit-tested by tests/tst_normal_day.cpp.
//
// Units: moves, distances, falls and shares of days are PERCENT (1.5 = 1.5 %), as in QuoteData. NaN
// (kNoStat) = too little data to say.
//
// Days are the exchange's SESSION DATES. A daily bar is stamped at the exchange's local midnight; read as a
// UTC day, every session east of Greenwich would count as the day before and be paired with the wrong
// session elsewhere.

#include "services/analytics/SeriesStats.h"
#include "services/markets/MarketDataTypes.h"

#include <QDate>
#include <QDateTime>
#include <QVector>

namespace fincept::services::analytics {

inline constexpr int kNormalDays = 60;  ///< daily moves behind "a normal day"
inline constexpr int kFewestMoves = 30; ///< with fewer daily moves nothing is called normal or unusual

/// The exchange's calendar day of a daily bar (equity::tmath::daily_utc_midnight as a date).
QDate bar_session(qint64 bar_timestamp);

/// One entry per session, oldest first.
struct DailySeries {
    QVector<QDate> day{};
    QVector<double> close{};  ///< dividends and splits included: for changes
    QVector<double> price{};  ///< as traded: for levels
    QVector<double> high{};   ///< as traded
    QVector<double> volume{}; ///< 0 = not reported
    int size() const { return static_cast<int>(day.size()); }
};
/// Bars in any order; those without a positive close are left out, and of two bars of one session the later
/// one in the input counts (a re-stamped partial bar).
DailySeries daily_series(const QVector<HistoryPoint>& bars);

/// The session `change_pct` is the move of: the quote's own date, else the date of its last trade at the
/// exchange. Invalid when the quote says neither.
QDate quote_session(const QuoteData& quote);
/// How many sessions of the series came before that one. The quote's own session, still running or just
/// closed, is never part of what it is compared with.
int sessions_before(const DailySeries& s, const QuoteData& quote);

/// How a name usually moves, measured on its first `sessions` sessions.
struct UsualMoves {
    int days = 0;            ///< daily moves of the last year
    int recent = 0;          ///< of them behind `normal`, up to kNormalDays
    double normal = kNoStat; ///< a normal day: the standard deviation of the last 60 daily moves
    double p05 = kNoStat;    ///< the year's daily moves
    double p25 = kNoStat;
    double p50 = kNoStat;
    double p75 = kNoStat;
    double p95 = kNoStat;
    double busy = kNoStat;   ///< share of days that moved more than twice what was normal at that time
    QVector<double> moves{}; ///< the year's daily moves, sorted
};
UsualMoves usual_moves(const DailySeries& s, int sessions);

/// The quote's move against them.
struct MoveReading {
    double move = kNoStat;  ///< the quote's change
    double times = kNoStat; ///< in normal days, signed: −2.4 = a fall of 2.4 normal days
    double rank = kNoStat;  ///< percentile among the year's moves: 0 = the worst day, 100 = the best
    int place = 0;          ///< 1 = the largest fall (rise) of the year, counted among the falls (rises)
    int side = 0;           ///< the falls (rises) it is counted among, itself included
    bool known() const { return times == times; }
};
MoveReading read_move(const UsualMoves& usual, const QuoteData& quote);

/// The session's volume against an average day.
struct VolumeReading {
    double volume = kNoStat;
    double average = kNoStat; ///< the quote's three-month average, else that of the last 60 sessions
    double times = kNoStat;   ///< volume / average
    bool running = false;     ///< the session is not over, `times` still grows
    double elapsed = kNoStat; ///< while running: share of the session behind this volume
    int minutes_left = 0;     ///< while running, midday break left out
};
VolumeReading read_volume(const DailySeries& s, int sessions, const QuoteData& quote, const QDateTime& now_utc);

/// Where the price stands in its year, and the year's worst fall.
struct YearReading {
    double high = kNoStat;      ///< highest price of the year as traded, the current one included
    QDate high_day{};           ///< invalid when no bar shows it
    double from_high = kNoStat; ///< <= 0
    double worst = kNoStat;     ///< deepest fall from a close to a later one, dividends included; <= 0
    QDate worst_from{};
    QDate worst_to{};
    QDate regained{}; ///< invalid = the high before it has not been seen again
    bool new_high() const { return from_high == 0; }
};
YearReading read_year(const DailySeries& s, const QuoteData& quote);

} // namespace fincept::services::analytics
