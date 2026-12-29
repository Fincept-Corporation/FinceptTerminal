// src/algo_engine/PaperFillRules.h
#pragma once
// When a simulated order of a deployment may fill, and how long it waits.
//
// An order fills on the next price, as the backtest fills at the next bar's open. "Next price"
// needs care outside the regular session: brokers repeat the last price all night, and a public
// feed that runs 15 minutes late still shows yesterday's close when the bell rings. An order
// that is decided on the last bar of the day used to fill at once on such a price.
//
// Pure rules, header-only: tests/tst_algo_order_sizing.cpp.

#include <algorithm>
#include <cstdint>

namespace fincept::algo::paper_fill {

/// The session an order waits for. Times in epoch milliseconds.
struct Session {
    bool open = true;    ///< the exchange is in its regular session now
    int64_t open_ms = 0; ///< since when; 0 = not known, or a market that never closes
};

/// May an order placed at `placed_ms` fill on a price printed at `quote_ms` that arrives now?
inline bool may_fill(const Session& session, int64_t placed_ms, int64_t quote_ms, int64_t now_ms) {
    if (!session.open)
        return false; // at the next open, like an order at a broker
    if (session.open_ms > 0 && quote_ms < session.open_ms)
        return false; // the last price of an earlier session
    // Not the very price it was decided on.
    return quote_ms > placed_ms || now_ms > placed_ms;
}

/// How long the order could have filled so far: the hours the exchange is closed do not count.
inline int64_t waited_ms(const Session& session, int64_t placed_ms, int64_t now_ms) {
    if (!session.open)
        return 0;
    return std::max<int64_t>(0, now_ms - std::max(placed_ms, session.open_ms));
}

} // namespace fincept::algo::paper_fill
