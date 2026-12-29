#pragma once
// PredictionEdge — what a prediction market says beyond its price: what all questions of an event add
// up to, the chance at which a trade of a given size just pays, what the last trades did, and who
// holds the contracts.
//
// Pure (Qt Core only), unit-tested by tests/tst_prediction_edge.cpp. Units:
//   * a price and a chance are 0..1. A contract (a "share" on Polymarket) pays 1.00 of the market's
//     currency when its side is right and nothing otherwise, so its price is a chance;
//   * sizes are contracts, amounts are the market's currency, returns are fractions;
//   * NaN = no answer.
// "First" is a market's first outcome (Yes, or the first team). Both outcomes trade in one book: a bid
// for the first at p is an offer of the second at 1 - p.

#include "services/analytics/MarketMicro.h"
#include "services/prediction/PredictionTypes.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::prediction {

inline constexpr double kNoOdds = std::numeric_limits<double>::quiet_NaN();

// ── The whole event ──────────────────────────────────────────────────────────

/// Where an answer stands on a scale, read from its label: "$120,000", "25 bps decrease",
/// "4.25% to 4.50%", "by June 30", "2027".
struct LabelScale {
    enum class Kind { None, Number, Date };
    Kind kind = Kind::None;
    double at = 0;  ///< the number (a range: its low end), or the day as a Julian day
    int side = 0;   ///< +1 = "above", "or more", "after"; -1 = "below", "by", "before"
    QString noun{}; ///< the word that is counted ("seat"), empty without one
};
/// `today` gives a date without a year ("March 31") its next one.
LabelScale label_scale(const QString& label, const QDate& today);

/// One question of an event and the price of its Yes.
struct EventQuestion {
    QString id{};
    QString label{};         ///< "Candidate A", "Above 4.5%"
    QString question{};      ///< in full: "by" in it makes a date a deadline
    double chance = kNoOdds; ///< price of Yes; NaN or 0 while open: neither traded nor quoted
    bool closed = false;     ///< its price is then a result
};

/// Whether more than one of the questions can come true.
enum class Exclusivity { Unknown, OnlyOne, Several };

struct EventBoard {
    enum class Order {
        ByChance, ///< the likeliest first
        Numbers,  ///< along the scale of the labels, a catch-all ("Other") last
        Dates,
    };
    Order order = Order::ByChance;
    Exclusivity exclusivity = Exclusivity::Unknown;
    QVector<EventQuestion> open; ///< the open questions with a price, in `order`
    int unpriced = 0;            ///< open without a price
    int closed = 0;
    bool decided = false; ///< only one can come true, and a closed one has
    double sum = kNoOdds; ///< of the prices in `open`
    /// Every label is a limit in the same direction ("above 4%", "above 5%"; "by March", "by June"),
    /// so each answer contains the next one and the chances must only rise or only fall.
    bool ladder = false;
    /// Half of the chance lies on either side: of `middle_from` itself when `middle_to` is the same,
    /// otherwise between the two (indices into `open`; -1 = not known, or beyond the listed limits).
    int middle_from = -1;
    int middle_to = -1;
    /// Neighbours on the scale (indices into `open`) whose prices contradict each other by 2 points or more.
    QVector<QPair<int, int>> contradictions;

    /// What all Yes prices add up to beyond 1, where only one can come true. Above 0: the surcharge a
    /// buyer of every answer would pay. Below 0: the rest of an answer that is not listed, or old prices.
    double surplus() const;
    /// The price with the surcharge taken out in proportion; NaN where the sum says nothing.
    double fair(int i) const;
    /// The likeliest one and the next, as indices into `open`; -1 = none.
    int favourite(int rank = 0) const;
};
/// Questions whose label is the whole question are shortened to what tells them apart.
EventBoard event_board(const QVector<EventQuestion>& questions, Exclusivity exclusivity, const QDate& today);

// ── A trade ──────────────────────────────────────────────────────────────────

