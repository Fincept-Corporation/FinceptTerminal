#pragma once
// TicketMoney — what an order on a prediction market costs or brings, with the exchange's fee.
// Qt Core only.

#include "services/prediction/PredictionTypes.h"

#include <QJsonObject>
#include <QLatin1String>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::prediction {

/// Kalshi's fee from the `fee_type` and `fee_multiplier` of a series, or of the event where that has its own.
/// "flat" fees follow a table that the API does not give: not known.
inline TradingFee kalshi_trading_fee(const QString& type, const QJsonValue& multiplier) {
    // docs.kalshi.com, Fee Rounding: one contract at 0.055 has the model fee 0.00363825, 0.07 of p (1 - p).
    constexpr double kBaseRate = 0.07;
    TradingFee fee;
    if (!multiplier.isDouble() || !type.startsWith(QLatin1String("quadratic")))
        return fee;
    double maker = 0.0; // of the taker's fee
    if (type == QLatin1String("quadratic_with_maker_fees"))
        maker = 0.25;
    else if (type == QLatin1String("quadratic_with_combo_maker_fees"))
        maker = 0.5;
    else if (type != QLatin1String("quadratic"))
        return fee;
    fee.known = true;
    fee.rate = kBaseRate * multiplier.toDouble();
    fee.maker_rate = maker * fee.rate;
    return fee;
}

/// Polymarket's fee from the `feesEnabled` and `feeSchedule` of a market.
inline TradingFee polymarket_trading_fee(const QJsonObject& market) {
    TradingFee fee;
    const QJsonValue enabled = market.value(QLatin1String("feesEnabled"));
    if (!enabled.isBool())
        return fee;
    const QJsonObject schedule = market.value(QLatin1String("feeSchedule")).toObject();
    if (enabled.toBool() && !schedule.value(QLatin1String("rate")).isDouble())
        return fee;
    fee.known = true;
    if (!enabled.toBool())
        return fee;
    fee.rate = schedule.value(QLatin1String("rate")).toDouble();
    fee.exponent = schedule.value(QLatin1String("exponent")).toDouble(1.0);
    fee.maker_rate = schedule.value(QLatin1String("takerOnly")).toBool(true) ? 0.0 : fee.rate;
    return fee;
}

/// An order that fills completely at its limit price. That is its worst case, fee included: a better price
/// costs a buyer less in total and brings a seller more.
struct TicketMoney {
    double closes = 0.0;   ///< of a sale: what comes out of the position held
    double opens = 0.0;    ///< of a sale: the rest. It buys the other outcome, at 1 - price
    double pays = 0.0;     ///< without the fee
    double receives = 0.0; ///< without the fee
    double fee = std::numeric_limits<double>::quiet_NaN();         ///< taken from the book at once; NaN = not known
    double resting_fee = std::numeric_limits<double>::quiet_NaN(); ///< if it rests on the book first
};

/// `one_book`: the exchange keeps one book for both outcomes (Kalshi), so a sale beyond the position held
/// does not fail but buys the other outcome. `held` < 0: not known; the sale is then taken as covered.
inline TicketMoney ticket_money(bool buy, double price, double size, bool one_book, double held,
                                const TradingFee& fee) {
    TicketMoney m;
    if (buy) {
        m.pays = price * size;
    } else {
        m.closes = one_book && held >= 0.0 ? std::min(size, held) : size;
        m.opens = size - m.closes;
        m.receives = m.closes * price;
        m.pays = m.opens * (1.0 - price);
    }
    if (fee.known) {
        const double base = size * std::pow(price * (1.0 - price), fee.exponent);
        m.fee = fee.rate * base;
        m.resting_fee = fee.maker_rate * base;
    }
    return m;
}

} // namespace fincept::services::prediction
