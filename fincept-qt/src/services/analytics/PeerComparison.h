#pragma once
// PeerComparison — many series of one unit side by side: who is high, who is low, who moved most, and are
// they growing apart?
//
// Pure (Qt Core only; the caller says what "now" is), unit-tested by tests/tst_peer_comparison.cpp.
//
//   * One common period. The newest figure of one country may be for 2025, of another for 2019. Compared is
//     the newest period in which three quarters of the usual number of series have a value ("usual" = the
//     most that any period of the last ten years has); who has none for it is in `missing`.
//   * Groups ("World", "Euro area") stand beside the others: they are never ranked and are no part of the
//     middle or the spread.
//   * Ranks then and now are taken among the series that have both years, and the spread is that of the
//     same series throughout. Otherwise a newcomer would move all others.
//   * Projections do not count. Days and weeks count as the last value of their month.

#include "services/analytics/SeriesContext.h"

#include <QString>
#include <QVector>

namespace fincept::services::analytics {

struct PeerSeries {
    QString name{};
    QVector<QPointF> points{}; ///< x = epoch ms (UTC, start of the period), in any order
    bool group = false;        ///< a group of the others ("World")
};

/// A list as its source describes it.
struct PeerList {
    QVector<PeerSeries> series{};
    SeriesKind kind = SeriesKind::Level;
    QString unit{};                  ///< in words
    double projected_from = kNoStat; ///< epoch ms, as in ContextSeries
    bool countries = false;          ///< countries and groups of them; else items, banks, ...
};

/// One series at the common period.
struct PeerRow {
    int series = -1; ///< index into the list that was given
    double value = kNoStat;
    int rank = 0;            ///< 1 = highest; equal values share the better rank
    double change = kNoStat; ///< on the year before, in PeerComparison::in
    double low = kNoStat;    ///< its own ten years up to the common period; NaN below three values
    double middle = kNoStat; ///< their median
    double high = kNoStat;
    double before = kNoStat; ///< the value five years before
    int rank_before = 0;     ///< then, among the series that have both years; 0 = it lacks one of them
    int rank_among = 0;      ///< now, among the same series
    double newest = kNoStat; ///< a later value of its own that is not compared; NaN = none
    double newest_x = kNoStat;
    /// Places towards the top since then; negative = down.
    int climbed() const { return rank_before > 0 ? rank_before - rank_among : 0; }
};

/// The spread at one period, over the same series throughout.
struct PeerSpread {
    double x = kNoStat; ///< epoch ms
    double low = kNoStat;
    double middle = kNoStat;
    double high = kNoStat;
};

struct PeerComparison {
    enum class Apart {
        Unknown,  ///< too few series, or a unit in which a growing world alone spreads them
        Wider,    ///< the spread grew and most series moved away from the middle, beyond chance
        Narrower, ///< the opposite
        Same,     ///< neither
    };

    double at = kNoStat; ///< the common period, epoch ms; NaN = nothing to compare
    SeriesPace pace = SeriesPace::Unknown;
    ChangeIn in = ChangeIn::Points; ///< unit of the changes, the same for all
    bool by_ratio = false;          ///< levels above zero: "three times as large" counts, not "larger by"
    QVector<PeerRow> rows;          ///< highest first, without the groups
    QVector<PeerRow> groups;        ///< those with a value for the period; without ranks
    QVector<int> missing;           ///< series without a value for the period, groups not among them
    double lower = kNoStat;         ///< quarter, half and three quarters of the rows lie below these
    double middle = kNoStat;
    double upper = kNoStat;
    int with_both = 0; ///< rows that have the year five years before as well

    /// Oldest first. The middle half of the series; with fewer than eight, the lowest and the highest.
    QVector<PeerSpread> spread;
    bool full_range = false;
    int spread_series = 0;  ///< how many series it follows
    double then = kNoStat;  ///< the period it is compared with: ten years before, else five
    double width = kNoStat; ///< upper less lower end; their ratio when by_ratio
    double width_then = kNoStat;
    int further = 0; ///< series further from the middle than then
    int closer = 0;
    Apart apart = Apart::Unknown;

    bool usable() const { return rows.size() >= 3; }
    const PeerRow* row_of(int series) const;
};

/// Needs three series with a value in one period; `projected_from` as in ContextSeries.
PeerComparison compare_peers(const QVector<PeerSeries>& series, SeriesKind kind, double projected_from, double now_ms);

/// A fact about the list, ready to be put into words, the most important first.
struct PeerFact {
    enum class Kind {
        Place,      ///< the picked series: rank n of m, a = its value, b = the middle one
        PlaceMoved, ///< the picked series: from rank n to rank k in five years, among m
        Apart,      ///< a = width now, b = width then; n of m series are further from the middle
        Closer,     ///< same; n of m are closer to it
        SameWidth,  ///< same width as then, within chance
        Width,      ///< fewer than eight series, or no verdict possible: a = width now, b = then
        Climb,      ///< `series` gained most places in five years: from rank n to rank k, among m
        Drop,       ///< lost most
        Rise,       ///< `series` rose most on the year: a = change
        Fall,       ///< fell most
    };
    Kind kind = Kind::Place;
    double weight = 0;
    int series = -1;
    double a = kNoStat;
    double b = kNoStat;
    int n = 0;
    int k = 0;
    int m = 0;
};
/// `picked`: index of the series the user looks at; -1 = none.
QVector<PeerFact> peer_facts(const PeerComparison& c, int picked);

/// Two-sided chance that of n tosses at least this many (or few) show one side.
double sign_test(int one_side, int n);

} // namespace fincept::services::analytics
