#pragma once
// SeriesLinks — how dated series move together, and which of two moves first.
//
// Pure (Qt Core only; the caller says what "now" is), unit-tested by tests/tst_series_links.cpp.
//
// Always about CHANGES, never levels: two series that both grow are "correlated" at 0.99 without having
// anything to do with each other. How a pair is compared:
//   * at the spacing of the coarser one. Finer values are averaged over the week, month, quarter or
//     year, as statistical offices do; a period that is still running, or only half covered at the
//     start of the data, is left out. Two daily series are compared on the days both have;
//   * changes are percent for a level, points for a rate, own units for a balance (see ChangeIn);
//   * where the calendar moves a series (find_season), the usual change of that month or quarter is
//     taken out first, or every pair of unadjusted series would seem related;
//   * by rank (Spearman): the largest change counts for one place in the order, however large. By size,
//     one month such as April 2020 makes twins of two series that have nothing in common, or hides a
//     link that holds in every other month. `by_size` is kept to say so (see `swayed`);
//   * with at least 24 pairs of changes, otherwise there is no figure, and with the latest 2,600: ten
//     years of days, fifty of weeks, everything coarser. How two series moved in 1970 says little.
//
// How much chance alone produces: in one of twenty unrelated pairs the correlation exceeds `noise`.
// Changes that come in runs (averages, smoothed data) hold less evidence than their number says, so
// noise rests on `effective`, the pairs that independent changes would have needed for the same
// certainty (Bartlett, over the periods both have). Correlation is not cause, however sure it is.

#include "services/analytics/SeriesContext.h"

#include <QStringList>
#include <QVector>

namespace fincept::services::analytics {

inline constexpr int kLinkMinPairs = 24;
inline constexpr int kLinkMaxPairs = 2600;

enum class LinkStep { Day, Week, Month, Quarter, HalfYear, Year };

/// One pair of series, `a` and `b` as indexes into the list that was given.
struct SeriesLink {
    int a = -1;
    int b = -1;
    LinkStep step = LinkStep::Month;
    int pairs = 0;              ///< changes both have at the same time
    double effective = kNoStat; ///< see above
    double corr = kNoStat;      ///< of changes at the same time, by rank; NaN below 24 pairs
    double noise = kNoStat;
    /// Shift at which one leads: beyond best_noise and clearly closer than at the same time; else 0.
    /// k > 0: b moves k steps BEFORE a (LeadLag's convention), k < 0: a before b.
    int lead = 0;
    double lead_corr = kNoStat; ///< at that shift; NaN without a lead
    /// What the best of all shifts reaches by chance in one of a hundred unrelated pairs. Stricter than
    /// `noise`, because a list of twelve series has 66 pairs in which to find a lead.
    double best_noise = kNoStat;
    double by_size = kNoStat; ///< the usual correlation (Pearson) at the same shift as used()
    /// Rank and size tell different stories: a few extreme changes look like a link, or blur one.
    bool swayed = false;
    bool a_deseasoned = false;
    bool b_deseasoned = false;
    bool usable() const { return corr == corr; }
    bool beyond_chance() const { return usable() && (corr >= noise || corr <= -noise); }
    /// The figure that counts: at the lead where there is one, else at the same time.
    double used() const { return lead != 0 ? lead_corr : corr; }
    /// There is something to say about: one leads, or they move together beyond chance.
    bool related() const { return lead != 0 || beyond_chance(); }
    /// How far beyond chance used() is: 1 = just there. 0 = no figure.
    double clearness() const;
};

/// Everything about one pair. `leader` is the series whose changes are laid across: the one that moves
/// first, or `link.a` when neither does.
struct SeriesLinkDetail {
    SeriesLink link;
    LeadLag lags; ///< correlation at every shift
    int leader = -1;
    int follower = -1;
    ChangeIn leader_in = ChangeIn::Percent;
    ChangeIn follower_in = ChangeIn::Percent;
    /// The pairs of changes at that shift (none: at the same time), oldest first: x is the period of the
    /// follower's change, the leader's happened |lead| steps before it.
    QVector<double> x;
    QVector<double> leader_change;
    QVector<double> follower_change;
    int largest = -1;         ///< the change that drives size and rank furthest apart, index into x
    LineFit fit;              ///< follower on leader, by size: says little when link.swayed
    QVector<QPointF> rolling; ///< x = epoch ms, y = correlation (by rank) of the `window` pairs up to it
    int window = 0;
    double rolling_noise = kNoStat; ///< what chance alone reaches in one such window
};

struct SeriesLinks {
    QVector<SeriesLink> links;       ///< every pair with a < b
    QVector<QVector<double>> matrix; ///< correlations; NaN where a pair has too few changes
    /// How many independent things the series amount to; NaN when an entry is missing.
    double independent = kNoStat;
    const SeriesLink* find(int a, int b) const;
};

/// Every pair of `series`. Projections and values after `now_ms` do not count.
SeriesLinks series_links(const QVector<ContextSeries>& series, double now_ms);
/// `a` and `b` are indexes into `series`, in the order wanted for "a on b".
SeriesLinkDetail series_link_detail(const QVector<ContextSeries>& series, int a, int b, double now_ms);

/// A fact about a pair or the whole list, ready to be put into words, the most important first.
struct LinkFact {
    enum class Kind {
        TooFew,    ///< n pairs of changes, not enough for a figure
        Together,  ///< a = correlation, b = what chance reaches, n pairs
        Against,   ///< same, negative
        Unrelated, ///< same, within chance
        Leads,     ///< n = steps, a = correlation at that shift, b = at the same time
        Extremes,  ///< a few extreme changes distort it: a = by size, b = by rank, n = the largest, index into x
        Elsewhere, ///< in another pair `first` moves n steps before `then`, a = correlation at that shift
        Response,  ///< a = change of the follower per unit of the leader
        Fading,    ///< a = correlation of the latest window, b = over everything
        Lasting,   ///< a = share of all windows (0..1) with the same sign as the whole
        OneTheme,  ///< n series amount to only a independent things (six tenths of n or fewer)
    };
    Kind kind = Kind::Unrelated;
    double weight = 0;
    double a = kNoStat;
    double b = kNoStat;
    int n = 0;
    int first = -1; ///< indexes into the list of series
    int then = -1;
};
QVector<LinkFact> link_facts(const SeriesLinkDetail& d, const SeriesLinks& all);

/// The names without the parts all of them share: "Brazil", "Mexico" for "Annual – Brazil – GDP growth",
/// "Annual – Mexico – GDP growth". Names that would end up empty or equal are returned as they came.
QStringList distinct_names(const QStringList& names);

/// The two-sided normal quantile: |z| exceeds it with probability `p` (0.05 → 1.96).
double two_sided_z(double p);
/// Pairs of independent changes worth as much as these (Bartlett 1946), at most their number.
double effective_pairs(const QVector<double>& a, const QVector<double>& b);

} // namespace fincept::services::analytics
