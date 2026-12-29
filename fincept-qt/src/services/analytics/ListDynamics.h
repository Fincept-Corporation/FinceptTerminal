#pragma once
// ListDynamics — what a list of names is doing: which are ahead, which of the latest moves are out of the
// ordinary, and how much of the list's variety is real.
//
// Fed with what a watchlist already holds: a year of daily bars per name
// (MarketDataService::performance_history_topic) and its quote. Pure (Qt Core only), unit-tested by
// tests/tst_list_dynamics.cpp.
//
// Units: returns, moves and distances in PERCENT or percentage points, each name in its own currency;
// correlations −1..1. NaN (kNoStat) = too little data to say.
//
// Days are the exchanges' session dates (NormalDay.h). Tokyo, London and New York share a date but close
// hours apart, which makes them look less related than they are: ListTogether::apart says when that is so.

#include "services/analytics/NormalDay.h"

#include <QPointF>
#include <QStringList>

namespace fincept::services::analytics {

inline constexpr int kTrailWeeks = 6;     ///< earlier positions of a name, one a week
inline constexpr int kFewestToRank = 3;   ///< names a list needs before one of them can be ahead of it
inline constexpr int kTogetherDays = 90;  ///< calendar days behind a correlation, as the matrix' "3 months"
inline constexpr double kNearlyOne = 0.8; ///< from this correlation on two names are close to one position
inline constexpr double kOutOfLine = 2.0; ///< a move of more normal days than this is out of the ordinary

struct ListMember {
    QString symbol{};
    QString name{};
    QVector<HistoryPoint> bars{}; ///< a year of daily bars, empty = none
    QuoteData quote{};
    bool quoted = false; ///< the quote can be used: delivered, no error, not an old copy
};

/// Three months and one month against the list's median.
enum class ListPlace {
    None,      ///< too little history, or nothing that can be held (a yield, a volatility gauge)
    Leading,   ///< ahead in both
    Fading,    ///< ahead over three months, not over the last one
    Improving, ///< ahead over the last month, not over three
    Lagging,   ///< ahead in neither
};

struct ListName {
    QString symbol{};
    QString name{};
    double three_months = kNoStat; ///< return up to the current price, as the watchlist's 3M column
    double one_month = kNoStat;    ///< as its 1M column
    double ahead_3m = kNoStat;     ///< points ahead (+) of or behind (−) the list's median
    double ahead_1m = kNoStat;
    ListPlace place = ListPlace::None;
    QVector<QPointF> trail{}; ///< (ahead_3m, ahead_1m) of the past weeks as far as they are known, oldest first
    UsualMoves usual{};
    MoveReading today{}; ///< not known() for a quote from an earlier week
};

struct ListState {
    QVector<ListName> names{}; ///< the members, in their order
    double median_3m = kNoStat;
    double median_1m = kNoStat;
    int placed = 0;   ///< names with a place
    int unplaced = 0; ///< names that could have one and have too short or too old a history
    int leading = 0;
    int judged = 0;            ///< names whose latest move can be compared with their normal day
    int unusual = 0;           ///< of them moved more than kOutOfLine normal days
    double expected = kNoStat; ///< how many of them do on an average day of the past year
    /// Clearly more than an average day has. From five names on.
    bool busy() const { return judged >= 5 && unusual >= 2 * expected + 2; }
};
ListState list_state(const QVector<ListMember>& members);

/// Two names and how closely they move together, now and over the past year.
struct ListPair {
    QString a{};
    QString b{};
    double now = kNoStat;
    double low = kNoStat; ///< the year's range; NaN with fewer than 60 days of it
    double q1 = kNoStat;
    double mid = kNoStat;
    double q3 = kNoStat;
    double high = kNoStat;
};

/// How the names move together, measured on daily moves of the last kTogetherDays days. Sessions that are
/// still running are left out.
struct ListTogether {
    int names = 0;            ///< with enough moves in common
    int days = 0;             ///< trading days measured
    double average = kNoStat; ///< average correlation of all pairs
    /// Held in equal risk shares, the names together swing like this many unrelated ones: 1..names.
    double independent = kNoStat;
    QVector<QDate> day{}; ///< `average` through the past year, up to the last finished day
    QVector<double> past{};
    double usual = kNoStat; ///< its median; needs 60 days
    double rank = kNoStat;  ///< percentile of `average` in it
    int pairs = 0;
    int nearly_one = 0;          ///< of them at kNearlyOne or more
    QVector<ListPair> closest{}; ///< up to six, closest first
    QString loner{};             ///< the name least related to the others; from four names on
    double loner_average = kNoStat;
    bool apart = false; ///< some of the markets close more than four hours apart
};
/// Takes tens of milliseconds for 200 names, so keep the answer: it depends on the bars and on which sessions
/// are over, not on the prices of the running one.
ListTogether list_together(const QVector<ListMember>& members);

/// A fact about the list, ready to be put into words. `weight` orders them, highest first.
struct ListFact {
    enum class Kind {
        BusyDay,     ///< n of m names moved more than two normal days, on an average day a of them
        LivelyDay,   ///< same: more than on an average day, but not strikingly so
        CalmDay,     ///< same: no more than usual
        FurthestOut, ///< names = who; a = the move, b = in normal days, n = larger falls (rises) in the past year
        Leaders,     ///< names = the strongest of the n (of m) that are ahead in both spans
        Fading,      ///< names = clearly ahead over three months, clearly behind over the last one
        Improving,   ///< the opposite
        Spread,      ///< n names swing together like a unrelated ones
        Closer,      ///< a = average correlation, higher than on b percent of the past year's days
        Looser,      ///< same, lower than on b percent
        NearlyOne,   ///< names = the closest pair, a = its correlation; n of m pairs at kNearlyOne or more
        OnItsOwn,    ///< names = who; a = its average correlation with the others
    };
    Kind kind = Kind::CalmDay;
    double weight = 0;
    double a = kNoStat;
    double b = kNoStat;
    int n = 0;
    int m = 0;
    QStringList names{}; ///< symbols
};
QVector<ListFact> list_facts(const ListState& state, const ListTogether& together);

} // namespace fincept::services::analytics
