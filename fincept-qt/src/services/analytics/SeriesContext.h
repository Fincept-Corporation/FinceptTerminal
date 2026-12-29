#pragma once
// SeriesContext — one dated series against its own past: is the latest value high or low, where is
// it heading, has it turned, does it have a season, was the last step unusual, is it still updated.
//
// Pure (Qt Core only; the caller says what "now" is), unit-tested by tests/tst_series_context.cpp.
// It takes any spacing of the observations, from daily to yearly and irregular ones, and 8 points
// as well as 20,000. NaN (kNoStat) is "no answer": too little data, or a question that does not fit.
//
//   * x is epoch MILLISECONDS (UTC) of the period an observation describes: its first day, or its last.
//   * Changes of a level are PERCENT (1.5 = 1.5 %), changes of a percentage are percentage POINTS,
//     changes of basis points are basis points. A level that reaches zero or below has no percent
//     change: its changes are differences in its own unit (see ChangeIn).
//   * Projections, and observations dated after today, are kept apart: they are never the latest
//     value and count in no statistic.

#include "services/analytics/SeriesStats.h"

#include <QDate>
#include <QPointF>
#include <QString>
#include <QVector>

namespace fincept::services::analytics {

enum class SeriesKind {
    Level,   ///< an amount, a price or an index level: changes in percent
    Percent, ///< a rate or a share in percent: changes in percentage points
    BasisPoints,
    Points, ///< an index read in points, such as a purchasing managers' index: changes in points of its own
};
enum class SeriesPace { Unknown, Daily, Weekly, Monthly, Quarterly, HalfYearly, Yearly };
enum class SeasonAdjustment { Unknown, Adjusted, NotAdjusted };
/// What a change of the series is measured in.
enum class ChangeIn { Percent, Points, BasisPoints, OwnUnit };

/// What a source says about seasonal adjustment, in English: "Not Seasonally Adjusted", "NSA", "Calendar
/// and seasonally adjusted", "Seasonally Adjusted Annual Rate", ... Anything else is Unknown.
SeasonAdjustment adjustment_from_text(const QString& text);

struct ContextSeries {
    QString id{};
    QString name{};
    QString unit{};            ///< in words, for display: "Billions of dollars", "Index 2015 = 100"
    QVector<QPointF> points{}; ///< in any order; NaN is skipped; of two values for one date the later one counts
    SeriesKind kind = SeriesKind::Level;
    SeasonAdjustment adjustment = SeasonAdjustment::Unknown;
    double projected_from = kNoStat; ///< epoch ms of the first projected period; NaN = nothing is projected
};

// ── Shared helpers ───────────────────────────────────────────────────────────

QDate series_date(double x_ms);
double series_ms(const QDate& date);
/// Finite points in time order, one per date.
QVector<QPointF> clean_series(const QVector<QPointF>& points);
/// The cleaned observations before the first projection and up to a day after `now_ms` (it is already
/// tomorrow at some of the sources; NaN = no limit); what lies beyond goes to `ahead`.
QVector<QPointF> reported_part(const ContextSeries& series, double now_ms, QVector<QPointF>* ahead = nullptr);
/// Days between two neighbouring observations (median); NaN with fewer than two.
double usual_gap_days(const QVector<QPointF>& clean);
SeriesPace pace_of_gap(double gap_days);
/// Percent for a level that stayed above zero in its last ten years, else the unit that fits the kind.
ChangeIn change_unit(const QVector<QPointF>& clean, SeriesKind kind);
double change_between(double from, double to, ChangeIn in);
/// The observation `months` before each one, as an index; -1 where none lies near that date.
QVector<int> earlier_index(const QVector<QPointF>& clean, int months, double gap_days);

// ── Turning points ───────────────────────────────────────────────────────────

struct TurningPoint {
    double x = kNoStat;
    double value = kNoStat;
    bool high = false; ///< it fell afterwards
};
/// Highs and lows, alternating, each with a move of at least `min_move` before and after it. So the
/// first extreme of a series is none: nobody knows what came before. Of a plateau the last day counts.
/// `pending` receives the furthest value since the last turning point: a turn not (yet) confirmed.
QVector<TurningPoint> turning_points(const QVector<QPointF>& clean, double min_move, TurningPoint* pending = nullptr);

// ── Standing ─────────────────────────────────────────────────────────────────

/// The latest value against the last `years` years.
struct SeriesStanding {
    int years = 0;         ///< 0 = everything there is
    int n = 0;             ///< observations, the latest included
    double from = kNoStat; ///< epoch ms of the first of them
    double low = kNoStat;
    double low_x = kNoStat;
    double q05 = kNoStat;
    double q25 = kNoStat;
    double q50 = kNoStat;
    double q75 = kNoStat;
    double q95 = kNoStat;
    double high = kNoStat;
    double high_x = kNoStat;
    double rank = kNoStat; ///< percentile rank of the latest value, 0..100
    double z = kNoStat;    ///< standard deviations from the mean
    double sd = kNoStat;
    QVector<TurningPoint> turns; ///< moves of at least one standard deviation of this window
    TurningPoint pending;
};

/// A series in one unit: the level itself, or its change on the year before.
struct SeriesMeasure {
    QVector<QPointF> points;
    double latest = kNoStat; ///< NaN when the latest observation has no value here
    /// 1, 3, 5, 10 years as far as the history reaches and holds 8 observations, then everything.
    QVector<SeriesStanding> windows;
    /// The last earlier observation at least as high / as low as the latest; NaN = there is none.
    double last_as_high = kNoStat;
    double last_as_low = kNoStat;
    const SeriesStanding* window(int years) const;
    /// Ten years where there are ten, else everything; null without 8 observations.
    const SeriesStanding* headline() const;
};

// ── Direction ────────────────────────────────────────────────────────────────

struct SeriesHeading {
    enum class Basis {
        None,
        /// The last three months at a yearly rate against the last twelve.
        ShortPace,
        /// The change on the year now against what it was `months` earlier: for data with a season,
        /// where three months say more about the calendar than about the trend, and for yearly data.
        YearlyShift,
    };
    Basis basis = Basis::None;
    int months = 3;                 ///< 12 for yearly data
    double year = kNoStat;          ///< change on the year before
    double recent = kNoStat;        ///< ShortPace: change over the last three months, as it is
    double recent_yearly = kNoStat; ///< ShortPace: the same at a yearly rate
    bool annualised = false;        ///< the yearly rate is worth quoting: monthly or quarterly data, percent
    double year_earlier = kNoStat;  ///< YearlyShift
    double gap = kNoStat;           ///< short pace − year, or year − year_earlier
    double usual_gap = kNoStat;     ///< median size of that gap over the history
    int samples = 0;
    /// Bigger than half of all the gaps before it, from 12 of them on.
    bool notable() const { return samples >= 12 && gap == gap && (gap > 0 ? gap : -gap) > usual_gap; }
};

// ── Season ───────────────────────────────────────────────────────────────────

struct SeriesSeason {
    enum class Verdict {
        NotTested, ///< adjusted at the source, or spaced too widely for a season to show
        TooShort,  ///< fewer than five years
        None,
        Present,
    };
    Verdict verdict = Verdict::NotTested;
    int parts = 0; ///< of the year: 12 months or 4 quarters
    int years = 0; ///< the history looked at, 20 at most
    int changes = 0;
    /// Kruskal-Wallis test over the parts: the chance of differences this large without a season, and
    /// the share (0..1) of the ranking of all changes that the calendar explains.
    double chance = kNoStat;
    double explained = kNoStat;
    /// Changes from one period to the next, by the period they lead into: 0 = January or first quarter.
    QVector<Effect> by_slot;
    int latest_slot = -1;
    int next_slot = -1;
};

/// The last step from one observation to the next, against all steps before it. With a season it is
/// compared with the same month of other years only.
struct SeriesStep {
    double change = kNoStat;   ///< NaN when a period is missing before the latest one
    double usual = kNoStat;    ///< median step, of the same month with a season
    double surprise = kNoStat; ///< change − usual
    double rank = kNoStat;     ///< how many percent of all steps were less unusual
    int samples = 0;
    bool same_slot = false;
    /// Rarer than about once a year, and never more often than one step in twenty.
    double unusual_from = 95;
    bool unusual() const { return samples >= 24 && rank == rank && rank >= unusual_from; }
};

/// Chance that a chi-square variable with `df` degrees of freedom exceeds `x`.
double chi_square_tail(double x, int df);
/// The season of a cleaned series; `gap_days` as from usual_gap_days().
SeriesSeason find_season(const QVector<QPointF>& clean, double gap_days, ChangeIn in, SeasonAdjustment adjustment);

// ── All of it ────────────────────────────────────────────────────────────────

struct SeriesContext {
    SeriesPace pace = SeriesPace::Unknown;
    double gap_days = kNoStat;
    ChangeIn change_in = ChangeIn::Percent;
    int observations = 0; ///< without projections
    double first_x = kNoStat;
    double latest_x = kNoStat;
    double latest = kNoStat;
    SeriesMeasure level;
    SeriesMeasure year;     ///< change on the year before
    QVector<QPointF> ahead; ///< projections and values dated after today
    /// Rank correlation of the level with time, −1..1: near 1 it has kept rising.
    double drift = kNoStat;
    /// A level that has kept rising or falling is always near one end of its past: its change says more.
    bool lead_with_change = false;
    SeriesHeading heading;
    SeriesSeason season;
    SeriesStep step;
    double days_old = kNoStat; ///< since the latest period ended
    bool overdue = false;      ///< newer observations would normally be out
    bool usable() const { return observations > 0; }
    const SeriesMeasure& lead() const { return lead_with_change ? year : level; }
};
SeriesContext series_context(const ContextSeries& series, double now_ms);

/// A fact about the series, ready to be put into words. `weight` orders them, highest first.
struct ContextFact {
    enum class Kind {
        TooFew, ///< n observations: no ranking is possible
        High,   ///< the leading measure: a = rank, b = z, n observations, years, x = last time as high
        Low,    ///< x = last time as low
        Middle,
        HighNowLowLong, ///< a = rank in the last year, b = rank in the long window (years)
        LowNowHighLong,
        BigYearMove, ///< the level leads, but its change on the year is unusual: a = rank, value = change
        Speeding,    ///< the heading is notable; the sign of year and gap tell the words
        TurnedDown,  ///< x, value = the last high of the leading measure, a = change since
        TurnedUp,
        SeasonAhead, ///< n = slot of the next period
        NoSeason,
        UnusualStep,
        Overdue, ///< a = days since the latest period ended
    };
    Kind kind = Kind::Middle;
    double weight = 0;
    double a = kNoStat;
    double b = kNoStat;
    double x = kNoStat;
    double value = kNoStat;
    int n = 0;
    int years = 0;
};
/// What stands out, most important first; every figure is used once.
QVector<ContextFact> context_facts(const SeriesContext& c);

} // namespace fincept::services::analytics
