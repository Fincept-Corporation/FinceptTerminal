#pragma once
// KotakFeedFrames — the messages of Kotak Neo's live prices (format "native_batch"):
// https://github.com/Kotak-Neo/Kotak-Neo/blob/main/docs/market-data-apis/websocket.md
//
// Signing in and asking for prices is JSON text. Prices come as binary messages: packets end to
// end, each with its own length in front, little-endian. A price is a whole number of parts of a
// rupee; how many parts, the answer to the sign-in says for each exchange. No I/O and Qt Core
// only; covered by tests/tst_broker_feeds.cpp.

#include "trading/TradingTypes.h"

#include <QByteArray>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <QtEndian>

#include <algorithm>
#include <limits>
#include <optional>

namespace fincept::trading {

// ── What we send ────────────────────────────────────────────────────────────

/// The first message of a connection. The fields are those of Kotak's own client: it refuses a
/// sign-in that lacks one, whatever is in the version and the date.
inline QString kotak_feed_sign_in(const QString& client_code, const QString& session_id, const QString& token,
                                  qint64 now_ms) {
    const QJsonObject message{
        {"user", client_code},      {"auth", session_id},        {"token", token},
        {"format", "native_batch"}, {"source", "NEOTRADEAPI"},   {"platform", "Web"},
        {"version", "1.2.3"},       {"sdk_version", 2},          {"sdk_date", "2026-08-07T09:41:17.667Z"},
        {"conn_req_time", now_ms},  {"sessionValidation", false}};
    return QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact));
}

/// `event`: "subscribeScrips" (a quote with the best bid and ask), "subscribeDepth" (its order book),
/// "subscribeIndices", and "unsubscribe…" of each. `keys`: "nse_cm|2885", "nse_cm|Nifty 50".
inline QString kotak_feed_request(const QString& event, const QStringList& keys) {
    QJsonObject message{{"event", event}, {"inputtoken", keys.join(QLatin1Char(','))}};
    if (event == QLatin1String("subscribeIndices"))
        message.insert("auction", false); // it wants to be told
    return QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact));
}

/// Of the connection that tells of orders. Kotak's documents want it "NOT JSON"; the server has
/// also been seen to hang up on that and to take the same thing as JSON.
inline QString kotak_orders_sign_in(const QString& token, const QString& session_id, bool as_json) {
    if (!as_json)
        return QStringLiteral("{type:cn,Authorization:%1,Sid:%2,src:WEB}").arg(token, session_id);
    const QJsonObject message{{"type", "cn"}, {"Authorization", token}, {"Sid", session_id}, {"src", "WEB"}};
    return QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact));
}

// ── What comes back ─────────────────────────────────────────────────────────

struct KotakFeedExchange {
    QString name;       ///< "nse_cm"
    double divider = 0; ///< parts of a rupee: 100, of a currency 10,000,000
};

/// The exchanges by the number they have in a packet, from the answer to the sign-in
/// ({"message_code":1117,"exchanges":{"nse_cm":{"divider":100},…}}; it may name the number, too).
inline QHash<int, KotakFeedExchange> kotak_feed_exchanges(const QJsonObject& answer) {
    struct Known {
        const char* name;
        int number;
        double divider; // when the answer leaves it out; 0 = its prices are not read then
    };
    // The document has 100 for any that is left out, and ten million for currencies: which of the
    // two is meant for them cannot be known.
    static constexpr Known kKnown[] = {{"nse_cm", 1, 100}, {"nse_fo", 2, 100}, {"cde_fo", 3, 0},
                                       {"bse_cm", 5, 100}, {"bse_fo", 6, 100}, {"mcx_fo", 9, 100}};
    const QJsonObject given = answer.value("exchanges").toObject();
    QHash<int, KotakFeedExchange> exchanges;
    for (const Known& known : kKnown) {
        const QString name = QString::fromLatin1(known.name);
        const QJsonObject o = given.value(name).toObject();
        const double divider = o.value("divider").toDouble(known.divider);
        if (divider > 0)
            exchanges.insert(o.value("value").toInt(known.number), {name, divider});
    }
    return exchanges;
}

/// The time of a tick in epoch seconds, 0 = not known. Kotak hands on what the exchange sends and
/// does not say what each counts from: NSE's contracts count from 1980 in its list of instruments.
inline qint64 kotak_tick_time(qint64 sent, qint64 now_s) {
    constexpr qint64 kFrom1980 = 315'513'000;
    constexpr qint64 kYear = 366 * 86'400;
    for (const qint64 seconds : {sent, sent + kFrom1980}) {
        if (seconds > now_s - kYear && seconds < now_s + 120)
            return seconds;
    }
    return 0;
}

