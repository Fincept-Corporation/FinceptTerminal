#pragma once
// AngelFeedFrames — the binary messages of Angel One's SmartStream 2.0, one tick each,
// little-endian. No I/O and Qt Core only; covered by tests/tst_broker_feeds.cpp.
//
//   0 mode (1 last price, 2 quote, 3 snap quote)   1 exchange type   2–26 token, text
//   27 sequence   35 exchange time (ms)   43 last price
//   from mode 2:  51 last quantity   59 average   67 volume   75/83 total bid and ask quantity
//                 91 open   99 high   107 low   115 previous close
//   mode 3:       123 last trade time (s)   131 open interest   139 its change in % (double)
//                 147 ten order-book levels of 20 bytes   347/355 circuits   363/371 52 weeks

#include "trading/TradingTypes.h"

#include <QByteArray>
#include <QString>
#include <QtEndian>

#include <cmath>
#include <optional>

namespace fincept::trading {

struct AngelTick {
    QString feed_key;                 ///< "2|35001": exchange type and token
    BrokerQuote quote;                ///< without symbol and exchange
    std::optional<MarketDepth> depth; ///< snap quotes only
};

/// Angel One's exchange type of a listing's exchange; 0 when it has no feed for it.
inline int angel_exchange_type(const QString& exchange) {
    static const QHash<QString, int> kTypes{
        {QStringLiteral("NSE"), 1},  {QStringLiteral("NSE_INDEX"), 1}, {QStringLiteral("NFO"), 2},
        {QStringLiteral("BSE"), 3},  {QStringLiteral("BSE_INDEX"), 3}, {QStringLiteral("BFO"), 4},
        {QStringLiteral("MCX"), 5},  {QStringLiteral("MCX_INDEX"), 5}, {QStringLiteral("NCDEX"), 7},
        {QStringLiteral("CDS"), 13}, {QStringLiteral("BCD"), 13}};
    return kTypes.value(exchange, 0);
}

inline std::optional<AngelTick> angel_tick(const QByteArray& message) {
    if (message.size() < 51)
        return std::nullopt;
    const char* const data = message.constData();
    const auto number = [data](int at) { return qFromLittleEndian<qint64>(data + at); };
    const int exchange = static_cast<uchar>(data[1]);
    const double unit = exchange == 13 ? 1e7 : 100.0; // currencies: ten-millionths of a rupee
    const auto price = [&number, unit](int at) { return static_cast<double>(number(at)) / unit; };

    AngelTick tick;
    const QByteArray token = message.mid(2, 25);
    const qsizetype end = token.indexOf('\0');
    tick.feed_key =
        QString::number(exchange) + QLatin1Char('|') + QString::fromLatin1(end < 0 ? token : token.left(end));

    BrokerQuote& q = tick.quote;
    q.timestamp = number(35);
    q.ltp = price(43);
    if (message.size() >= 123) {
        q.volume = static_cast<double>(number(67));
        q.open = price(91);
        q.high = price(99);
        q.low = price(107);
        q.close = price(115);
    }
    if (message.size() >= 347) {
        if (number(123) > 0)
            q.timestamp = number(123) * 1000;
        q.oi = number(131);
        const double oi_change = qFromLittleEndian<double>(data + 139);
        if (std::isfinite(oi_change) && std::abs(oi_change) < 1e6)
            q.oi_change_pct = oi_change;
        MarketDepth depth;
        for (int at = 147; at < 347; at += 20) {
            const DepthLevel level{price(at + 10), static_cast<int>(number(at + 2)),
                                   qFromLittleEndian<quint16>(data + at + 18)};
            if (level.price > 0.0) // the flag in front: 1 bid, 0 ask
                (qFromLittleEndian<quint16>(data + at) != 0 ? depth.bids : depth.asks).append(level);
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

} // namespace fincept::trading
