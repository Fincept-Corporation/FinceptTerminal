// src/services/equity/LiveQuoteOverlay.h
//
// A company profile with a newer quote laid over it. The profile is kept for an hour, the
// quote is asked for every 30 seconds: side by side they contradict each other after a move,
// so everything in the profile that is made of the price moves with it.
#pragma once

#include "services/equity/EquityResearchModels.h"

#include <algorithm>

namespace fincept::services::equity {

/// `q` is a price of the same symbol from before the one in `shown`. A broker's stream is ahead
/// of the polled source, which may be a quarter of an hour behind: who hears both must not jump
/// back and forth between them.
inline bool is_older_quote(const QuoteData& q, const QuoteData& shown) {
    return q.symbol == shown.symbol && q.market_time > 0 && shown.market_time > q.market_time;
}

/// `info` at the price of `q`. Unchanged when `q` is for another symbol, has no price or is
/// older than the profile's own price.
///
/// The company's size and multiples move in proportion to the price; enterprise value moves
/// by the change of the market cap (debt and cash stay as they are). A price more than about a
/// third away from the last one seen is more likely a split (3-for-2 = 0.67, 2-for-1 = 0.5) or
/// another unit than a move, and then every price and per-share figure of the profile may be on
/// the old basis: they are dropped (0 = not known) until the next profile instead of being
/// scaled. A profile without a price of its own only takes the quote's.
inline StockInfo with_live_quote(StockInfo info, const QuoteData& q) {
    if (q.symbol != info.symbol || !(q.price > 0.0))
        return info;
    if (q.market_time > 0 && info.price_time > q.market_time)
        return info;
    const double profile_price = info.current_price;
    info.current_price = q.price;
    info.price_time = q.market_time;
    if (info.week52_high > 0.0)
        info.week52_high = std::max({info.week52_high, q.price, q.high});
    if (info.week52_low > 0.0)
        info.week52_low = std::min(info.week52_low, q.low > 0.0 ? std::min(q.low, q.price) : q.price);
    if (!(profile_price > 0.0) || profile_price == q.price)
        return info;
    const double k = q.price / profile_price;
    if (k < 0.7 || k > 1.4) {
        for (double* v : {&info.market_cap, &info.shares_outstanding, &info.enterprise_value, &info.pe_ratio,
                          &info.forward_pe, &info.peg_ratio, &info.price_to_book, &info.book_value, &info.ev_to_revenue,
                          &info.ev_to_ebitda, &info.dividend_yield, &info.week52_high, &info.week52_low,
                          &info.target_high, &info.target_low, &info.target_mean})
            *v = 0.0;
        return info;
    }
    const double old_cap = info.market_cap, old_ev = info.enterprise_value;
    for (double* v : {&info.market_cap, &info.pe_ratio, &info.forward_pe, &info.peg_ratio, &info.price_to_book})
        *v *= k;
    info.dividend_yield /= k;
    if (old_ev != 0.0 && old_cap > 0.0) {
        info.enterprise_value = old_ev + (info.market_cap - old_cap);
        info.ev_to_revenue *= info.enterprise_value / old_ev;
        info.ev_to_ebitda *= info.enterprise_value / old_ev;
    }
    return info;
}

} // namespace fincept::services::equity
