#pragma once
// MarketMicro — what an order book and a trade tape say about trading now: what an order of a
// given size would cost, how much stands close to the price and on which side, which side trades
// at the market, and at which prices the volume was done.
//
// Pure (Qt Core only), unit-tested by tests/tst_market_micro.cpp. Units:
//   * prices in the quote currency, amounts in BASE units (a caller whose venue counts contracts
//     converts them first), `value` = price × amount in the quote currency;
//   * costs in basis points of the mid price, never negative: 0 would be trading at the mid;
//   * NaN = no answer (one-sided or crossed book, not enough depth on screen).
// A book is the levels the venue sent. What lies beyond them is not known, so a size or a
// distance the visible levels do not cover has no answer rather than a flattering one.

#include <QPair>
#include <QVector>
#include <QtGlobal>

#include <limits>

namespace fincept::services::analytics::micro {

inline constexpr double kNoMicro = std::numeric_limits<double>::quiet_NaN();

// ── Order book ───────────────────────────────────────────────────────────────

using Level = QPair<double, double>; ///< price, amount
using Levels = QVector<Level>;

struct Book {
    Levels bids; ///< highest first
    Levels asks; ///< lowest first
    bool two_sided() const { return !bids.isEmpty() && !asks.isEmpty(); }
};
/// Sorted best first, without empty or non-finite levels. Empty when the best bid is not below
/// the best ask: such a book is caught mid-update and any figure from it would be wrong.
Book clean_book(const Levels& bids, const Levels& asks);

double mid_price(const Book& book);
double spread_bps(const Book& book);
/// The mid leaning towards the side with less size at the touch, where the price moves more easily.
double micro_price(const Book& book);

/// A market order walked through the book.
struct Fill {
    double filled = 0; ///< base units
    double value = 0;  ///< quote currency
    double average = kNoMicro;
    double worst = kNoMicro;    ///< the last level it reaches
    double cost_bps = kNoMicro; ///< average price against the mid
    bool complete = false;      ///< false: the visible levels do not hold the size
};
Fill walk_amount(const Book& book, bool buy, double amount);
/// The same for a size given in the quote currency.
Fill walk_value(const Book& book, bool buy, double value);

struct CostPoint {
    double value = 0;      ///< order size in the quote currency
    double buy = kNoMicro; ///< bps; NaN = the visible book is too thin
    double sell = kNoMicro;
};
QVector<CostPoint> cost_curve(const Book& book, const QVector<double>& values);
/// Order sizes 1, 2, 5, 10, 20, 50 … × 10^k that the visible book can fill on at least one side, at
/// most `count` of them, the largest ones.
QVector<double> order_sizes(const Book& book, int count = 9);

/// What stands within a distance of the mid, in the quote currency.
struct DepthBand {
    double bps = 0;
    double bid = kNoMicro; ///< NaN: the visible levels end before the distance does
    double ask = kNoMicro;
    /// (bid − ask) / (bid + ask): +1 = only buyers.
    double imbalance() const { return bid + ask > 0 ? (bid - ask) / (bid + ask) : kNoMicro; }
};
QVector<DepthBand> depth_bands(const Book& book, const QVector<double>& distances_bps);

/// A level far larger than its neighbours.
struct Wall {
    bool bid = false;
    double price = 0;
    double amount = 0;
    double times = 0;    ///< of the side's median level
    double distance = 0; ///< bps from the mid
};
/// Levels at least `times` the median of their side, the largest `most` per side. Needs ten levels.
QVector<Wall> find_walls(const Book& book, double times = 6.0, int most = 2);

// ── Trade tape ───────────────────────────────────────────────────────────────

/// One print. `buy`: the buyer traded at the market (lifted the ask).
struct Print {
    qint64 ms = 0;
    double price = 0;
    double amount = 0;
    bool buy = false;
};

struct FlowBar {
    qint64 from_ms = 0;
    double buy = 0; ///< base units bought at the market
    double sell = 0;
    double last = 0; ///< last price of the bar
    int prints = 0;
    double delta() const { return buy - sell; }
};
/// Prints (any order) in buckets of `bucket_ms` aligned to the clock; empty buckets in between are
/// there with their last price carried on, so a chart's time axis is even.
QVector<FlowBar> flow_bars(const QVector<Print>& prints, qint64 bucket_ms);

struct FlowSummary {
    int prints = 0;
    double buy = 0;
    double sell = 0;
    double vwap = kNoMicro;
    double first = kNoMicro; ///< first and last price
    double last = kNoMicro;
    qint64 span_ms = 0;
    /// Prints at or above `large_from` (the 95th percentile of the sizes; needs 40 prints).
    double large_from = kNoMicro;
    double large_buy = 0;
    double large_sell = 0;
    double delta() const { return buy - sell; }
    /// Bought at the market / all volume, 0..1.
    double buy_share() const { return buy + sell > 0 ? buy / (buy + sell) : kNoMicro; }
    /// Buyers pushed but the price fell, or the other way round: the push was absorbed.
    /// Only said when one side has at least 55 % of 40 or more prints.
    bool absorbed() const;
};
FlowSummary flow_summary(const QVector<Print>& prints);

// ── Volume by price ──────────────────────────────────────────────────────────

struct ProfileBar {
    double open = 0;
    double high = 0;
    double low = 0;
    double close = 0;
    double volume = 0;
};
struct ProfileBin {
    double low = 0;
    double high = 0;
    double up = 0; ///< volume of bars that closed at or above their open
    double down = 0;
    double volume() const { return up + down; }
    double mid() const { return (low + high) / 2; }
};
struct VolumeProfile {
    QVector<ProfileBin> bins; ///< ascending prices; empty = not enough data
    int busiest = -1;         ///< bin with the most volume ("point of control")
    int value_first = -1;     ///< bins around it that hold `value_share` of the volume ("value area")
    int value_last = -1;
    double total = 0;
    double busiest_price() const { return busiest >= 0 ? bins.at(busiest).mid() : kNoMicro; }
    double value_low() const { return value_first >= 0 ? bins.at(value_first).low : kNoMicro; }
    double value_high() const { return value_last >= 0 ? bins.at(value_last).high : kNoMicro; }
};
/// A bar's volume is spread evenly over the prices between its low and high: what was traded where
/// inside a bar is not known, so short bars give a sharper picture than long ones. Needs ten bars
/// with volume.
VolumeProfile volume_profile(const QVector<ProfileBar>& bars, int bins = 48, double value_share = 0.70);

} // namespace fincept::services::analytics::micro
