// src/services/screener/ScreenMap.h
//
// The figures behind the Screener's map: two metrics of a page of results against each other, where one
// row stands among the others on every criterion, and which rows are strong on all of them. Pure (Qt Core
// only), unit-tested by tests/tst_screen_map.cpp.
//
// The rows are one page of a sorted answer, not a sample of the market: a median or a percentile here is
// that of the page. Amounts of money are compared within one currency (ScreenerMoney.h), the rows in others
// are counted. Units are those of the catalogue (ScreenerColumn::unit); NaN = not reported; percentiles and
// shares are 0..100.
#pragma once

#include "services/screener/ScreenerTypes.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::screen_map {

inline constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
inline constexpr int kFewestRows = 10; ///< with fewer figures nothing is ranked and no median drawn

/// A figure the rows hold, and what the screen asks of it.
struct Metric {
    QString id{}; ///< a base field ("pe") or a ScreenerColumn::id
    QString label{};
    QString unit{};
    QString criterion{}; ///< "> 25", "0 to 20" as the screen states it; empty = not a criterion
    int wanted = 0;      ///< +1 the criterion asks for more, −1 for less, 0 neither
    /// A criterion about quality or valuation. "Market cap > 2B" keeps tiny companies out, it does not call
    /// the largest one the best: size, price and volume stay out of overall().
    bool judges() const;
};

double value_of(const ScreenerRow& row, const QString& metric_id);

/// The metrics with at least kFewestRows figures: the criteria in the screen's order, then the other extra
/// columns, then the rest of `base` (the fields every row has, labelled by the caller). `criteria_text` is
/// ScreenerResult::criteria_text, whose parts read "<label> < 20" or "<label> 0 to 20"; what it does not
/// say that way is no criterion here.
QVector<Metric> metrics_of(const QVector<ScreenerRow>& rows, const QVector<Metric>& base,
                           const QVector<ScreenerColumn>& columns, const QString& criteria_text);

/// One axis of the map.
struct Axis {
    Metric metric{};
    QString currency{};    ///< of every figure on it; empty for a metric without one
    bool log = false;      ///< positions are log10 of the figure: amounts that span more than a hundredfold
    double median = kNone; ///< of the figures; NaN with fewer than kFewestRows of them
    double lo = kNone;     ///< figures beyond [lo, hi] are drawn at the edge, so that one P/E of 800 does not
    double hi = kNone;     ///< squeeze the others together: three interquartile ranges past the middle half
    int shown = 0;
    int missing = 0; ///< rows that do not report it
    int foreign = 0; ///< rows that report it in another currency
    int below = 0;   ///< rows drawn at the lower edge because they lie beyond it
    int above = 0;   ///< the same at the upper one
    int beyond() const { return below + above; }

    /// Where a row goes, NaN = nowhere. Never beyond the edges.
    double place(const ScreenerRow& row) const;
    /// The figure at a position.
    double figure(double place) const;
    /// A position of an edge that has figures beyond it: −1 the lower one, +1 the upper one, 0 neither.
    int edge(double place) const;
};
Axis axis_of(const QVector<ScreenerRow>& rows, const Metric& metric);

/// Where one row stands on a metric.
struct Standing {
    Metric metric{};
    double value = kNone;
    double median = kNone;
    /// The share of the rows it does better than, in the direction the criterion asks for; without a
    /// direction the share it is higher than. Ties count half. NaN = not reported, or too few to rank.
    double rank = kNone;
    QString currency{};
    int among = 0; ///< rows ranked
};
QVector<Standing> standings(const QVector<ScreenerRow>& rows, const QVector<Metric>& metrics, const QString& symbol);

/// A row over all criteria that judge and have a direction, each with equal weight.
struct Overall {
    QString symbol{};
    double average = kNone; ///< of its ranks
    double worst = kNone;
    double best = kNone;
    QString weakest{}; ///< label of the metric behind `worst`
};
struct OverallList {
    int criteria = 0;        ///< taken into account; the list is empty with fewer than two
    int incomplete = 0;      ///< rows left out because they do not report one of them
    QVector<Overall> rows{}; ///< best average first
};
OverallList overall(const QVector<ScreenerRow>& rows, const QVector<Metric>& metrics);

/// How far two metrics rise together across the rows: Spearman's rank correlation, −1..1, which one absurd
/// figure cannot bend. NaN with fewer than 20 rows that have both.
double rank_correlation(const QVector<ScreenerRow>& rows, const Metric& a, const Metric& b, int* pairs = nullptr);

/// Sectors by number of rows, largest first; rows without one are not counted.
QVector<QPair<QString, int>> sectors_of(const QVector<ScreenerRow>& rows);

} // namespace fincept::services::screen_map
