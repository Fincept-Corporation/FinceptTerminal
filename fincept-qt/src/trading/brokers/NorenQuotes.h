#pragma once
// NorenQuotes — the GetQuotes answer of the Noren API, which Shoonya and Flattrade share: one
// instrument, every number as text, the five best bids and asks in numbered fields.
// Qt Core only; covered by tests/tst_broker_shoonya.cpp.

#include "trading/TradingTypes.h"

#include <QDateTime>
#include <QJsonObject>
#include <QTimeZone>

#include <algorithm>
#include <iterator>

namespace fincept::trading {

inline MarketDepth noren_depth(const QJsonObject& o) {
    const auto side = [&o](const char* price, const char* size, const char* orders) {
        QVector<DepthLevel> levels;
        for (int i = 1; i <= 5; ++i) {
            const auto field = [&o, i](const char* name) {
                return o.value(QLatin1String(name) + QString::number(i)).toString().toDouble();
            };
            if (const double p = field(price); p > 0)
                levels.append({p, static_cast<int>(field(size)), static_cast<int>(field(orders))});
        }
        return levels;
    };
    MarketDepth depth;
    depth.bids = side("bp", "bq", "bo");
    depth.asks = side("sp", "sq", "so");
    depth.ltp = o.value("lp").toString().toDouble();
    depth.volume = o.value("v").toString().toDouble();
    depth.oi = o.value("oi").toString().toDouble();
    return depth;
}

inline BrokerQuote noren_quote(const QJsonObject& o) {
    const auto number = [&o](const char* name) { return o.value(QLatin1String(name)).toString().toDouble(); };
    BrokerQuote q;
    q.ltp = number("lp");
    q.open = number("o");
    q.high = number("h");
    q.low = number("l");
    q.close = number("c"); // of the previous session
    q.volume = number("v");
    q.oi = static_cast<qint64>(number("oi"));
    q.bid = number("bp1");
    q.bid_size = number("bq1");
    q.ask = number("sp1");
    q.ask_size = number("sq1");
    // Last trade: date "28-12-2026" and time "15:29:59", in India. An index has no trades, but the
    // second its value is of.
    const QDateTime traded(QDate::fromString(o.value("ltd").toString(), QStringLiteral("dd-MM-yyyy")),
                           QTime::fromString(o.value("ltt").toString(), QStringLiteral("HH:mm:ss")),
                           QTimeZone::fromSecondsAheadOfUtc(5 * 3600 + 30 * 60));
    q.timestamp = traded.isValid() ? traded.toMSecsSinceEpoch() : static_cast<int64_t>(number("lut")) * 1000;
    return q;
}

/// Has the login expired? The API says so in words ("Session Expired :  Invalid Session Key").
/// "Invalid" alone is not it, since every refused order says "Invalid Input : …", nor is "token",
/// its word for an instrument's number, nor "session", which a market has as well.
inline bool noren_session_expired(const QString& emsg) {
    static const char* const kSigns[] = {"session expired", "invalid session", "session key", "not logged in",
                                         "access token"};
    return std::any_of(std::begin(kSigns), std::end(kSigns),
                       [&emsg](const char* sign) { return emsg.contains(QLatin1String(sign), Qt::CaseInsensitive); });
}

} // namespace fincept::trading
