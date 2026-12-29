#pragma once
// FyersFeedFrames — the binary messages of Fyers' HSM socket (wss://socket.fyers.in/hsm/v1-5/prod).
//
// Control messages both ways: [u16 body length][type][field count] and per field
// [id][u16 length][value], big-endian. Data messages (type 6): a snapshot names a topic, gives
// it a number and carries all of its values; later ones carry only what changed. A value is an
// int32, a price of the topic's own scale or a plain count.
//
// No I/O and Qt Core only; covered by tests/tst_broker_feeds.cpp.

#include "trading/TradingTypes.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtEndian>

#include <cmath>
#include <limits>

namespace fincept::trading {

// ── Control messages ──────────────────────────────────────────────────────────

enum class FyersMessage : int { SignIn = 1, Ack = 3, Subscribe = 4, Unsubscribe = 5, Data = 6, Mode = 12, Notice = 51 };

template <typename T>
QByteArray fyers_be(T value) {
    const T be = qToBigEndian(value);
    return QByteArray(reinterpret_cast<const char*>(&be), sizeof(be));
}

inline QByteArray fyers_message(FyersMessage type, const QList<QPair<char, QByteArray>>& fields) {
    QByteArray body;
    body += static_cast<char>(type);
    body += static_cast<char>(fields.size());
    for (const auto& [id, value] : fields)
        body += id + fyers_be(static_cast<quint16>(value.size())) + value;
    return fyers_be(static_cast<quint16>(body.size())) + body;
}

inline QByteArray fyers_sign_in(const QString& session_id) {
    return fyers_message(FyersMessage::SignIn, {{'\x01', session_id.toUtf8()},
                                                {'\x02', QByteArrayLiteral("P")},
                                                {'\x03', QByteArray(1, '\x01')},
                                                {'\x04', QByteArrayLiteral("FinceptTerminal")}});
}

inline constexpr char kFyersChannel = 11;

/// All values of every topic ("F"), not only the last price ("L").
inline QByteArray fyers_full_mode() {
    QByteArray m = fyers_message(FyersMessage::Mode,
                                 {{'\x01', fyers_be(quint64(1) << kFyersChannel)}, {'\x02', QByteArrayLiteral("F")}});
    m[0] = m[1] = 0; // the one message Fyers' own client sends without its length
    return m;
}

inline QByteArray fyers_topic_request(const QStringList& topics, bool subscribe) {
    QByteArray names = fyers_be(static_cast<quint16>(topics.size()));
    for (const QString& topic : topics) {
        const QByteArray name = topic.toUtf8();
        names += static_cast<char>(name.size());
        names += name;
    }
    return fyers_message(subscribe ? FyersMessage::Subscribe : FyersMessage::Unsubscribe,
                         {{'\x01', names}, {'\x02', QByteArray(1, kFyersChannel)}});
}

inline QByteArray fyers_ack(quint32 message_number) {
    return fyers_message(FyersMessage::Ack, {{'\x01', fyers_be(message_number)}});
}

/// The values of a control message, by field id. What is cut off is left out.
inline QHash<int, QByteArray> fyers_fields(const QByteArray& message) {
    QHash<int, QByteArray> out;
    if (message.size() < 4)
        return out;
    qsizetype at = 4;
    for (int left = static_cast<uchar>(message.at(3)); left > 0 && at + 3 <= message.size(); --left) {
        const int id = static_cast<uchar>(message.at(at));
        const int size = qFromBigEndian<quint16>(message.constData() + at + 1);
        at += 3;
        if (at + size > message.size())
            break;
        out.insert(id, message.mid(at, size));
        at += size;
    }
    return out;
}

// ── Data ──────────────────────────────────────────────────────────────────────

class FyersFeed {
  public:
    struct Topic {
        QString name;         ///< as subscribed: "sf|nse_cm|2885"
        double scale = 100.0; ///< raw value of one rupee
        QVector<qint32> values;

        bool has(int i) const { return i < values.size() && values.at(i) != kNoValue; }
        double price(int i) const { return has(i) ? values.at(i) / scale : 0.0; }
        /// Volumes pass two billion: the sign bit is part of the number.
        double count(int i) const { return has(i) ? static_cast<double>(static_cast<quint32>(values.at(i))) : 0.0; }
    };
    struct Changes {
        quint32 message_number = 0;
        QVector<Topic> topics; ///< every topic something changed in, in the message's order
        bool complete = true;  ///< false: the rest of the message made no sense and was left out
    };

    /// Take in one data message.
    Changes apply(const QByteArray& message) {
        Changes out;
        const char* const data = message.constData();
        if (message.size() < 9) {
            out.complete = false;
            return out;
        }
        out.message_number = qFromBigEndian<quint32>(data + 3);
        const int records = qFromBigEndian<quint16>(data + 7);
        qsizetype at = 9;
        for (int i = 0; i < records; ++i) {
            const qsizetype used = record(data + at, message.size() - at, out);
            if (used <= 0) {
                out.complete = false;
                break;
            }
            at += used;
        }
        return out;
    }