struct KotakTick {
    QString key;                        ///< as asked for; that of an index has the name Kotak sends
    BrokerQuote quote{};                ///< without symbol and exchange; its time as sent (kotak_tick_time)
    std::optional<MarketDepth> depth{}; ///< from "subscribeDepth" only
};

/// One packet, or nothing: it is no price (the market opens or closes, the closing auction), or of an
/// exchange the sign-in did not name, so that its prices cannot be read.
inline std::optional<KotakTick> kotak_tick(const char* packet, int length,
                                           const QHash<int, KotakFeedExchange>& exchanges) {
    constexpr int kIndexLength = 87;
    constexpr int kQuoteLength = 144; // the rows of the book follow
    constexpr int kRowLength = 16;
    const auto number = [packet](int at) { return qFromLittleEndian<quint32>(packet + at); };
    const auto big = [packet](int at) { return qFromLittleEndian<qint64>(packet + at); };
    const int code = qFromLittleEndian<quint16>(packet + 2);
    const int level = static_cast<uchar>(packet[5]);
    const auto exchange = exchanges.constFind(static_cast<signed char>(packet[4]));
    if (exchange == exchanges.cend())
        return std::nullopt;
    const auto parts = [packet](int at) { return qFromLittleEndian<qint32>(packet + at); };
    const auto price = [&](int at) { return parts(at) / exchange->divider; };

    KotakTick tick;
    BrokerQuote& q = tick.quote;
    if (code == 7207 && length >= kIndexLength) {
        q.open = price(13);
        q.close = price(17);
        q.high = price(21);
        q.low = price(25);
        q.ltp = price(29);
        q.timestamp = big(33);
        const QString name = QString::fromUtf8(packet + 66, static_cast<qsizetype>(qstrnlen(packet + 66, 21)));
        tick.key = exchange->name + QLatin1Char('|') + name.trimmed();
    } else if (code == 7208 && level > 1 && length >= kQuoteLength) { // 1: a short one we never ask for
        q.volume = static_cast<double>(big(29));
        q.timestamp = big(37);
        q.open = price(53);
        q.close = price(57);
        // That may be today's close once the market has shut; the change is since the day before.
        if (const qint64 before = qint64{parts(69)} - parts(115); parts(115) != 0 && before > 0)
            q.close = before / exchange->divider;
        q.high = price(61);
        q.low = price(65);
        q.ltp = price(69);
        q.oi = number(103);
        tick.key = exchange->name + QLatin1Char('|') + QString::number(number(9));
        MarketDepth depth;
        const quint32 bids = level == 4 ? 1 : number(89);
        for (int at = kQuoteLength; at + kRowLength <= length; at += kRowLength) {
            const qint64 quantity = std::clamp<qint64>(big(at), 0, std::numeric_limits<int>::max());
            const DepthLevel row{price(at + 8), static_cast<int>(quantity), parts(at + 12)};
            const bool bid = static_cast<quint32>((at - kQuoteLength) / kRowLength) < bids;
            if (row.price > 0.0)
                (bid ? depth.bids : depth.asks).append(row);
        }
        if (!depth.bids.isEmpty()) {
            q.bid = depth.bids.first().price;
            q.bid_size = depth.bids.first().quantity;
        }
        if (!depth.asks.isEmpty()) {
            q.ask = depth.asks.first().price;
            q.ask_size = depth.asks.first().quantity;
        }
        if (level == 8) {
            depth.ltp = q.ltp;
            depth.volume = q.volume;
            depth.oi = static_cast<double>(q.oi);
            tick.depth = depth;
        }
    } else {
        return std::nullopt;
    }
    if (q.close > 0.0) {
        q.change = q.ltp - q.close;
        q.change_pct = q.change / q.close * 100.0;
    }
    return tick;
}

/// The prices of one binary message; what is cut off at its end is left out.
inline QVector<KotakTick> kotak_ticks(const QByteArray& message, const QHash<int, KotakFeedExchange>& exchanges) {
    constexpr int kHeaderLength = 9;
    QVector<KotakTick> ticks;
    for (qsizetype at = 0; at + kHeaderLength <= message.size();) {
        const char* const packet = message.constData() + at;
        const int length = qFromLittleEndian<quint16>(packet);
        if (length < kHeaderLength || at + length > message.size())
            break;
        if (const auto tick = kotak_tick(packet, length, exchanges))
            ticks.append(*tick);
        at += length;
    }
    return ticks;
}

} // namespace fincept::trading
