#pragma once
// EquityExchangeChain — an option chain of an exchange outside the US as the OPTIONS tab shows
// one: a single expiry, a band of strikes around the money. Qt Core only (tst_exchange_options).

#include "services/fincept_data/FinceptDataModels.h"
#include "services/options/DerivMarketData.h"

#include <algorithm>
#include <cmath>

namespace fincept::screens {

/// Expiry `expiration` (the nearest one when empty or not listed), `strikes` below and above the money.
inline services::fincept_data::OptionChain exchange_chain_view(const services::options::market::FreeChain& c,
                                                               const QString& expiration, int strikes) {
    namespace mk = services::options::market;
    services::fincept_data::OptionChain out;
    out.symbol = out.resolved_symbol = out.underlying.symbol = c.symbol;
    out.underlying.price = c.spot;
    out.underlying.prev_close = c.prev_close;
    out.underlying.change = c.change;
    out.underlying.change_pct = c.change_pct;
    out.greeks_available = true;
    if (c.expiries.isEmpty())
        return out;
    int at = 0;
    for (int e = 0; e < c.expiries.size(); ++e) {
        out.expirations.append(c.expiries[e].date.toString(Qt::ISODate));
        if (out.expirations.last() == expiration)
            at = e;
    }
    const mk::FreeExpiry& x = c.expiries[at];
    out.expiration = out.expirations.at(at);
    const QVector<double> all = mk::strikes(c, at);
    const double money = std::isfinite(c.spot) ? c.spot : x.forward;
    int atm = 0;
    for (int i = 1; i < all.size(); ++i)
        if (std::fabs(all[i] - money) < std::fabs(all[atm] - money))
            atm = i;
    const double lo = all[std::max(0, atm - strikes)];
    const double hi = all[std::min(static_cast<int>(all.size()) - 1, atm + strikes)];
    for (int i = x.begin; i < x.end; ++i) {
        const mk::FreeOptionQuote& q = c.quotes[i];
        if (q.strike < lo || q.strike > hi)
            continue;
        services::fincept_data::OptionContract k;
        k.contract = QStringLiteral("%1 %2 %3 %4")
                         .arg(c.symbol, out.expiration, QString::number(q.strike, 'g', 10),
                              q.is_call ? QStringLiteral("C") : QStringLiteral("P"));
        k.expiration = out.expiration;
        k.is_call = q.is_call;
        k.strike = q.strike;
        k.bid = q.bid;
        k.ask = q.ask;
        k.mid = q.mid;
        // The column says SETTLE then: a trade of a morning beside the day's settlement misleads.
        k.last = c.basis == mk::PriceBasis::Settlement ? q.settle : q.last;
        k.volume = static_cast<double>(q.volume);
        k.open_interest = static_cast<double>(q.open_interest);
        k.iv = std::isfinite(q.iv) ? q.iv : q.feed_iv;
        k.delta = q.delta;
        k.gamma = q.gamma;
        k.theta = q.theta;
        k.vega = q.vega;
        k.dte = x.days;
        out.contracts.append(k);
    }
    return out;
}

} // namespace fincept::screens
