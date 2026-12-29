// src/services/equity/StreamQuote.h
//
// A connected broker's live price as a research quote.
#pragma once

#include "services/equity/EquityResearchModels.h"
#include "trading/TradingTypes.h"

#include <limits>

namespace fincept::services::equity {

/// `bq` as a quote of `symbol` (the research symbol, "RELIANCE.NS"). `last` is the quote on
/// screen: its previous close stands in, within the same Indian trading day, when the broker does
/// not send one. Without either the change is unknown (NaN), which is not "unchanged".
inline QuoteData quote_from_broker(const QString& symbol, const trading::BrokerQuote& bq, const QuoteData& last,
                                   qint64 now) {
    QuoteData q;
    q.symbol = symbol;
    q.price = bq.ltp;
    q.open = bq.open;
    q.high = bq.high;
    q.low = bq.low;
    q.volume = bq.volume;
    q.exchange = bq.exchange;
    q.timestamp = now;
    q.market_time = bq.timestamp > 0 ? static_cast<qint64>(bq.timestamp / 1000) : 0;
    const auto india_day = [](qint64 secs) { return (secs + 19800) / 86400; };
    if (bq.close > 0.0)
        q.prev_close = bq.close;
    else if (last.symbol == symbol && last.prev_close > 0.0 && last.market_time > 0 && q.market_time > 0 &&
             india_day(last.market_time) == india_day(q.market_time))
        q.prev_close = last.prev_close;
    if (q.prev_close > 0.0) {
        q.change = q.price - q.prev_close;
        q.change_pct = q.change / q.prev_close * 100.0;
    } else {
        q.change = q.change_pct = std::numeric_limits<double>::quiet_NaN();
    }
    return q;
}

} // namespace fincept::services::equity
