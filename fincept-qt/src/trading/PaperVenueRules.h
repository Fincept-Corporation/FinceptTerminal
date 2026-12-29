#pragma once
// The rules of the exchange, for the built-in paper account: board lots, price steps, the day's price
// limits, when bought shares can be sold, short sales, and the taxes and fees of a trade
// (core/market/VenueRules.h). An exchange or a share whose rule is not known passes; India and the US
// are unknown there, so their paper orders stay as they were.
//
// Safe from any thread. Tests: tst_paper_venue_rules.

#include "core/market/VenueRules.h"
#include "trading/TradingTypes.h"

#include <QDateTime>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

namespace fincept::trading::paper_venue {

/// Where a share's own lot, price step and tax come from (ExchangeListings, set by main.cpp).
/// Without it only the symbol is known.
using ListingSource = std::function<core::market::Listing(const QString& symbol, const QString& exchange)>;
void set_listing_source(ListingSource source);
core::market::Listing listing_of(const QString& symbol, const QString& exchange);

struct OrderToCheck {
    QString symbol;
    QString exchange;
    bool buy = true;
    double quantity = 0;
    std::optional<double> limit;
    std::optional<double> stop;
    double last_price = 0; ///< newest price known, 0 = none
    double held = 0;       ///< shares of it in the account
    double sellable = 0;   ///< how many of them may be sold now (sellable_now)
    bool intraday = false; ///< squared off at the close
    bool closing = false;  ///< reduce-only
};
/// Why the exchange would not take the order, in the user's language; empty when it would.
QString refusal(const OrderToCheck& order, const QDateTime& now_utc);

/// Why `price` is outside today's limits; empty when it is inside, or when no certain limit is known.
/// `reference`: the previous close; `low` / `high`: what it traded at today.
QString limit_refusal(const QString& symbol, const QString& exchange, double price, double reference, double low,
                      double high, const QDateTime& now_utc);

/// Shares of `held` that may be sold at `now_utc`: the rest was bought too recently (mainland China,
/// Vietnam). `trades`: the account's, any order, any symbol.
double sellable_now(const QString& symbol, const QString& exchange, double held, const QVector<PtTrade>& trades,
                    const QDateTime& now_utc);

struct Fill {
    QString symbol;
    QString exchange;
    bool buy = true;
    double quantity = 0;
    double price = 0;      ///< as quoted (pence in London)
    double commission = 0; ///< the simulated broker's, in the main unit of the price's currency
    bool resting = false;  ///< waited in the book before it was filled
};
/// Taxes and fees of the exchange and the state, in the main unit of the price's currency (pounds);
/// nothing when they are not known. `trades`: as above, to find shares bought and sold on one day.
std::optional<core::market::VenueCosts> costs(const Fill& fill, const QVector<PtTrade>& trades,
                                              const QDateTime& at_utc);

} // namespace fincept::trading::paper_venue
