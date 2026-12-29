#pragma once
// KiteFeedFrames — the binary messages of Zerodha's Kite ticker (wss://ws.kite.trade).
//
// [u16 number of packets] and per packet [u16 length][packet], big-endian. A packet's length
// says what it is: 8 last price, 28/32 index, 44 quote, 184 full. No I/O and Qt Core only;
// covered by tests/tst_broker_feeds.cpp.

#include "trading/TradingTypes.h"

#include <QByteArray>
#include <QVector>
#include <QtEndian>

#include <optional>

namespace fincept::trading {

struct KiteTick {
    quint32 token = 0;
    BrokerQuote quote;                ///< without symbol and exchange
    std::optional<MarketDepth> depth; ///< full packets only
};

/// Prices are whole numbers of a unit that depends on the segment, the token's last byte.
inline double kite_price_unit(quint32 token) {
    switch (token & 0xff) {
        case 3: // CDS
            return 1e7;
        case 6:  // BCD
        case 12: // NCO
            return 1e4;
        default:
            return 100.0;
    }
}

inline std::optional<KiteTick> kite_tick(const char* packet, int length) {
    if (length != 8 && length != 28 && length != 32 && length != 44 && length != 184)
        return std::nullopt;
    const auto number = [packet](int at) { return qFromBigEndian<quint32>(packet + at); };
    KiteTick tick;
    tick.token = number(0);
    const double unit = kite_price_unit(tick.token);
    const auto price = [packet, unit](int at) { return qFromBigEndian<qint32>(packet + at) / unit; };

    BrokerQuote& q = tick.quote;
    q.ltp = price(4);
    if (length == 28 || length == 32) { // an index: high before open
        q.high = price(8);
        q.low = price(12);
        q.open = price(16);
        q.close = price(20);
        if (length == 32)
            q.timestamp = static_cast<qint64>(number(28)) * 1000;
    }
    if (length >= 44) { // 8 last quantity, 12 average, 20/24 total bid and ask quantity
        q.volume = number(16);
        q.open = price(28);
        q.high = price(32);
        q.low = price(36);
        q.close = price(40);
    }
    if (length == 184) { // 52/56 the day's open-interest range
        const quint32 last_trade = number(44);
        q.timestamp = static_cast<qint64>(last_trade > 0 ? last_trade : number(60)) * 1000;
        q.oi = number(48);
        MarketDepth depth;
        for (int i = 0; i < 10; ++i) { // five bids, then five asks
            const int at = 64 + 12 * i;
            const DepthLevel level{price(at + 4), static_cast<int>(number(at)),
                                   qFromBigEndian<quint16>(packet + at + 8)};
            if (level.price > 0.0)
                (i < 5 ? depth.bids : depth.asks).append(level);
        }
        if (!depth.bids.isEmpty()) {
            q.bid = depth.bids.first().price;
            q.bid_size = depth.bids.first().quantity;
        }
        if (!depth.asks.isEmpty()) {
            q.ask = depth.asks.first().price;
            q.ask_size = depth.asks.first().quantity;
        }
        tick.depth = depth;
    }
    if (q.close > 0.0) {
        q.change = q.ltp - q.close;
        q.change_pct = q.change / q.close * 100.0;
    }
    return tick;
}

/// The ticks of one message. A heartbeat (one byte) has none.
inline QVector<KiteTick> kite_ticks(const QByteArray& message) {
    QVector<KiteTick> out;
    if (message.size() < 2)
        return out;
    const char* const data = message.constData();
    qsizetype at = 2;
    for (int left = qFromBigEndian<quint16>(data); left > 0 && at + 2 <= message.size(); --left) {
        const int length = qFromBigEndian<quint16>(data + at);
        at += 2;
        if (at + length > message.size())
            break;
        if (const auto tick = kite_tick(data + at, length))
            out.append(*tick);
        at += length;
    }
    return out;
}

} // namespace fincept::trading
