#pragma once
// MarketProtection — a market order as the limit order Indian exchanges define it by ("market
// price protection"), for brokers whose API takes no plain market orders: the last price and a
// band beyond it. What finds nobody inside the band stays in the book as a limit order.
//
// Only for a broker whose documentation refuses market orders; its profile says so with
// BrokerProfile::market_orders_as_limit, and the answer to the order with protection_note().
//
// Qt Core only; covered by tests/tst_market_protection.cpp.

#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QCoreApplication>
#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::trading {

struct MarketProtection {
    OrderSide side = OrderSide::Buy;
    // The last price, from a quote known to be of this instrument; for a stop-market order its
    // trigger, since that is where the market will be when the order goes to work.
    double reference = 0.0;
    bool option = false;
    double tick = 0.05;
    // The day's price band, when the broker gave it with the last price; 0 = not known.
    double lower_band = 0.0;
    double upper_band = 0.0;
};

/// For an order in `listing`; `reference` as in the struct.
inline MarketProtection market_protection(const Instrument& listing, OrderSide side, double reference) {
    const bool option = listing.instrument_type == InstrumentType::CE || listing.instrument_type == InstrumentType::PE;
    return {.side = side, .reference = reference, .option = option, .tick = listing.tick_size};
}

/// How far beyond `reference` the order may trade, as a fraction of it: the table brokers
/// publish (Zerodha, "Market protection on the order window").
inline double protection_band(double reference, bool option) {
    if (option)
        return reference < 10.0 ? 0.05 : reference <= 100.0 ? 0.03 : reference <= 500.0 ? 0.02 : 0.01;
    return reference < 100.0 ? 0.02 : reference <= 500.0 ? 0.01 : 0.005;
}

/// The limit the order goes out with: a price on the tick, inside the day's band, and never on
/// the wrong side of the reference. Nothing if there is no price to go by, or if that price is
/// outside the day's band, where the exchange takes no order.
inline std::optional<double> protected_limit(const MarketProtection& order) {
    const double tick = order.tick > 0.0 ? order.tick : 0.05;
    const auto on_tick = [tick](double price, bool up) {
        const double steps = price / tick; // 1e-6: 2005.0000000000002 steps are 2005
        const double whole = up ? std::ceil(steps - 1e-6) : std::floor(steps + 1e-6);
        return std::round(whole * tick * 1e6) / 1e6;
    };
    const double price = order.reference;
    if (!std::isfinite(price) || price <= 0.0)
        return std::nullopt;
    const bool below = order.lower_band > 0.0 && price < order.lower_band - 1e-6;
    const bool above = order.upper_band > 0.0 && price > order.upper_band + 1e-6;
    if (below || above)
        return std::nullopt;

    const double band = protection_band(price, order.option);
    if (order.side == OrderSide::Buy) {
        const double limit = on_tick(price * (1.0 + band), true);
        return order.upper_band > 0.0 ? std::min(limit, on_tick(order.upper_band, false)) : limit;
    }
    // One tick is the lowest price there is.
    const double limit = std::max(on_tick(price * (1.0 - band), false), tick);
    return order.lower_band > 0.0 ? std::max(limit, on_tick(order.lower_band, true)) : limit;
}

/// `price` as brokers want it written: with the decimals of its tick, two at least (a currency's
/// tick of 0.0025 needs four).
inline QString tick_price_text(double price, double tick) {
    int decimals = 2;
    for (double scaled = tick * 100.0; decimals < 6 && std::abs(scaled - std::round(scaled)) > 1e-6; scaled *= 10.0)
        ++decimals;
    return QString::number(price, 'f', decimals);
}

/// OrderPlaceResponse::note of a market order that went out this way; `stop` for a stop-market
/// one, which has become a stop-limit order.
inline QString protection_note(const QString& broker_name, const QString& limit, bool stop) {
    const QString text =
        stop ? QCoreApplication::translate("MarketProtection",
                                           "Sent as a stop-limit order with the limit %1: %2 takes no market orders "
                                           "from an API. Once triggered it may stay open.")
             : QCoreApplication::translate("MarketProtection",
                                           "Sent as a limit order at %1: %2 takes no market orders from an API. It may "
                                           "stay open.");
    return text.arg(limit, broker_name);
}

} // namespace fincept::trading