/// One price of the offers, the cheapest first.
struct OfferStep {
    double price = 0;
    double break_even = 0; ///< with the fee per contract: the chance at which buying here just pays
    double size = 0;
    double total = 0; ///< contracts on offer up to and including this price
};
/// Offers of one side. Empty when the book is crossed: it is then caught between two updates.
/// An unknown fee counts as none.
QVector<OfferStep> offer_steps(const PredictionOrderBook& book, bool first, const TradingFee& fee);

/// An order that takes `wanted` contracts from the offers at once.
struct TradeCost {
    double wanted = 0;
    double filled = 0;      ///< contracts the visible offers hold for it
    double paid = 0;        ///< without the fee
    double fee = kNoOdds;   ///< before the exchange's rounding; NaN = not known
    double best = kNoOdds;  ///< the first price it takes
    double worst = kNoOdds; ///< the last one
    bool complete() const { return filled > 0 && filled >= wanted * (1 - 1e-12); }
    double cost() const { return fee == fee ? paid + fee : paid; }
    double average() const { return filled > 0 ? paid / filled : kNoOdds; }
    /// The chance at which the trade neither gains nor loses. Without a known fee it is a little too low.
    double break_even() const { return filled > 0 ? cost() / filled : kNoOdds; }
    double if_right() const { return filled > 0 ? filled - cost() : kNoOdds; }
    double if_wrong() const { return filled > 0 ? -cost() : kNoOdds; }
    /// Average result of the trade if its side is right with this chance.
    double expected(double chance) const { return chance * filled - cost(); }
};
TradeCost trade_cost(const PredictionOrderBook& book, bool first, double contracts, const TradingFee& fee);
/// What the bids pay for the same contracts at once, fee taken off; NaN when they do not take them all.
double exit_value(const PredictionOrderBook& book, bool first, double contracts, const TradingFee& fee);

struct HoldingReturn {
    double days = kNoOdds;     ///< to the end date; the payout can come later
    double if_right = kNoOdds; ///< of the money paid
    double per_year = kNoOdds; ///< the same for 365 days, without compounding; NaN under a week
};
HoldingReturn holding_return(const TradeCost& cost, const QDateTime& now, const QDateTime& ends);

/// Most of the capital the Kelly rule is shown to put on one question: the rule trusts the estimate fully.
inline constexpr double kKellyCap = 0.10;
/// Share of the capital that makes it grow fastest if the estimate is exactly right. 0 without an edge.
struct KellyStake {
    double full = kNoOdds; ///< (chance - break-even) / (1 - break-even)
    double half = kNoOdds;
    double stake = kNoOdds; ///< half, at most kKellyCap
};
KellyStake kelly_stake(double chance, double break_even);

/// What is on offer below the user's own estimate.
struct WorthBuying {
    double contracts = 0;
    double cost = 0;     ///< with the fee
    double expected = 0; ///< average result at that estimate
};
WorthBuying worth_buying(const QVector<OfferStep>& steps, double chance);

// ── The last trades ──────────────────────────────────────────────────────────

/// A trade in terms of the first outcome: buying the second at p is selling the first at 1 - p.
struct FirstPrint {
    qint64 ms = 0;
    double price = 0;
    double contracts = 0;
    bool bought = false; ///< the first outcome was bought (or the second sold) at the market
    double money = 0;    ///< price × contracts in the outcome it was made in
};
struct TradeFlow {
    analytics::micro::FlowSummary sums; ///< prices and sides in terms of the first outcome
    QVector<FirstPrint> prints;         ///< oldest first
    QVector<FirstPrint> largest;        ///< by money, five at most
    int left_out = 0;                   ///< without a known outcome, side or time
    qint64 from_ms = 0;
    qint64 to_ms = 0;
    double net() const { return sums.delta(); }
    /// Share of all contracts in the largest single trade; NaN without one.
    double largest_share() const;
};
TradeFlow trade_flow(const QVector<PredictionTrade>& trades, const QString& first, const QString& second);

