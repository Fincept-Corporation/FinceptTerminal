// src/services/portfolio/PortfolioBrokerQuotes.h
//
// Which holding a broker's quote belongs to. Asked for "NSE:RELIANCE-EQ", brokers answer with that
// key, with the ticker alone ("RELIANCE-EQ"), or with the ticker without its series ("RELIANCE");
// some name the exchange beside it. A price must never land on another listing: whatever fits more
// than one holding, or names an exchange that is not held, belongs to none, and the holding is
// priced by the market-data service instead.
// Pure logic (Qt Core only), tested by tests/tst_portfolio_broker_quotes.cpp.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataTypes.h"
#include "trading/TradingTypes.h"

#include <QDateTime>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

#include <cmath>

namespace fincept::portfolio {

namespace broker_quotes_detail {

/// "NSE_EQ" (a segment) and "NSE" are one exchange.
inline QString venue(const QString& exchange) {
    return exchange.trimmed().toUpper().section(QLatin1Char('_'), 0, 0);
}

/// The ticker without a two-character series: "RELIANCE-EQ" -> "RELIANCE", "BAJAJ-AUTO" stays.
inline QString plain_ticker(const QString& ticker) {
    const qsizetype n = ticker.size();
    const bool series =
        n > 3 && ticker[n - 3] == QLatin1Char('-') && ticker[n - 2].isLetter() && ticker[n - 1].isLetterOrNumber();
    return series ? ticker.left(n - 3) : ticker;
}

} // namespace broker_quotes_detail

/// The holdings (canonical symbols) a quote for `symbol` is the price of. `exchange`: as the
/// broker's answer names it, may be empty.
inline QStringList quoted_holdings(const QVector<PortfolioAsset>& assets, const QString& symbol,
                                   const QString& exchange = {}) {
    namespace bqd = broker_quotes_detail;
    QString ticker = symbol.trimmed().toUpper();
    QString venue = bqd::venue(exchange);
    if (ticker.contains(QLatin1Char(':'))) { // "NSE:RELIANCE-EQ", "NSE:RELIANCE-EQ:2885"
        venue = bqd::venue(ticker.section(QLatin1Char(':'), 0, 0));
        ticker = ticker.section(QLatin1Char(':'), 1, 1);
    }
    if (ticker.isEmpty())
        return {};

    QStringList loose, exact;
    QSet<QString> loose_listings, exact_listings;
    for (const auto& a : assets) {
        const QString held = a.broker_symbol.trimmed().toUpper(), held_venue = bqd::venue(a.exchange);
        if (held.isEmpty() || held_venue.isEmpty() || (!venue.isEmpty() && venue != held_venue) ||
            bqd::plain_ticker(held) != bqd::plain_ticker(ticker))
            continue;
        const QString listing = held_venue + QLatin1Char(':') + held;
        loose.append(a.symbol);
        loose_listings.insert(listing);
        if (held == ticker) {
            exact.append(a.symbol);
            exact_listings.insert(listing);
        }
    }
    if (loose_listings.size() == 1)
        return loose;
    // Several listings share the ticker. Its series tells them apart, or the exchange does. A bare
    // ticker does not: it may be either's, shortened.
    if (exact_listings.size() == 1 && (!venue.isEmpty() || bqd::plain_ticker(ticker) != ticker))
        return exact;
    return {};
}

/// What an Indian broker's price stream is asked for: "NSE:RELIANCE" for RELIANCE.NS, "BSE:RELIANCE"
/// for RELIANCE.BO. With the exchange, because each listing has a price of its own and a bare name
/// is answered with the NSE's. Empty for every other market.
inline QString broker_listing(const QString& symbol) {
    const bool nse = symbol.endsWith(QLatin1String(".NS"), Qt::CaseInsensitive);
    if (symbol.size() < 4 || (!nse && !symbol.endsWith(QLatin1String(".BO"), Qt::CaseInsensitive)))
        return {};
    return (nse ? QStringLiteral("NSE:") : QStringLiteral("BSE:")) + symbol.left(symbol.size() - 3).toUpper();
}

/// A broker's quote as the valuation takes it. Some brokers send the previous close but no change;
/// without either the change of the day is not known, which is not the same as none.
inline services::QuoteData broker_quote_data(const trading::BrokerQuote& q, const QString& symbol) {
    services::QuoteData out;
    out.symbol = symbol;
    out.name = symbol; // brokers do not send a name
    out.price = q.ltp;
    out.change = q.change;
    out.change_pct = q.change_pct;
    out.high = q.high;
    out.low = q.low;
    out.volume = q.volume;
    if (q.change == 0 && q.change_pct == 0) {
        const bool known = q.close > 0 && q.ltp > 0;
        out.change = known ? q.ltp - q.close : services::kMarketDataAbsent;
        out.change_pct = known ? (q.ltp - q.close) / q.close * 100.0 : services::kMarketDataAbsent;
    }
    return out;
}

/// The day change (percent) of a streamed price of an Indian listing. A stream that does not know the
/// previous close leaves it to the holding's last valuation (its `previous_close`, for the session
/// `as_of`), if that was made on the day of this price: another day's close would be a false change.
/// kMarketDataAbsent when neither knows.
inline double live_change_pct(const trading::BrokerQuote& q, double previous_close, const QString& as_of) {
    const double sent = broker_quote_data(q, {}).change_pct;
    if (std::isfinite(sent) || !(previous_close > 0) || !(q.ltp > 0) || q.timestamp <= 0)
        return sent;
    constexpr int kIndiaSecs = 19800; // UTC+5:30, no daylight saving time
    const QDate day = QDateTime::fromMSecsSinceEpoch(q.timestamp, QTimeZone::fromSecondsAheadOfUtc(kIndiaSecs)).date();
    return day.toString(Qt::ISODate) == as_of ? (q.ltp / previous_close - 1.0) * 100.0 : sent;
}

} // namespace fincept::portfolio
