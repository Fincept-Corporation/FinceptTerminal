#pragma once
// QuoteTime — one unit for BrokerQuote::timestamp: epoch MILLISECONDS.
//
// Adapters stamp a quote with whatever their broker sends: epoch seconds (most
// REST calls), milliseconds (sockets), nothing at all, or a local wall clock read
// as UTC. The candle aggregator, the algo runners and the paper matcher read the
// field as milliseconds, so a seconds value put a tick into January 1970.
// AccountDataStream passes every quote through here once, before anyone sees it.
//
// Header-only and Qt Core only: tests/tst_broker_listing.cpp covers it.

#include <QtGlobal>

namespace fincept::trading {

/// `raw` in epoch ms, whatever unit it came in (s / ms / µs / ns). A missing stamp,
/// one before the year 2000, or one more than two minutes ahead of `now_ms` (a local
/// time read as UTC: +5:30 h for an Indian feed) is not a time: `now_ms` is returned.
/// An OLD stamp is kept — a last trade from this morning, or Friday, is real.
inline qint64 normalize_quote_timestamp_ms(qint64 raw, qint64 now_ms) {
    constexpr qint64 kSecondsBelow = 100'000'000'000LL;        // 1e11 s is the year 5138
    constexpr qint64 kMillisBelow = 100'000'000'000'000LL;     // 1e14
    constexpr qint64 kMicrosBelow = 100'000'000'000'000'000LL; // 1e17
    constexpr qint64 kYear2000Ms = 946'684'800'000LL;
    constexpr qint64 kClockSkewMs = 120'000;

    if (raw <= 0)
        return now_ms;
    qint64 ms = raw;
    if (raw < kSecondsBelow)
        ms = raw * 1000;
    else if (raw >= kMicrosBelow)
        ms = raw / 1'000'000;
    else if (raw >= kMillisBelow)
        ms = raw / 1000;
    if (ms < kYear2000Ms || ms > now_ms + kClockSkewMs)
        return now_ms;
    return ms;
}

} // namespace fincept::trading