// ── The holders ──────────────────────────────────────────────────────────────

struct HolderPosition {
    QString name{};
    bool first = true; ///< holds the first outcome
    double contracts = 0;
    double entry = kNoOdds; ///< average price paid; NaN or 0 = not given
};
struct HolderSide {
    int listed = 0;
    double contracts = 0;     ///< of the listed holders together
    double base = kNoOdds;    ///< what the shares below refer to
    bool of_all = false;      ///< base = every contract there is; otherwise the listed ones
    double largest = kNoOdds; ///< share of the largest holder
    double top_ten = kNoOdds; ///< NaN with ten or fewer listed and no better base than those
    int with_entry = 0;
    double entry = kNoOdds; ///< average price paid, weighted by size
    double entry_low = kNoOdds;
    double entry_high = kNoOdds;
    double entry_cover = 0; ///< share of the listed contracts behind `entry`
};
struct HolderRead {
    HolderSide first;
    HolderSide second;
};
/// `outstanding`: contracts of each side there are (open interest: every contract of one side has a
/// counterpart); NaN = not known. A figure smaller than the listed holdings is not used.
HolderRead holder_read(const QVector<HolderPosition>& holders, double outstanding);

// ── What stands out ──────────────────────────────────────────────────────────

/// Everything a reading may refer to.
struct EdgeView {
    EventBoard board;
    bool first = true; ///< the side of the trade
    TradeCost cost;
    double exit = kNoOdds;   ///< exit_value() of the same contracts
    double chance = kNoOdds; ///< the user's own estimate for that side; NaN = none given
    double days = kNoOdds;   ///< to the end date
    WorthBuying worth;
    double price = kNoOdds; ///< of the first outcome now
    TradeFlow flow;
    HolderRead holders;
    qint64 now_ms = 0;
};

/// A fact ready to be put into words; `weight` orders them, highest first. One statement per figure.
struct EdgeFact {
    enum class Kind {
        // The event
        Contradiction, ///< name / name2 = neighbouring limits, a / b = their prices
        Surcharge,     ///< a = sum of all Yes prices, b = beyond 1, n = answers
        Gap,           ///< a = sum, b = short of 1, n = answers
        Middle,        ///< name (and name2 when it lies between two)
        Favourite,     ///< name at a, next name2 at b
        OpenRace,      ///< name = favourite at a, n = answers it takes to reach an even chance
        // The trade
        CannotWin,      ///< a = break-even, 1 or more
        NoEdge,         ///< a = own estimate, b = break-even
        WorthUpTo,      ///< a = contracts on offer below the own estimate, b = what they cost
        EarnsPerYear,   ///< a = average return at the own estimate until the end, b = the same for a year
        ThinBook,       ///< a = contracts on offer, b = wanted
        SizeMovesPrice, ///< a = average price, b = best offer
        CostlyExit,     ///< a = loss when sold back at once as a share of the cost, b = the amount
        SmallPrize,     ///< a = right trades it takes to make up for one wrong one
        LongShot,       ///< a = one in so many has to come true
        // The trades
        OldPrice, ///< a = hours since the last trade
        OneTrade, ///< a = its share of all contracts traded, b = its money, n = trades
        OneSided, ///< a = share of the pressing side (name2 empty = bought), b = price change, n = trades
        // The holders
        Concentrated, ///< a = share of the largest ten (b = of the largest); m = 1 for the first outcome
        EntryAhead,   ///< a = average price paid, b = price now, m as above: the holders are in profit
        EntryBehind,  ///< the same at a loss
    };
    Kind kind = Kind::Favourite;
    double weight = 0;
    double a = kNoOdds;
    double b = kNoOdds;
    int n = 0;
    int m = 0;
    QString name{};
    QString name2{};
};
QVector<EdgeFact> edge_facts(const EdgeView& v);

} // namespace fincept::services::prediction
