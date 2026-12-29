#pragma once
// MarketInternals — what a list of quotes says as a whole: how many names are in an uptrend, how
// many sit near a yearly high or low, how far apart they move today, which group leads, and which
// of these facts are worth saying first.
//
// Everything comes from the quotes a screen already holds (QuoteData carries the 50- and 200-day
// averages, the 52-week range and the average volume). Pure (Qt Core only), unit-tested by
// tests/tst_market_internals.cpp. Changes and distances are PERCENT (1.5 = 1.5 %), as in QuoteData.
//
// Not every quote is an asset. A currency pair that rises has gained nothing, and a yield or a
// volatility index "above its 200-day average" is no uptrend: the caller says so with `standing`
// (core/instrument/QuoteMeaning.h knows which is which).

#include "services/markets/MarketDataTypes.h"

#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::analytics {

inline constexpr double kNoReading = std::numeric_limits<double>::quiet_NaN();

struct InternalsMember {
    enum class Standing {
        Asset,   ///< a rise is a gain: counts everywhere
        MapOnly, ///< a currency pair: it has a trend and a yearly range, but is in no share
        LeftOut, ///< a yield, a volatility gauge
    };
    QString symbol;
    QString name;
    QString group; ///< panel, sector or list the name belongs to
    QuoteData quote;
    Standing standing = Standing::Asset;
    bool usable = true; ///< false: no quote, a failed one or one too old to count
};

/// Where one name stands against its own averages and yearly range.
struct TrendPosition {
    QString symbol;
    QString name;
    QString group;
    bool counts = true;         ///< false: InternalsMember::Standing::MapOnly
    double change = kNoReading; ///< today
    double vs_50 = kNoReading;  ///< price against its 50-day average
    double vs_200 = kNoReading;
    double range_at = kNoReading;  ///< 0 = at the 52-week low, 100 = at the high
    double from_high = kNoReading; ///< <= 0
    bool has_trend() const { return vs_50 == vs_50 && vs_200 == vs_200; }
};

struct GroupInternals {
    QString group;
    int members = 0; ///< with a quote
    int assets = 0;  ///< of them, those a rise is a gain for: the next three are about them
    int up = 0;
    double median_change = kNoReading;
    double median_vs_50 = kNoReading; ///< from 3 names with an average on
    /// Position in the 52-week range over its members: 0..100, from 3 on.
    double range_low = kNoReading;
    double range_q1 = kNoReading;
    double range_mid = kNoReading;
    double range_q3 = kNoReading;
    double range_high = kNoReading;
};

struct Internals {
    int assets = 0; ///< on the list; the figures below are about those of them with a quote
    int quoted = 0;
    int up = 0;
    int down = 0;
    int flat = 0;
    double median_change = kNoReading;
    double spread = kNoReading; ///< middle half of today's moves, in percentage points (Q3 − Q1)
    int with_50 = 0;
    int above_50 = 0;
    int with_200 = 0;
    int above_200 = 0;
    int with_range = 0;
    int near_high = 0; ///< within 5 % of the 52-week high
    int near_low = 0;
    QVector<TrendPosition> names; ///< the quoted ones, in the order given
    QVector<GroupInternals> groups;

    double share_above_50() const { return with_50 > 0 ? 100.0 * above_50 / with_50 : kNoReading; }
    double share_above_200() const { return with_200 > 0 ? 100.0 * above_200 / with_200 : kNoReading; }
    double share_up() const { return quoted > 0 ? 100.0 * up / quoted : kNoReading; }
};
Internals market_internals(const QVector<InternalsMember>& members);

/// A fact about the list, ready to be put into words. `weight` orders them, highest first.
struct InternalsFact {
    enum class Kind {
        LongUptrend,   ///< a = share above the 200-day average, n of m
        LongDowntrend, ///< same
        Split,         ///< same: neither side has 60 %
        // The short trend has moved away from the long one by at least 20 points (a = share above the
        // 200-day average, b = above the 50-day one). Said instead of the three above.
        Pullback,      ///< b lower, and the list is in a long-term uptrend
        Weakening,     ///< b lower, without one
        Recovery,      ///< b higher, and the list is in a long-term downtrend
        Strengthening, ///< b higher, without one
        NearHighs,     ///< n near a high, m near a low
        NearLows,      ///< n near a low, m near a high
        Leader,        ///< name = group, a = its median distance from the 50-day average
        Laggard,       ///< same
        Stretched,     ///< n names more than 25 % above their 50-day average, name = up to three of them
        OneSidedDay,   ///< a = share up today, b = median move, n up of m
        QuietDay,      ///< b = median move, a = spread
    };
    Kind kind = Kind::Split;
    double weight = 0;
    double a = kNoReading;
    double b = kNoReading;
    int n = 0;
    int m = 0;
    QString name;
};
/// What stands out, most important first. Nothing is said about a share of fewer than 10 names.
QVector<InternalsFact> internals_facts(const Internals& in);

} // namespace fincept::services::analytics
