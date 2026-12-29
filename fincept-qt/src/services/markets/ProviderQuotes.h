#pragma once
// ProviderQuotes — how each data provider is asked for a price or a price history, and what its
// answer says. No network and no state: MarketFallback sends the requests.
//
// Written from the providers' documentation as of December 2026:
//   Finnhub      /api/v1/quote                       real time for US shares on every plan
//   Twelve Data  /quote, /time_series                US shares, currencies, coins, real time on every plan
//   Tiingo       /iex/<ticker>, /tiingo/daily/…      US shares: a real-time reference price; daily bars
//   Massive      /v2/snapshot/…, /v2/aggs/…/prev     US shares: 15 min or real time by plan, or the last close
//
// Only what a provider names without doubt is asked for: US tickers and share classes A to C, and at
// Twelve Data the currency pairs and the largest coins. A foreign listing with the same ticker, or a
// preferred share spelled differently, must never be priced as the wrong thing.
//
// Qt Core only: tests/tst_provider_quotes.cpp.

#include "services/markets/MarketDataTypes.h"
#include "services/markets/MarketSources.h"

#include <QByteArray>
#include <QDateTime>
#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::services::provider_quotes {

/// The provider's name for a Yahoo symbol, and the currency its price is in; empty when it is not
/// asked for this symbol.
struct Listing {
    QString symbol;
    QString currency;
    bool isEmpty() const { return symbol.isEmpty(); }
};
Listing listing(MarketSource source, const QString& yahoo_symbol);

/// The header that carries the key. Never the address: that ends up in logs and proxies.
QPair<QByteArray, QByteArray> auth_header(MarketSource source, const QString& key);

/// One HTTP answer.
struct Answer {
    int status = 0; ///< 0 = none came
    QByteArray body;
    QString error;         ///< of an answer without a body, or why none came
    int retry_after_s = 0; ///< the server's own, 0 = it did not say
};

enum class Outcome {
    Found,
    Nothing,    ///< the provider does not know the symbol, or has no price of it
    KeyRefused, ///< the key is wrong or has expired
    NotInPlan,  ///< the user's plan does not have this
    Busy,       ///< its allowance is used up
    Failed,     ///< no answer, or one that makes no sense
};

// ── Quotes ───────────────────────────────────────────────────────────────────

/// Address of the quote of `listing.symbol`. `last_close`: Massive's price of the last session, for
/// plans without its snapshot.
QString quote_url(MarketSource source, const Listing& listing, bool last_close = false);

struct QuoteReply {
    Outcome outcome = Outcome::Failed;
    /// symbol (Yahoo's), price, day range, previous close, currency, market_time, source and
    /// exchange_delay_min; the rest is for completed() to fill in.
    QuoteData quote;
    bool end_of_day = false; ///< the source has closes only
    QString problem;         ///< the provider's own words, or empty
};
QuoteReply read_quote(MarketSource source, const Answer& answer, const QString& yahoo_symbol, const Listing& listing,
                      bool last_close = false);

// ── Price histories ──────────────────────────────────────────────────────────

/// A `market:history` request as the terminal words it: period "5d", "1y", "max"; interval "1h", "1d".
struct BarsQuery {
    QString symbol;
    QString period;
    QString interval;
};

/// The addresses to ask, all of them needed; empty when this provider cannot serve the query. A
/// dividend-adjusted series and the prices as traded are two requests at Twelve Data, one at Tiingo.
QStringList bars_urls(MarketSource source, const Listing& listing, const BarsQuery& query, const QDateTime& now);

struct BarsReply {
    Outcome outcome = Outcome::Failed;
    /// On HistoryPoint's own basis: open to close adjusted for splits and dividends, price_close as
    /// traded (adjusted for splits only). Bars within a day are adjusted for splits only, like Yahoo's.
    QVector<HistoryPoint> bars;
    QString problem;
};
/// `answers`: one per address of bars_urls(), in that order.
BarsReply read_bars(MarketSource source, const QVector<Answer>& answers, const Listing& listing, const BarsQuery& query,
                    const QDateTime& now);

} // namespace fincept::services::provider_quotes