    /// Numbers are given out anew in every session.
    void clear() { topics_.clear(); }

  private:
    static constexpr qint32 kNoValue = std::numeric_limits<qint32>::min();

    // One record at `p`: the number of bytes it takes, or 0 when it is cut off or unknown.
    qsizetype record(const char* p, qsizetype size, Changes& out) {
        if (size < 4)
            return 0;
        const char kind = p[0];
        const quint16 number = qFromLittleEndian<quint16>(p + 1);

        if (kind == 'S') { // all of a topic
            qsizetype at = 4 + static_cast<uchar>(p[3]);
            if (at >= size)
                return 0;
            Topic topic;
            topic.name = QString::fromUtf8(p + 4, at - 4);
            const int count = static_cast<uchar>(p[at++]);
            if (at + 4 * count + 5 > size)
                return 0;
            topic.values = values(p + at, count);
            at += 4 * count + 2; // two bytes without a known meaning
            const int multiplier = qFromBigEndian<quint16>(p + at);
            topic.scale = std::pow(10.0, static_cast<uchar>(p[at + 2])) * qMax(1, multiplier);
            at += 3;
            for (int text = 0; text < 3; ++text) { // exchange, exchange token, symbol
                if (at >= size || at + 1 + static_cast<uchar>(p[at]) > size)
                    return 0;
                at += 1 + static_cast<uchar>(p[at]);
            }
            topics_.insert(number, topic);
            out.topics.append(topic);
            return at;
        }

        const bool only_price = kind == 'L';
        if (!only_price && kind != 'U')
            return 0;
        const int count = only_price ? 1 : static_cast<uchar>(p[3]);
        const qsizetype start = only_price ? 3 : 4;
        if (start + 4 * count > size)
            return 0;
        const auto topic = topics_.find(number);
        if (topic != topics_.end()) {
            const QVector<qint32> changed = values(p + start, count);
            bool any = false;
            for (int i = 0; i < qMin(count, static_cast<int>(topic->values.size())); ++i) {
                if (changed.at(i) == kNoValue)
                    continue;
                topic->values[i] = changed.at(i);
                any = true;
            }
            if (any)
                out.topics.append(*topic);
        }
        return start + 4 * count;
    }

    static QVector<qint32> values(const char* p, int count) {
        QVector<qint32> out(count);
        for (int i = 0; i < count; ++i)
            out[i] = qFromBigEndian<qint32>(p + 4 * i);
        return out;
    }

    QHash<quint16, Topic> topics_;
};

/// The quote a price topic ("sf|…" or, for an index, "if|…") stands for. `symbol` and
/// `exchange` are the caller's to fill in.
inline BrokerQuote fyers_quote(const FyersFeed::Topic& t) {
    BrokerQuote q;
    q.ltp = t.price(0);
    double seconds = 0.0;
    if (t.name.startsWith(QLatin1String("if|"))) {
        q.close = t.price(1);
        seconds = t.count(2);
        q.high = t.price(3);
        q.low = t.price(4);
        q.open = t.price(5);
    } else {
        // 8 last quantity, 9/10 total bid and ask quantity, 11 average, 15–18 yearly range and circuits
        q.volume = t.count(1);
        seconds = t.count(2) > 0.0 ? t.count(2) : t.count(3); // last trade, else the feed's own time
        q.bid_size = t.count(4);
        q.ask_size = t.count(5);
        q.bid = t.price(6);
        q.ask = t.price(7);
        q.oi = static_cast<qint64>(t.count(12));
        q.low = t.price(13);
        q.high = t.price(14);
        q.open = t.price(19);
        q.close = t.price(20);
    }
    q.timestamp = static_cast<qint64>(seconds) * 1000;
    if (q.close > 0.0) {
        q.change = q.ltp - q.close;
        q.change_pct = q.change / q.close * 100.0;
    }
    return q;
}

/// The five best bids and asks of an order-book topic ("dp|…").
inline MarketDepth fyers_depth(const FyersFeed::Topic& t) {
    MarketDepth d;
    const auto level = [&t](int price) { // prices, then sizes 10 and orders 20 places further on
        return DepthLevel{t.price(price), static_cast<int>(t.count(price + 10)), static_cast<int>(t.count(price + 20))};
    };
    for (int i = 0; i < 5; ++i) {
        if (const DepthLevel bid = level(i); bid.price > 0.0)
            d.bids.append(bid);
        if (const DepthLevel ask = level(5 + i); ask.price > 0.0)
            d.asks.append(ask);
    }
    return d;
}

} // namespace fincept::trading
