#pragma once
// HeadlineReaction — what a symbol's price did after each headline about it, and whether that is more
// than chance: the move over one hour and one trading day against the headline's tone, the share of
// moves that went the way of the tone against what any other moment of the same prices would give,
// and the size of the moves against ordinary ones. Also: which names' tone and price disagree.
//
// Pure (Qt Core only), unit-tested by tests/tst_headline_reaction.cpp. Moves and shares are PERCENT
// (1.5 = 1.5 %), sizes are multiples (1 = as large as an ordinary move), tones are the feed's score
// -1..1, times are unix seconds.
//
// How a move is measured
//   * From the last price known before the headline: the close of the last bar that had ended, or the
//     open of the bar it fell into when trading had only just begun. The bar's own close would
//     already hold part of the answer.
//   * To the first price at least one hour (one trading day) later. A headline that came while the
//     market was closed is measured from the last close to one hour into the next session (to its
//     close); `closed` marks it.
//   * An hour that runs over the end of the session is not an hour of trading: it is left out.
//
// Ordinary moves are measured by the same rule, as if a headline had come in the middle of every bar
// and after every close, so both sides cover the same stretch of time.
//
// Headlines come in bursts, and five reports of one event share one price move. When chance is judged
// they count for what they are worth together (Kish's effective sample size over separate stretches
// of time), however many headlines there are.
//
// Several event types judged side by side: with eight of them, one in three times some type would
// leave its 19-of-20 range by luck. Their ranges are widened until luck breaks one of the whole list
// in one of 20 cases (Bonferroni, over the types with enough separate stretches to be judged).

#include "services/markets/MarketDataTypes.h"

#include <QString>
#include <QVector>

#include <limits>

namespace fincept::core::market {
struct Venue;
}

namespace fincept::services::news_analytics {

inline constexpr double kNoMove = std::numeric_limits<double>::quiet_NaN();
/// From here on the feed calls a tone bullish (or, below minus this, bearish).
inline constexpr double kClearTone = 0.15;
/// Separate stretches of time a pattern needs before it may be called one.
inline constexpr int kMinEpisodes = 10;

// ── Prices ───────────────────────────────────────────────────────────────────

/// One finished price bar with the time its close was really known.
struct ReactionBar {
    qint64 start = 0;
    qint64 end = 0;
    double open = kNoMove;
    double close = kNoMove;
    int day = 0;            ///< trading day, counted from 0 at the first bar
    qint64 session_end = 0; ///< when that day's trading ends; 0 = unknown
};

/// The bars of a history reply that had ended by `now`, in time order. `venue` (may be null) knows
/// when a session ends: an hourly bar opened at 15:30 in New York is over at 16:00, and a daily bar,
/// which is stamped at midnight, covers the session. Points without a price are dropped.
QVector<ReactionBar> reaction_bars(const QVector<HistoryPoint>& points, int bar_seconds,
                                   const core::market::Venue* venue, qint64 now);

// ── One symbol's headlines ───────────────────────────────────────────────────

struct HeadlineInput {
    qint64 ts = 0;
    double tone = kNoMove; ///< NaN = not scored
    bool undated = false;  ///< `ts` is only when the item was first seen
    QString event_type{};  ///< "EARNINGS", "RATING", ...; empty = none
};

struct HeadlineMove {
    int index = 0;         ///< into the headlines handed in
    int tone_sign = 0;     ///< 1, -1, or 0 for a neutral tone
    bool closed = false;   ///< the market was closed when it came
    double base = kNoMove; ///< the price the moves are measured from
    qint64 base_time = 0;
    double hour = kNoMove; ///< percent; NaN = not measurable (yet)
    double day = kNoMove;
};

enum class ReactionVerdict {
    TooFew, ///< fewer than kMinEpisodes separate stretches of time
    Chance, ///< inside what chance alone gives in 19 of 20 cases
    Above,  ///< moves the way of the tone / larger than ordinary
    Below,  ///< moves against the tone / smaller than ordinary
};

/// The moves after a group of headlines, over one horizon.
struct ReactionRecord {
    QString event_type{}; ///< empty in by_event = headlines without an event type
    int headlines = 0;    ///< with a measured move

    // Direction: headlines with a clear tone only.
    int directed = 0;
    int with_tone = 0;           ///< of these: the price went the way of the tone
    int episodes = 0;            ///< separate stretches of time they fall into
    double effective = 0;        ///< how many independent headlines they are worth
    double share = kNoMove;      ///< percent
    double chance = kNoMove;     ///< percent: what any other moment of the same prices would have given
    double chance_low = kNoMove; ///< chance alone stays within these in 19 of 20 cases (by_event: all types together)
    double chance_high = kNoMove;
    /// 0..1: how often luck alone gets at least this far from `chance`, either way; for by_event: in one
    /// of the judged types. NaN without a verdict.
    double by_luck = kNoMove;
    ReactionVerdict direction = ReactionVerdict::TooFew;

    // Size: every headline whose kind (while trading / market closed) has enough ordinary moves.
    int sized = 0;
    int size_episodes = 0;
    double size = kNoMove; ///< median move as a multiple of the ordinary one
    double size_low = kNoMove;
    double size_high = kNoMove;
    double size_by_luck = kNoMove; ///< the same for the size
    ReactionVerdict extent = ReactionVerdict::TooFew;
};

struct HorizonReading {
    bool possible = false;  ///< the bars are fine enough for this horizon
    int ordinary = 0;       ///< ordinary moves measured
    double usual = kNoMove; ///< median size of an ordinary move in percent (one hour: while trading)
    int pending = 0;        ///< the time is not over yet
    int cut_short = 0;      ///< one hour only: trading ended before the hour did
    ReactionRecord all;
    QVector<ReactionRecord> by_event; ///< most headlines first
    int judged_types = 0;             ///< of these: enough separate stretches for a verdict on the direction
    int sized_types = 0;              ///< the same for the size
};

struct HeadlineReaction {
    int headlines = 0;
    // Left out of everything, in this order:
    int undated = 0;
    int unscored = 0;
    int without_price = 0;       ///< older than the first bar
    int coarse = 0;              ///< came while trading, but the last price before it is over an hour old
    QVector<HeadlineMove> moves; ///< the others, in time order
    HorizonReading hour;
    HorizonReading day;
};
HeadlineReaction headline_reaction(const QVector<HeadlineInput>& headlines, const QVector<ReactionBar>& bars,
                                   int bar_seconds, qint64 now);

// ── Several names ────────────────────────────────────────────────────────────

enum class ToneMatch {
    Unclear, ///< fewer than 3 scored headlines, a neutral tone or a move below 0.5 %
    Agree,
    Disagree,
};
/// The mean tone of a name's headlines against its move today (percent).
ToneMatch tone_match(double mean_tone, int scored, double change);

} // namespace fincept::services::news_analytics
