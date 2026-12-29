#pragma once
// OptionChainOutput — what the Options Chain node answers, built from the terminal's free delayed
// chain (services/options/DerivMarketData, the one the Derivatives tab shows): the expiry and the
// side that were asked for, one JSON row per contract, and in words whatever is missing from it.
// Pure, any thread.

#include "services/options/DerivMarketData.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::workflow::option_chain {

/// Yahoo needs one request per expiry; the script takes no more than this many.
inline constexpr int kMostExpiries = 40;

/// How many of the nearest expiries to load for `expiry` ("nearest", "all" or YYYY-MM-DD): no more
/// than can lie on or before the wanted day. Two for the nearest, which may have expired today.
inline int expiries_to_load(const QString& expiry, const QDate& today) {
    if (expiry == QLatin1String("nearest"))
        return 2;
    const QDate wanted = QDate::fromString(expiry, Qt::ISODate);
    if (!wanted.isValid())
        return kMostExpiries;
    return static_cast<int>(std::clamp<qint64>(today.daysTo(wanted) + 1, 1, kMostExpiries));
}

/// Whether the contracts of `expiry` can still be traded at `now`: they expire at 16:00 New York time.
inline bool is_alive(const QDate& expiry, const QDateTime& now) {
    const QTimeZone new_york("America/New_York");
    return new_york.isValid() ? QDateTime(expiry, QTime(16, 0), new_york) > now
                              : QDateTime(expiry, QTime(21, 0), QTimeZone::UTC) > now;
}

/// The node's output, or an empty object with `error`. `expiry` as for expiries_to_load(); `type`:
/// "calls", "puts" or "both". `greeks_note`: why the chain carries no greeks; empty when it does.
inline QJsonObject output(const services::options::market::FreeChain& chain, const QString& symbol,
                          const QString& expiry, const QString& type, const QDateTime& now, const QString& greeks_note,
                          QString* error) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("OptionChainNode", text); };
    const auto number = [](double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); };
    if (!chain.ok()) {
        *error = chain.message.isEmpty() ? tr("The option chain could not be loaded.") : chain.message;
        return {};
    }

    QStringList expirations;
    QVector<int> alive;
    for (int e = 0; e < chain.expiries.size(); ++e) {
        if (!is_alive(chain.expiries.at(e).date, now))
            continue;
        alive.append(e);
        expirations << chain.expiries.at(e).date.toString(Qt::ISODate);
    }
    const bool partial = chain.partial_total > chain.partial_loaded;
    if (alive.isEmpty()) {
        *error = tr("No current options were found for %1.").arg(symbol);
        return {};
    }
    if (expiry == QLatin1String("nearest")) {
        alive = {alive.first()};
    } else if (expiry != QLatin1String("all")) {
        const qsizetype at = expirations.indexOf(expiry);
        if (at < 0) {
            const QString nearest = QStringList(expirations.mid(std::max<qsizetype>(0, expirations.size() - 12)))
                                        .join(QStringLiteral(", "));
            *error = partial ? tr("No %1 options expire on %2 among the %3 nearest expirations. The last of them: %4")
                                   .arg(symbol, expiry, QString::number(chain.partial_loaded), nearest)
                             : tr("No %1 options expire on %2. Available: %3").arg(symbol, expiry, nearest);
            return {};
        }
        alive = {alive.at(at)};
    }

    const QTimeZone new_york("America/New_York");
    const QDate today = (new_york.isValid() ? now.toTimeZone(new_york) : now.toUTC()).date();
    QJsonArray calls;
    QJsonArray puts;
    for (const int e : std::as_const(alive)) {
        const services::options::market::FreeExpiry& x = chain.expiries.at(e);
        for (int i = x.begin; i < x.end; ++i) {
            const services::options::market::FreeOptionQuote& q = chain.quotes.at(i);
            if (type == (q.is_call ? QLatin1String("puts") : QLatin1String("calls")))
                continue;
            (q.is_call ? calls : puts)
                .append(QJsonObject{
                    {QStringLiteral("underlying_symbol"), chain.symbol},
                    {QStringLiteral("expiration"), x.date.toString(Qt::ISODate)},
                    {QStringLiteral("dte"), today.daysTo(x.date)},
                    {QStringLiteral("strike"), q.strike},
                    {QStringLiteral("option_type"), q.is_call ? QStringLiteral("call") : QStringLiteral("put")},
                    {QStringLiteral("last"), number(q.last)},
                    {QStringLiteral("bid"), number(q.bid)},
                    {QStringLiteral("ask"), number(q.ask)},
                    {QStringLiteral("mid"), q.quoted() ? QJsonValue((q.bid + q.ask) / 2.0) : QJsonValue()},
                    {QStringLiteral("volume"), q.volume},
                    {QStringLiteral("open_interest"), q.open_interest},
                    {QStringLiteral("implied_volatility"), number(std::isfinite(q.iv) ? q.iv : q.feed_iv)},
                    {QStringLiteral("delta"), number(q.delta)},
                    {QStringLiteral("gamma"), number(q.gamma)},
                    {QStringLiteral("theta"), number(q.theta)},
                    {QStringLiteral("vega"), number(q.vega)},
                });
        }
    }

    QStringList notes = chain.notes;
    if (partial)
        notes << tr("Only the %1 nearest of %2 expirations were loaded.")
                     .arg(QString::number(chain.partial_loaded), QString::number(chain.partial_total));
    if (!greeks_note.isEmpty())
        notes << greeks_note;

    QJsonObject underlying{{QStringLiteral("symbol"), chain.symbol},
                           {QStringLiteral("current_price"), number(chain.spot)},
                           {QStringLiteral("bid"), number(chain.bid)},
                           {QStringLiteral("ask"), number(chain.ask)},
                           {QStringLiteral("prev_close"), number(chain.prev_close)},
                           {QStringLiteral("change"), number(chain.change)},
                           {QStringLiteral("change_percent"), number(chain.change_pct)},
                           {QStringLiteral("currency"), chain.currency}};
    if (std::isfinite(chain.iv30_pct))
        underlying[QStringLiteral("iv30")] = chain.iv30_pct;
    if (chain.quote_time.isValid())
        underlying[QStringLiteral("quote_time")] = chain.quote_time.toUTC().toString(Qt::ISODate);

    QJsonObject out;
    out[QStringLiteral("symbol")] = symbol;
    out[QStringLiteral("underlying")] = underlying;
    out[QStringLiteral("expirations")] = QJsonArray::fromStringList(expirations);
    out[QStringLiteral("expiry")] = expiry;
    out[QStringLiteral("type")] = type == QLatin1String("calls")  ? QStringLiteral("call")
                                  : type == QLatin1String("puts") ? QStringLiteral("put")
                                                                  : QStringLiteral("both");
    out[QStringLiteral("count")] = calls.size() + puts.size();
    out[QStringLiteral("calls")] = calls;
    out[QStringLiteral("puts")] = puts;
    out[QStringLiteral("units")] =
        QJsonObject{{QStringLiteral("implied_volatility"), QStringLiteral("fraction (0.25 = 25%)")},
                    {QStringLiteral("change_percent"), QStringLiteral("percent points")},
                    {QStringLiteral("theta"), QStringLiteral("per calendar day")},
                    {QStringLiteral("vega"), QStringLiteral("per volatility point")}};
    out[QStringLiteral("notes")] = QJsonArray::fromStringList(notes);
    out[QStringLiteral("source")] = chain.source_label;
    out[QStringLiteral("node_type")] = QStringLiteral("market.get_options_chain");
    return out;
}

} // namespace fincept::workflow::option_chain
