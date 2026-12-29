#pragma once
// VenueRules — which orders a stock exchange takes, and what a trade on it costs.
//
//   Listing bbca;
//   bbca.symbol = "BBCA.JK";
//   quantity_fits(bbca, true, 150)      -> Refused   Jakarta takes multiples of 100
//   price_fits(bbca, 8012, today)       -> Refused   steps of 25 from 5,000 rupiah on
//   day_limits(bbca, 8000, today)       -> 7,450 .. 9,600
//   trade_costs(bbca, sale)->total()    -> levies and tax, without the broker's commission
//
// Shares and exchange-traded funds in mainland China, Indonesia, Brazil, the UK, Hong Kong, Canada,
// Germany, France, Italy, Spain, Korea, Turkey, Taiwan, Vietnam, Australia, Singapore, Malaysia and
// Russia. Everywhere else the answer is "unknown", the US and India included: their rules are in
// src/trading (OrderValidator, charges/TradeCharges).
//
// "Unknown" is never a reason to refuse an order. A Hong Kong or Moscow lot differs from share to
// share, a European price step depends on how often the share trades: pass Listing::lot and
// Listing::price_step where a broker's or the exchange's own list has them.
//
// The figures, their sources and the day they were checked are in docs/COUNTRY_COVERAGE.md, "Trading
// rules". No texts and no logging in here; safe to call from any thread. Tests: tst_venue_rules.

#include <QDate>
#include <QDateTime>
#include <QString>

#include <optional>

namespace fincept::core::market {

/// The share or fund an order is for, as far as the caller knows it.
struct Listing {
    enum class Kind : quint8 {
        Unknown,
        Share,
        Fund, ///< traded on the exchange like a share (ETF)
    };
    QString symbol;            ///< "BBCA.JK", or a bare "BBCA" with `exchange`
    QString exchange;          ///< as venue_by_code() reads it; a suffix in `symbol` wins
    Kind kind = Kind::Unknown; ///< read from the code where that is possible (China, Taiwan)

    // The share's own figures, from a broker's instrument list or the exchange's; 0 / empty = not
    // known to the caller.
    double lot = 0;
    double price_step = 0;
    std::optional<bool> taxed; ///< whether trades in this company are taxed, where not all are
                               ///< (London, Paris, Milan, Madrid, Hong Kong)
};

enum class OrderFit : quint8 {
    Unknown, ///< the rule, or the share's own figure, is not known here
    Fits,
    OddLot,  ///< taken, but all or a part of it trades apart from the main order book
    Refused, ///< the exchange does not take it
};

// ── Size ─────────────────────────────────────────────────────────────────────

/// Orders in the main order book are at least `minimum` and go up in steps of `step`.
struct BoardLot {
    double minimum = 1;
    double step = 1;
};
/// `last_price` decides in Canada (100 shares from one dollar on, 500 or 1,000 below).
std::optional<BoardLot> board_lot(const Listing& listing, double last_price = 0);

/// `held`: shares of it in the account. An odd rest can be sold where it cannot be bought (China),
/// and a first purchase in Australia must be worth 500 dollars (needs `last_price`).
OrderFit quantity_fits(const Listing& listing, bool buy, double quantity, double held = 0, double last_price = 0);

// ── Price ────────────────────────────────────────────────────────────────────

/// Smallest difference between two prices at `price`.
std::optional<double> price_step(const Listing& listing, double price, const QDate& day);
OrderFit price_fits(const Listing& listing, double price, const QDate& day);

struct DayLimits {
    enum class State : quint8 {
        Unknown,
        None,  ///< no cap on a day's move. Auctions and halts after a jump are not covered here
        Known, ///< orders below `low` or above `high` are refused all day
    };
    State state = State::Unknown;
    double low = 0;
    double high = 0;
    /// False: the usual cap, but this share may be on a board, or be a kind of fund, with another
    /// one. Say so; do not refuse an order for it.
    bool certain = true;
};
/// `reference`: the previous close (UPCoM: the previous day's average price). `seen_low` and
/// `seen_high`: what it traded at today. Beyond the cap they prove that it does not apply (a new
/// listing's first days): the answer is then Unknown.
DayLimits day_limits(const Listing& listing, double reference, const QDate& day, double seen_low = 0,
                     double seen_high = 0);

// ── Selling and settlement ───────────────────────────────────────────────────

/// From when shares bought at `bought_utc` can be sold: at once in most places, on the next trading
/// day in mainland China, in the afternoon two trading days later in Vietnam.
std::optional<QDateTime> sellable_from(const Listing& listing, const QDateTime& bought_utc);

enum class ShortSale : quint8 {
    Unknown,
    Borrowed, ///< with borrowed shares or a margin account; a plain cash account cannot
    Refused,  ///< not open to private investors
};
ShortSale short_sale(const Listing& listing);

/// Trading days between the trade and the exchange of money and shares.
std::optional<int> settlement_days(const Listing& listing, const QDate& trade_day);
std::optional<QDate> settlement_date(const Listing& listing, const QDate& trade_day);

// ── Costs ────────────────────────────────────────────────────────────────────

struct VenueTrade {
    bool buy = true;
    double quantity = 0;
    double price = 0;      ///< as quoted: pence for a London share
    QDate day;             ///< on the exchange's calendar
    double same_day = 0;   ///< how many of them are both bought and sold on that day
    double commission = 0; ///< the broker's, in pounds rather than pence: some countries tax it
    bool resting = false;  ///< waited in the order book before it was filled: free in Moscow
};

/// What a client pays by law or by the exchange's tariff, in the main unit of the currency (pounds).
/// Fees the broker pays out of its commission are left out.
struct VenueCosts {
    double tax = 0; ///< transaction tax, stamp duty
    double exchange = 0;
    double clearing = 0; ///< clearing house and depository
    double regulator = 0;
    double vat = 0;      ///< on the fees and the commission
    bool certain = true; ///< false: not every company there is taxed, and this one was taken to be

    double total() const { return tax + exchange + clearing + regulator + vat; }
};
/// Nothing when no rate is known for that exchange or day.
std::optional<VenueCosts> trade_costs(const Listing& listing, const VenueTrade& trade);

/// What one large broker of that country lists for an order of `value`, for accounts that simulate
/// one. An example: name the broker next to it.
struct CommissionSample {
    QString broker; ///< empty: the rate most brokers there list
    double amount = 0;
};
std::optional<CommissionSample> sample_commission(const Listing& listing, double value);

/// The day the figures were last compared with their sources.
QDate venue_rules_checked();

} // namespace fincept::core::market
