// src/algo_engine/CandleDataFetcher.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"
#include "trading/TradingTypes.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;

namespace fincept::core::market {
struct Venue;
}

namespace fincept::algo {

/// Auto = the broker's bars, and Yahoo's when it has none.
enum class DataSource { Broker, YFinance, Auto };

inline QString data_source_to_string(DataSource s) {
    switch (s) {
        case DataSource::Broker:
            return QStringLiteral("Broker");
        case DataSource::YFinance:
            return QStringLiteral("YFinance");
        case DataSource::Auto:
            return QStringLiteral("Auto");
    }
    return QStringLiteral("Auto");
}

inline DataSource data_source_from_string(const QString& s) {
    if (s == "Broker")
        return DataSource::Broker;
    if (s == "YFinance")
        return DataSource::YFinance;
    return DataSource::Auto;
}

/// Bars and whose they are. That is known only with the answer: a ticker that is not on the hinted
/// exchange may have been answered by the US listing of the same name.
struct FetchedBars {
    QVector<OhlcvCandle> candles;
    QString ticker; ///< as the source was asked ("RELIANCE.NS", "BSE:RELIANCE")
    const fincept::core::market::Venue* venue = nullptr;
    bool from_broker = false;
    /// How far the bars reach, epoch ms; 0 = up to now. Some exchanges answer 15 minutes late:
    /// their newest bar is still incomplete when the clock says that it is over.
    int64_t as_of_ms = 0;
};

using CandleCallback = std::function<void(bool success, const FetchedBars& bars, const QString& error)>;
/// `errors`: why the other symbols have no bars.
using MultiCandleCallback =
    std::function<void(const QHash<QString, FetchedBars>& data, const QMap<QString, QString>& errors)>;

/// GUI thread, which also gets every callback - possibly before fetch() returns (cached bars, a
/// symbol no source has).
class CandleDataFetcher : public QObject {
    Q_OBJECT
  public:
    static CandleDataFetcher& instance();

    /// `exchange_hint` names the listing venue of BARE symbols ("NSE", "NASDAQ",
    /// "LSE", "XETRA", a broker exchange code such as "NFO"). It says whether the broker
    /// has the symbol at all and under which name, picks the Yahoo
    /// suffix ("RELIANCE" + "NSE" → "RELIANCE.NS") and the exchange calendar the
    /// bars' session dates are stamped with. Without it a bare symbol is read as
    /// a US listing (MarketSessions' rule) — there is no NSE default any more.
    /// "live" is fetched as live_bar_timeframe() bars (what a live runner uses).
    /// Daily-or-longer Yahoo bars are split/dividend ADJUSTED (adjclose ratio).
    ///
    /// A bare ticker Yahoo does not know on the hinted exchange is looked up once more as a US
    /// listing (AAPL typed with an Indian broker selected). `this_listing_only` forbids that
    /// where the exchange is certain (a deployment, a scan of one exchange): the other listing
    /// of the same name is another company.
    void fetch(const QString& symbol, const QString& timeframe, int lookback_days, DataSource source,
               const QString& broker_id, const QString& account_id, CandleCallback callback,
               const QString& exchange_hint = {}, bool this_listing_only = false);

    void fetch_multi(const QStringList& symbols, const QString& timeframe, int lookback_days, DataSource source,
                     const QString& broker_id, const QString& account_id, MultiCandleCallback callback,
                     const QString& exchange_hint = {}, bool this_listing_only = false);

  private:
    CandleDataFetcher() = default;
    Q_DISABLE_COPY(CandleDataFetcher)

    void fetch_from_broker(const QString& symbol, const QString& timeframe, int lookback_days, const QString& broker_id,
                           const QString& account_id, const QString& exchange_hint, CandleCallback callback);

    // Native Yahoo Finance fetch (replaces the old Python yfinance fallback).
    void fetch_from_yahoo(const QString& symbol, const QString& timeframe, int lookback_days,
                          const QString& exchange_hint, bool this_listing_only, CandleCallback callback);

    // Asks Yahoo for the first of `listings`; when Yahoo does not know it, for the next one.
    void yahoo_request(QVector<FetchedBars> listings, const QString& timeframe, int lookback_days,
                       CandleCallback callback);

    static QVector<OhlcvCandle> broker_candles_to_ohlcv(const QVector<fincept::trading::BrokerCandle>& src,
                                                        const QString& timeframe);
    static QString timeframe_to_broker_resolution(const QString& tf);

    QNetworkAccessManager* yahoo_nam_ = nullptr; // lazy-created, browser UA for Yahoo
};

} // namespace fincept::algo
