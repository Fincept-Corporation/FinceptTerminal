#pragma once
// Reads the exchange daemon's account listings (open orders, positions) and order look-ups.
//
// Most exchanges keep stop, take-profit and trailing orders in lists of their own, and several
// answer for one product at a time. The daemon asks for every list and names the ones that did
// not answer. These helpers merge the lists, word an order, and say what is missing: a listing
// with a gap in it must never read as "no orders".
//
// Qt Core only, so the rules are unit-tested without widgets.

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens::crypto {

/// The list an open order is in: "order" (the normal one), "trigger", "tpsl" (with the
/// exchange's plan type after a colon) or "trailing". Sent back with cancel_order, which
/// needs it to cancel the right one.
inline QString open_order_kind(const QJsonObject& o) {
    const QString kind = o.value(QStringLiteral("kind")).toString();
    return kind.isEmpty() ? QStringLiteral("order") : kind;
}

/// Waits for a trigger price (stop, take-profit, trailing stop).
inline bool is_conditional_order(const QJsonObject& o) {
    return o.value(QStringLiteral("conditional")).toBool(false) || open_order_kind(o) != QLatin1String("order");
}

/// A JSON number as its shortest exact decimal text (never rounded, no exponent). Empty when the
/// exchange left it out or reported zero.
inline QString plain_number_text(const QJsonValue& v) {
    const double d = v.isString() ? v.toString().toDouble() : v.toDouble();
    return d != 0.0 ? QString::number(d, 'f', QLocale::FloatingPointShortest) : QString();
}

/// The wallet a balance was read from (fetch_balance "wallet"), in words. Empty where the
/// exchange has one wallet for everything.
inline QString wallet_text(const QString& wallet) {
    if (wallet == QLatin1String("spot"))
        return QCoreApplication::translate("CryptoTrading", "spot wallet");
    if (wallet == QLatin1String("futures"))
        return QCoreApplication::translate("CryptoTrading", "futures wallet");
    if (wallet == QLatin1String("futures_coin"))
        return QCoreApplication::translate("CryptoTrading", "coin-margined futures wallet");
    return {};
}

/// Every order of both listings once, `first` in front. Where they name different lists for one
/// order the conditional one wins: some exchanges repeat a stop in the normal list, and only its
/// own kind cancels it.
inline QJsonArray merge_open_orders(const QJsonArray& first, const QJsonArray& second) {
    QJsonArray out;
    QHash<QString, int> at;
    for (const QJsonArray* list : {&first, &second}) {
        for (const auto& v : *list) {
            const QJsonObject o = v.toObject();
            const QString key = QStringList{o.value(QStringLiteral("symbol")).toString(),
                                            o.value(QStringLiteral("id")).toVariant().toString(),
                                            o.value(QStringLiteral("side")).toString(),
                                            plain_number_text(o.value(QStringLiteral("amount")))}
                                    .join(QLatin1Char('\n'));
            const auto it = at.constFind(key);
            if (it == at.constEnd()) {
                at.insert(key, static_cast<int>(out.size()));
                out.append(o);
            } else if (open_order_kind(out.at(*it).toObject()) == QLatin1String("order") &&
                       open_order_kind(o) != QLatin1String("order")) {
                out.replace(*it, o);
            }
        }
    }
    return out;
}

/// What an account has open: the fresh rows of one market, then those of its other markets as the account-wide list
/// had them. That list's rows of this market are older than the fresh ones, and left out.
inline QJsonArray rows_with_elsewhere(const QJsonArray& market_rows, const QJsonArray& account_rows,
                                      const QString& market) {
    QJsonArray elsewhere;
    for (const auto& v : account_rows)
        if (v.toObject().value(QStringLiteral("symbol")).toString() != market)
            elsewhere.append(v);
    return merge_open_orders(market_rows, elsewhere);
}

/// The account's open orders, by whether an action on one market covers them.
struct OpenOrderSplit {
    QJsonArray here;      ///< orders on the market asked for (every order when none was named)
    QJsonArray elsewhere; ///< the rest of the account
};

/// `market_rows` is that market's own listing, `account_rows` the account-wide one. Either may
/// lack what the other has (a list that did not answer, a full page), so both are used.
inline OpenOrderSplit split_open_orders(const QJsonArray& market_rows, const QJsonArray& account_rows,
                                        const QString& market) {
    OpenOrderSplit out;
    QJsonArray from_account;
    for (const auto& v : account_rows) {
        if (market.isEmpty() || v.toObject().value(QStringLiteral("symbol")).toString() == market)
            from_account.append(v);
        else
            out.elsewhere.append(v);
    }
    out.here = merge_open_orders(market_rows, from_account);
    return out;
}

/// The order type as the user knows it ("LIMIT", "STOP MARKET", "TAKE PROFIT", "TRIGGER LIMIT").
/// The library calls the order a stop places once triggered "limit" or "market" on some
/// exchanges, which would read as an order already working in the book.
inline QString open_order_type_text(const QJsonObject& o) {
    const QString kind = open_order_kind(o);
    QString type = o.value(QStringLiteral("type")).toString().trimmed().toLower();
    type.replace(QLatin1Char('_'), QLatin1Char(' ')).replace(QLatin1Char('-'), QLatin1Char(' '));
    if (!is_conditional_order(o))
        return type.toUpper();
    const bool generic = type.isEmpty() || type == QLatin1String("limit") || type == QLatin1String("market") ||
                         type == QLatin1String("trigger") || type == QLatin1String("conditional") ||
                         type == QLatin1String("oco") || type == QLatin1String("move order stop");
    if (!generic)
        return type.toUpper(); // the exchange's own words already say what it is
    if (kind == QLatin1String("trailing") || type == QLatin1String("move order stop"))
        return QCoreApplication::translate("CryptoTrading", "TRAILING STOP");
    if (kind.endsWith(QLatin1String("loss_plan")) || kind.endsWith(QLatin1String("pos_loss")))
        return QCoreApplication::translate("CryptoTrading", "STOP LOSS");
    if (kind.endsWith(QLatin1String("profit_plan")) || kind.endsWith(QLatin1String("pos_profit")))
        return QCoreApplication::translate("CryptoTrading", "TAKE PROFIT");
    if (kind.startsWith(QLatin1String("tpsl")) || type == QLatin1String("conditional") || type == QLatin1String("oco"))
        return QCoreApplication::translate("CryptoTrading", "TP / SL");
    if (type == QLatin1String("limit"))
        return QCoreApplication::translate("CryptoTrading", "TRIGGER LIMIT");
    if (type == QLatin1String("market"))
        return QCoreApplication::translate("CryptoTrading", "TRIGGER MARKET");
    return QCoreApplication::translate("CryptoTrading", "TRIGGER");
}

/// One order on one line of a dialog, with the exchange's own numbers:
/// "SELL STOP MARKET 0.5 BTC/USDT:USDT, triggers at 58000 (id 123)".
inline QString open_order_line(const QJsonObject& o) {
    const QString side = o.value(QStringLiteral("side")).toString().toUpper();
    const QString type = open_order_type_text(o);
    const QString symbol = o.value(QStringLiteral("symbol")).toString();
    const QString id = o.value(QStringLiteral("id")).toVariant().toString();
    QString size = plain_number_text(o.value(QStringLiteral("amount")));
    if (size.isEmpty())
        size = QCoreApplication::translate("CryptoTrading", "(size not given)");
    const QString price = plain_number_text(o.value(QStringLiteral("price")));
    const QString trigger = plain_number_text(o.value(QStringLiteral("trigger_price")));
    if (!price.isEmpty() && !trigger.isEmpty())
        return QCoreApplication::translate("CryptoTrading", "%1 %2 %3 %4, triggers at %5, limit %6 (id %7)")
            .arg(side, type, size, symbol, trigger, price, id);
    if (!trigger.isEmpty())
        return QCoreApplication::translate("CryptoTrading", "%1 %2 %3 %4, triggers at %5 (id %6)")
            .arg(side, type, size, symbol, trigger, id);
    if (!price.isEmpty())
        return QCoreApplication::translate("CryptoTrading", "%1 %2 %3 %4 at %5 (id %6)")
            .arg(side, type, size, symbol, price, id);
    return QCoreApplication::translate("CryptoTrading", "%1 %2 %3 %4 (id %5)").arg(side, type, size, symbol, id);
}

/// One list the daemon asks an exchange for: "stop and trigger orders (USDT contracts)".
inline QString listing_part_text(const QString& kind, const QString& scope) {
    QString what;
    if (kind == QLatin1String("order"))
        what = QCoreApplication::translate("CryptoTrading", "open orders");
    else if (kind.startsWith(QLatin1String("tpsl")))
        what = QCoreApplication::translate("CryptoTrading", "take-profit and stop-loss orders");
    else if (kind == QLatin1String("trailing"))
        what = QCoreApplication::translate("CryptoTrading", "trailing stops");
    else if (kind == QLatin1String("position"))
        what = QCoreApplication::translate("CryptoTrading", "positions");
    else if (kind == QLatin1String("history"))
        what = QCoreApplication::translate("CryptoTrading", "past orders");
    else
        what = QCoreApplication::translate("CryptoTrading", "stop and trigger orders");
    QString where;
    if (scope == QLatin1String("spot"))
        where = QCoreApplication::translate("CryptoTrading", "spot");
    else if (scope == QLatin1String("usdt"))
        where = QCoreApplication::translate("CryptoTrading", "USDT contracts");
    else if (scope == QLatin1String("usdc"))
        where = QCoreApplication::translate("CryptoTrading", "USDC contracts");
    else if (scope == QLatin1String("linear"))
        where = QCoreApplication::translate("CryptoTrading", "USDT and USDC contracts");
    else if (scope == QLatin1String("inverse"))
        where = QCoreApplication::translate("CryptoTrading", "coin-margined contracts");
    else if (scope == QLatin1String("dated"))
        where = QCoreApplication::translate("CryptoTrading", "dated contracts");
    else if (!scope.isEmpty())
        where = QCoreApplication::translate("CryptoTrading", "contracts");
    return where.isEmpty() ? what : QCoreApplication::translate("CryptoTrading", "%1 (%2)").arg(what, where);
}

/// What a fetch_open_orders / fetch_positions / find_order reply does not cover, one sentence per
/// cause; empty when it is complete. `exchange` is the name shown to the user.
inline QStringList listing_gaps(const QJsonObject& reply, const QString& exchange) {
    QStringList one_market;                    // lists the venue only gives market by market
    QVector<QPair<QString, QStringList>> fail; // reason -> the lists that failed with it
    for (const auto& v : reply.value(QStringLiteral("errors")).toArray()) {
        const QJsonObject e = v.toObject();
        const QString part =
            listing_part_text(e.value(QStringLiteral("kind")).toString(), e.value(QStringLiteral("scope")).toString());
        if (e.value(QStringLiteral("code")).toString() == QLatin1String("NOT_LISTABLE")) {
            one_market << part;
            continue;
        }
        QString why = e.value(QStringLiteral("error")).toString().simplified();
        if (why.size() > 200)
            why = why.left(200) + QStringLiteral("…");
        if (why.isEmpty())
            why = QCoreApplication::translate("CryptoTrading", "no reason given");
        bool known = false;
        for (auto& f : fail) {
            if (f.first == why) {
                f.second << part;
                known = true;
                break;
            }
        }
        if (!known)
            fail.append({why, QStringList{part}});
    }
    QStringList out;
    for (const auto& f : fail)
        out << QCoreApplication::translate("CryptoTrading", "%1 did not return its %2: %3")
                   .arg(exchange, f.second.join(QStringLiteral(", ")), f.first);
    if (!one_market.isEmpty())
        out << QCoreApplication::translate("CryptoTrading",
                                           "%1 lists its %2 for one market at a time only: those of other markets "
                                           "are not included.")
                   .arg(exchange, one_market.join(QStringLiteral(", ")));
    if (reply.value(QStringLiteral("truncated")).toBool(false))
        out << QCoreApplication::translate("CryptoTrading",
                                           "%1 returned a full page of orders: there may be more than are listed.")
                   .arg(exchange);
    if (out.isEmpty() && reply.value(QStringLiteral("partial")).toBool(false))
        out << QCoreApplication::translate("CryptoTrading", "%1 returned only a part of the list.").arg(exchange);
    return out;
}

/// What looking up an order that was never confirmed has shown.
enum class OrderLookup {
    Found,       ///< the exchange has it
    NotThere,    ///< every list was read and it is in none of them
    Incomplete,  ///< not found, but not every list could be read: that proves nothing
    Unsupported, ///< such an order carries no id to look for
    Failed       ///< the look-up itself failed
};

inline OrderLookup order_lookup_result(const QJsonObject& reply) {
    if (reply.isEmpty() || reply.contains(QStringLiteral("error")))
        return OrderLookup::Failed;
    if (reply.value(QStringLiteral("found")).toBool(false))
        return OrderLookup::Found;
    if (!reply.value(QStringLiteral("supported")).toBool(true))
        return OrderLookup::Unsupported;
    return reply.value(QStringLiteral("complete")).toBool(false) ? OrderLookup::NotThere : OrderLookup::Incomplete;
}

} // namespace fincept::screens::crypto
