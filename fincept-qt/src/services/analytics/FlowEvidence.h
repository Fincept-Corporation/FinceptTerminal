#pragma once
// FlowEvidence — what one session of an order book and its trade tape proves: which side trades at
// the market and whether the price follows, the largest orders, how often the order book's
// imbalance signal was right, and from which size on the book costs more than the fee.
//
// Pure (Qt Core only), unit-tested by tests/tst_flow_evidence.cpp. Units as in MarketMicro.h:
// prices in the quote currency, amounts in BASE units, `value` = price × amount, costs and moves in
// basis points, times in epoch ms, shares and rates as fractions; NaN = no answer.

#include "services/analytics/MarketMicro.h"

#include <QSet>
#include <QString>
#include <QVector>

namespace fincept::services::analytics::flow {

inline constexpr double kNoFlow = std::numeric_limits<double>::quiet_NaN();

// ── The tape of a session ────────────────────────────────────────────────────

/// The newest prints, each once: a live stream repeats what the first request already brought.
class PrintTape {
  public:
    explicit PrintTape(int most = 20'000);
    /// False when the print is on the tape already or cannot be used (no time, price or amount).
    /// Ids decide when both prints have one, otherwise time, price, amount and side together.
    bool add(const micro::Print& print, const QString& id = {});
    void clear();
    const QVector<micro::Print>& prints() const { return prints_; }

  private:
    struct Key {
        QString id{};
        size_t look = 0; ///< hash of time, price, amount and side
    };
    int most_ = 0;
    QVector<micro::Print> prints_;
    QVector<Key> keys_; ///< of prints_, index by index
    QSet<QString> ids_;
    QSet<size_t> looks_;
    QSet<size_t> without_id_;
};

// ── Orders at the market ─────────────────────────────────────────────────────

/// Prints of one side in the same millisecond: one order that took several resting ones.
struct Sweep {
    qint64 ms = 0;
    bool buy = false;
    double amount = 0;
    double value = 0;
    double average = kNoFlow;
    int prints = 0;
    /// Where the price stood `after_ms` later against the order's own average, positive = it went
    /// the order's way; NaN while that time has not passed on the tape.
    double after_bps = kNoFlow;
};
/// The `most` largest by value, largest first.
QVector<Sweep> largest_sweeps(const QVector<micro::Print>& prints, int most, qint64 after_ms = 60'000);

/// The shortest of 1, 2, 5, 10, 15, 30 s, 1, 2, 5, 10, 15, 30 min, 1, 2, 4 h that covers `span_ms` with
/// 120 bars.
qint64 bucket_for(qint64 span_ms);

// ── Is the push working ──────────────────────────────────────────────────────

/// How the price answered to buying and selling at the market, bucket by bucket.
struct Response {
    int n = 0;                     ///< buckets with prints and a price before them
    double bps_per_unit = kNoFlow; ///< price move per base unit bought more than sold
    double r2 = kNoFlow;           ///< share of the price movement that this explains
    double t = kNoFlow;
    /// What the price moves over the whole stretch without any direction: the standard deviation of
    /// the bucket moves times √n.
    double typical_bps = kNoFlow;
    bool clear() const { return n >= 30 && t >= 3.0; }
};
Response price_response(const QVector<micro::FlowBar>& bars);

enum class Push {
    TooFew,         ///< under 40 prints
    Balanced,       ///< neither side has 55 % of the volume
    BuyersMove,     ///< buyers push and the price rises
    SellersMove,    ///< sellers push and the price falls
    BuyersAbsorbed, ///< buyers push, the price does not rise by half a typical move
    SellersAbsorbed,
};
Push read_push(const micro::FlowSummary& flow, double typical_bps);

// ── The order book's own signal ──────────────────────────────────────────────

/// (bid − ask) / (bid + ask) of the amounts in the first `levels` levels of each side.
double top_imbalance(const micro::Book& book, int levels = 3);

/// One look at the book a second.
struct Look {
    qint64 ms = 0;
    double mid = kNoFlow;
    double imbalance = kNoFlow;
};

/// The rule of the order book's SIGNAL and ACTION columns.
struct SignalRule {
    double threshold = 0.30;    ///< |imbalance| above it is a signal
    double strong_move = 0.001; ///< a strong one also needs the mid to have moved this much its way …
    int strong_looks = 60;      ///< … since this many looks ago
};
/// 0 none, ±1 buy / sell, ±2 strong.
QVector<int> book_signals(const QVector<Look>& looks, const SignalRule& rule);

/// How often a signal was right. Looks a second apart see almost the same future, so the range that
/// chance allows counts only signals at least one horizon apart.
struct SignalScore {
    int horizon_s = 0;
    int given = 0;         ///< looks with a signal whose outcome is known
    int right = 0;         ///< the mid then stood where the signal pointed (unchanged = not right)
    int separate = 0;      ///< of them, at least one horizon apart
    double base = kNoFlow; ///< hit rate of the same number of buys and sells at any moment of the session
    double low = kNoFlow;  ///< where 19 of 20 signals without any skill would end up
    double high = kNoFlow;
    double move_bps = kNoFlow; ///< average move in the signal's direction
    double hit() const { return given > 0 ? double(right) / given : kNoFlow; }
    bool enough() const { return separate >= 20; }
    bool better() const { return enough() && hit() > high; }
    bool worse() const { return enough() && hit() < low; }
};
QVector<SignalScore> score_signals(const QVector<Look>& looks, const SignalRule& rule, bool strong_only,
                                   const QVector<int>& horizons_s);

// ── Cost of an order ─────────────────────────────────────────────────────────

/// Order value from which the book alone costs `cost_bps`; NaN when the visible levels stay cheaper.
double value_at_cost(const micro::Book& book, bool buy, double cost_bps);

/// The 1, 2, 5, 10, 20, 50 … ladder as an axis: 1 -> 0, 2 -> 1, 5 -> 2, 10 -> 3, in between by the
/// logarithm.
double ladder_position(double value);
double ladder_value(double position);

// ── What is worth saying ─────────────────────────────────────────────────────

/// One order size on both sides of the book, costs without the fee.
struct SizeCost {
    double value = kNoFlow;
    double buy_bps = kNoFlow;
    double sell_bps = kNoFlow;
};

struct FlowFact {
    enum class Kind {
        PushWorks,      ///< n = +1 buyers / −1 sellers; a = price change in percent
        PushAbsorbed,   ///< the same
        NoPush,         ///< a = price change in percent
        LargeAgainst,   ///< n = side of the largest prints; a = its share of them; b = the smallest of them
        FlowDrives,     ///< a = bps per base unit; b = r²; n = buckets
        FlowIrrelevant, ///< b = r²; n = buckets
        ThinSide,       ///< n = +1 buying / −1 selling is dearer; a = times
        BookBeatsFee,   ///< a = value from which the book costs more than the fee
        OutsideValue,   ///< n = +1 above / −1 below the area of most volume; a = its low, b = its high
        FundingHeavy,   ///< n = +1 longs / −1 shorts pay; a = percent a day
        SignalBetter,   ///< n = horizon index; a = hit rate; b = base
        SignalNoBetter,
        SignalWorse,
    };
    Kind kind = Kind::NoPush;
    double weight = 0;
    double a = kNoFlow;
    double b = kNoFlow;
    int n = 0;
};

struct FlowReading {
    micro::FlowSummary flow;
    Response response;
    SizeCost cost;              ///< at the size the user looks at
    double fee_bps = kNoFlow;   ///< taker fee of one side
    double beats_fee = kNoFlow; ///< value_at_cost() of the fee, the dearer side
    double last = kNoFlow;
    double value_low = kNoFlow;
    double value_high = kNoFlow;
    double funding_day = kNoFlow; ///< percent a day; positive = longs pay
    QVector<SignalScore> scores;  ///< of every signal, one per horizon
};
/// Heaviest first; at most one statement about each figure.
QVector<FlowFact> flow_facts(const FlowReading& r);

} // namespace fincept::services::analytics::flow
