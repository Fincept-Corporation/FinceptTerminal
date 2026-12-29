// src/algo_engine/CandleDataFetcher.cpp
#include "algo_engine/CandleDataFetcher.h"

#include "algo_engine/AlgoMarket.h"
#include "core/logging/Logger.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/HistoricalDataService.h"
#include "trading/instruments/InstrumentService.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QUrl>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <memory>

namespace fincept::algo {

namespace {

// ── Yahoo Finance interval mapping ──────────────────────────────────────────
// Yahoo's chart API supports 1m, 2m, 5m, 15m, 30m, 60m/1h, 1d, ... but NOT 3m or
// 4h. For those we fetch the nearest finer native interval and aggregate N→1.
struct YahooInterval {
    QString interval; // native Yahoo interval string
    int aggregate;    // how many native bars compose one requested bar (>=1)
};

YahooInterval yahoo_interval(const QString& tf) {
    if (tf == "1m")
        return {QStringLiteral("1m"), 1};
    if (tf == "3m")
        return {QStringLiteral("1m"), 3};
    if (tf == "5m")
        return {QStringLiteral("5m"), 1};
    if (tf == "10m")
        return {QStringLiteral("5m"), 2}; // Yahoo has no 10m either
    if (tf == "15m")
        return {QStringLiteral("15m"), 1};
    if (tf == "30m")
        return {QStringLiteral("30m"), 1};
    if (tf == "1h")
        return {QStringLiteral("60m"), 1};
    if (tf == "4h")
        return {QStringLiteral("60m"), 4};
    if (tf == "1d")
        return {QStringLiteral("1d"), 1};
    return {QStringLiteral("1d"), 1};
}

// Yahoo caps how far back intraday intervals reach. Clamp the request window so
// we don't get an empty response for asking too much history.
int yahoo_max_lookback_days(const QString& native_interval) {
    if (native_interval == "1m")
        return 7;
    if (native_interval == "5m" || native_interval == "15m" || native_interval == "30m")
        return 60;
    if (native_interval == "60m")
        return 730;
    return 100000; // daily / no practical cap
}

// Bare symbols are no longer assumed to be NSE listings: the caller's exchange
// hint picks the suffix (see AlgoMarket::yahoo_symbol_for).

// Aggregate `factor` consecutive bars into one. A group never spans two UTC days:
// the old flat grouping paired the last bar(s) of one session with the first bar(s)
// of the next whenever the session's bar count was not a multiple of `factor`
// (4h from 7 hourly bars, 10m from 75 five-minute bars) — mixing overnight gaps into
// a single OHLC bar and shifting every later bar off the session open. Intraday
// sessions (NSE/BSE/US) sit inside one UTC date, and 24h markets get clean blocks.
// A short group at a session end is a real (shorter) bar and is kept; only a short
// FINAL group is dropped while it may still be forming: until a whole bar's time has
// passed since its last bar ended without another one. (Dropped for good, a 4h strategy
// started before the open never saw the previous afternoon.) `now` = how far the bars reach.
QVector<OhlcvCandle> aggregate_candles(const QVector<OhlcvCandle>& in, int factor, int64_t now) {
    if (factor <= 1)
        return in;
    constexpr int64_t kDayMs = 86400000LL;
    QVector<OhlcvCandle> out;
    out.reserve(in.size() / factor + 1);
    int i = 0;
    while (i < in.size()) {
        const int64_t day = in[i].open_time / kDayMs;
        int end = i;
        while (end < in.size() && end - i < factor && in[end].open_time / kDayMs == day)
            ++end;
        const int count = end - i;
        const OhlcvCandle& last = in[end - 1];
        const bool may_grow = end >= in.size() && now < last.close_time + (last.close_time - last.open_time);
        if (count == factor || !may_grow) {
            OhlcvCandle c = in[i];
            c.volume = 0;
            for (int j = i; j < end; ++j) {
                c.high = std::max(c.high, in[j].high);
                c.low = std::min(c.low, in[j].low);
                c.volume += in[j].volume;
            }
            c.close = in[end - 1].close;
            c.close_time = in[end - 1].close_time;
            c.is_closed = true;
            out.append(c);
        }
        i = end;
    }
    return out;
}

// The time a Yahoo chart reaches to: the last trade it knows, at most 20 minutes back. What lies
// further behind is no late feed but a closed exchange or a share that nobody trades.
int64_t yahoo_as_of_ms(const QJsonObject& root, int64_t now) {
    constexpr int64_t kLatestFeedMs = 20LL * 60000;
    const auto result = root.value("chart").toObject().value("result").toArray().first().toObject();
    const auto last =
        static_cast<int64_t>(result.value("meta").toObject().value("regularMarketTime").toDouble()) * 1000;
    return last > 0 ? now - std::clamp<int64_t>(now - last, 0, kLatestFeedMs) : now;
}

// Parse a Yahoo v8 chart response into OHLCV candles (epoch-ms, close_time set).
QVector<OhlcvCandle> parse_yahoo_chart(const QJsonObject& root, int64_t tf_ms, QString* err) {
    QVector<OhlcvCandle> candles;
    const auto chart = root.value("chart").toObject();
    if (!chart.value("error").isNull()) {
        if (err)
            *err = chart.value("error").toObject().value("description").toString(QStringLiteral("Yahoo error"));
        return candles;
    }
    const auto results = chart.value("result").toArray();
    if (results.isEmpty()) {
        if (err)
            *err = QStringLiteral("Empty result");
        return candles;
    }
    const auto result = results.first().toObject();
    const auto timestamps = result.value("timestamp").toArray();
    const auto quote = result.value("indicators").toObject().value("quote").toArray();
    if (timestamps.isEmpty() || quote.isEmpty()) {
        if (err)
            *err = QStringLiteral("No candles");
        return candles;
    }
    const auto q = quote.first().toObject();
    const auto opens = q.value("open").toArray();
    const auto highs = q.value("high").toArray();
    const auto lows = q.value("low").toArray();
    const auto closes = q.value("close").toArray();
    const auto volumes = q.value("volume").toArray();
    // Daily-or-longer responses carry split/dividend-adjusted closes. Backtesting on
    // raw closes turns every split into a fake crash (and every ex-dividend day into
    // a loss), so scale each bar's OHLC by adjclose / close. Intraday responses have
    // no adjclose and stay raw. Volume is left as reported.
    const auto adj_arr = result.value("indicators").toObject().value("adjclose").toArray();
    const QJsonArray adjcloses =
        adj_arr.isEmpty() ? QJsonArray() : adj_arr.first().toObject().value("adjclose").toArray();
    const bool adjust = !adjcloses.isEmpty() && tf_ms >= 86400000LL;

    candles.reserve(timestamps.size());
    for (int i = 0; i < timestamps.size(); ++i) {
        // Yahoo emits null for gaps/halts — skip those rows (matches yfinance dropna).
        if (i >= opens.size() || opens[i].isNull() || highs[i].isNull() || lows[i].isNull() || closes[i].isNull())
            continue;
        OhlcvCandle c;
        c.open_time = static_cast<int64_t>(timestamps[i].toDouble()) * 1000; // sec → ms
        c.close_time = c.open_time + tf_ms;
        c.open = opens[i].toDouble();
        c.high = highs[i].toDouble();
        c.low = lows[i].toDouble();
        c.close = closes[i].toDouble();
        c.volume = (i < volumes.size() && !volumes[i].isNull()) ? volumes[i].toDouble() : 0.0;
        c.is_closed = true;
        if (adjust && i < adjcloses.size() && !adjcloses[i].isNull() && c.close > 0) {
            const double f = adjcloses[i].toDouble() / c.close;
            if (std::isfinite(f) && f > 0) {
                c.open *= f;
                c.high *= f;
                c.low *= f;
                c.close *= f;
            }
        }
        candles.append(c);
    }
    return candles;
}

// ── Broker symbol resolution ─────────────────────────────────────────────────
// Broker symbol resolution + token handling moved to trading/HistoricalDataService.

} // namespace

CandleDataFetcher& CandleDataFetcher::instance() {
    static CandleDataFetcher s;
    return s;
}

QVector<OhlcvCandle> CandleDataFetcher::broker_candles_to_ohlcv(const QVector<trading::BrokerCandle>& src,
                                                                const QString& timeframe) {
    const int64_t tf_ms = static_cast<int64_t>(timeframe_seconds(timeframe_from_string(timeframe))) * 1000;
    QVector<OhlcvCandle> out;
    out.reserve(src.size());
    for (const auto& c : src) {
        OhlcvCandle o;
        // BrokerCandle.timestamp is epoch seconds; OhlcvCandle uses epoch-ms.
        int64_t ts = c.timestamp;
        if (ts > 0 && ts < 100000000000LL) // < ~year 5138 in seconds → treat as seconds
            ts *= 1000;
        o.open_time = ts;
        o.close_time = ts + tf_ms;
        o.open = c.open;
        o.high = c.high;
        o.low = c.low;
        o.close = c.close;
        o.volume = c.volume;
        o.is_closed = true;
        out.append(o);
    }
    return out;
}

QString CandleDataFetcher::timeframe_to_broker_resolution(const QString& tf) {
    if (tf == "1m")
        return QStringLiteral("1");
    if (tf == "3m")
        return QStringLiteral("3");
    if (tf == "5m")
        return QStringLiteral("5");
    if (tf == "10m")
        return QStringLiteral("10");
    if (tf == "15m")
        return QStringLiteral("15");
    if (tf == "30m")
        return QStringLiteral("30");
    if (tf == "1h")
        return QStringLiteral("60");
    if (tf == "4h")
        return QStringLiteral("240");
    if (tf == "1d")
        return QStringLiteral("D");
    return QStringLiteral("D");
}

void CandleDataFetcher::fetch(const QString& symbol, const QString& timeframe_in, int lookback_days, DataSource source,
                              const QString& broker_id, const QString& account_id, CandleCallback callback,
                              const QString& exchange_hint, bool this_listing_only) {
    // "live" is a per-tick evaluation mode, not a bar size: fetch the bars a live
    // runner aggregates (it used to fall through to DAILY bars here).
    const QString timeframe = effective_bar_timeframe(timeframe_in);
    const auto ask_yahoo = [this, symbol, timeframe, lookback_days, exchange_hint, this_listing_only,
                            callback](const QString& broker_error) {
        fetch_from_yahoo(symbol, timeframe, lookback_days, exchange_hint, this_listing_only,
                         [broker_error, callback](bool ok, const FetchedBars& bars, const QString& err) {
                             if (ok || broker_error.isEmpty())
                                 callback(ok, bars, err);
                             else
                                 callback(false, {}, QStringLiteral("broker: %1; Yahoo: %2").arg(broker_error, err));
                         });
    };
    // YFinance, or Auto without a connected broker → native Yahoo.
    if (source == DataSource::YFinance || (source == DataSource::Auto && broker_id.isEmpty())) {
        ask_yahoo({});
        return;
    }
    fetch_from_broker(symbol, timeframe, lookback_days, broker_id, account_id, exchange_hint,
                      [symbol, source, callback, ask_yahoo](bool ok, const FetchedBars& bars, const QString& err) {
                          if (ok || source == DataSource::Broker) {
                              callback(ok, bars, err);
                              return;
                          }
                          LOG_DEBUG("CandleDataFetcher",
                                    QString("No broker bars for %1, asking Yahoo: %2").arg(symbol, err));
                          ask_yahoo(err);
                      });
}

void CandleDataFetcher::fetch_multi(const QStringList& symbols, const QString& timeframe, int lookback_days,
                                    DataSource source, const QString& broker_id, const QString& account_id,
                                    MultiCandleCallback callback, const QString& exchange_hint,
                                    bool this_listing_only) {
    if (symbols.isEmpty()) {
        callback({}, {});
        return;
    }
    struct Gathered {
        QHash<QString, FetchedBars> data;
        QMap<QString, QString> errors;
        qsizetype waiting = 0;
    };
    auto all = std::make_shared<Gathered>();
    all->waiting = symbols.size();
    for (const QString& symbol : symbols) {
        fetch(
            symbol, timeframe, lookback_days, source, broker_id, account_id,
            [all, symbol, callback](bool ok, const FetchedBars& bars, const QString& err) {
                if (ok)
                    all->data.insert(symbol, bars);
                else
                    all->errors.insert(symbol, err);
                if (--all->waiting == 0)
                    callback(all->data, all->errors);
            },
            exchange_hint, this_listing_only);
    }
}

void CandleDataFetcher::fetch_from_broker(const QString& symbol, const QString& timeframe, int lookback_days,
                                          const QString& broker_id, const QString& account_id,
                                          const QString& exchange_hint, CandleCallback callback) {
    if (account_id.isEmpty()) {
        callback(false, {}, QStringLiteral("no account"));
        return;
    }
    const auto listing =
        broker_symbol_for(symbol, exchange_hint, trading::AccountManager::instance().account_exchanges(account_id));
    if (!listing) {
        callback(false, {}, QStringLiteral("not traded there"));
        return;
    }
    // Broker history (token handling, cache) lives in the shared trading::HistoricalDataService,
    // which looks a bare name up on NSE; convert its BrokerCandle result to the algo OhlcvCandle
    // here. (Yahoo fallback is layered in fetch().)
    // 10m has no portable broker resolution (HistoricalDataService passes unknown
    // strings straight through, and most brokers reject "10m"): fetch 5m and merge
    // pairs, the same way the Yahoo path synthesises it.
    const QString ticker = listing->exchange == QLatin1String("NSE") ? listing->name : listing->asked();
    const auto* venue = algo_venue(symbol, exchange_hint);
    const bool merge_10m = (timeframe == QLatin1String("10m"));
    const QString tf = merge_10m ? QStringLiteral("5m") : timeframe;
    trading::HistoricalDataService::instance().fetch(
        ticker, tf, lookback_days, broker_id, account_id,
        [callback, tf, merge_10m, ticker, venue](bool ok, const QVector<trading::BrokerCandle>& candles,
                                                 const QString& err) {
            FetchedBars bars{broker_candles_to_ohlcv(candles, tf), ticker, venue, true};
            if (merge_10m)
                bars.candles = aggregate_candles(bars.candles, 2, QDateTime::currentMSecsSinceEpoch());
            if (!ok || bars.candles.isEmpty()) {
                callback(false, {}, err.isEmpty() ? QStringLiteral("no bars") : err);
                return;
            }
            stamp_session_dates(bars.candles, venue);
            callback(true, bars, {});
        });
}

void CandleDataFetcher::fetch_from_yahoo(const QString& symbol, const QString& timeframe, int lookback_days,
                                         const QString& exchange_hint, bool this_listing_only,
                                         CandleCallback callback) {
    // The exchange hint picks the Yahoo suffix of a bare ticker ("RELIANCE" on NSE →
    // "RELIANCE.NS"). A ticker typed bare that is NOT listed there (a US "AAPL" on an Indian
    // broker's hint) 404s with the suffix; allow exactly one retry on the bare (US) symbol.
    QVector<FetchedBars> listings;
    const QString here = yahoo_symbol_for(symbol, exchange_hint);
    if (!here.isEmpty())
        listings.append({{}, here, algo_venue(symbol, exchange_hint)});
    if (const QString us = yahoo_symbol_for(symbol); !this_listing_only && !us.isEmpty() && us != here)
        listings.append({{}, us, algo_venue(symbol)});
    if (listings.isEmpty()) {
        callback(false, {}, QStringLiteral("no prices of this exchange"));
        return;
    }
    yahoo_request(listings, timeframe, lookback_days, callback);
}

void CandleDataFetcher::yahoo_request(QVector<FetchedBars> listings, const QString& timeframe, int lookback_days,
                                      CandleCallback callback) {
    if (!yahoo_nam_)
        yahoo_nam_ = new QNetworkAccessManager(this);

    const YahooInterval yi = yahoo_interval(timeframe);
    const int max_days = yahoo_max_lookback_days(yi.interval);
    const int days = lookback_days > 0 ? std::min(lookback_days, max_days) : max_days;
    const qint64 period2 = QDateTime::currentSecsSinceEpoch();
    const qint64 period1 = period2 - static_cast<qint64>(days) * 86400;
    // Length of the bars Yahoo sends, before they are merged into the requested ones.
    const int64_t tf_ms =
        static_cast<int64_t>(timeframe_seconds(timeframe_from_string(timeframe))) * 1000 / yi.aggregate;

    const QString url = QString("https://query1.finance.yahoo.com/v8/finance/chart/%1"
                                "?period1=%2&period2=%3&interval=%4&includePrePost=false")
                            .arg(listings.first().ticker)
                            .arg(period1)
                            .arg(period2)
                            .arg(yi.interval);

    QNetworkRequest req{QUrl(url)};
    // Yahoo's chart endpoint 429s detailed browser UA strings (and python-requests),
    // but accepts a bare "Mozilla/5.0" — verified empirically.
    req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    req.setRawHeader("Accept", "application/json");
    // A stalled connection must not hold a scan / backtest / deployment warm-up open
    // forever (every caller blocks its UI state on this callback).
    req.setTransferTimeout(20000);

    QNetworkReply* reply = yahoo_nam_->get(req);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, listings, timeframe, lookback_days, aggregate = yi.aggregate, tf_ms, callback]() {
                reply->deleteLater();
                const QByteArray body = reply->readAll();

                QString failure;
                if (reply->error() != QNetworkReply::NoError) {
                    failure = reply->errorString();
                } else {
                    FetchedBars bars = listings.first();
                    const QJsonObject root = QJsonDocument::fromJson(body).object();
                    bars.as_of_ms = yahoo_as_of_ms(root, QDateTime::currentMSecsSinceEpoch());
                    bars.candles =
                        aggregate_candles(parse_yahoo_chart(root, tf_ms, &failure), aggregate, bars.as_of_ms);
                    if (!bars.candles.isEmpty()) {
                        stamp_session_dates(bars.candles, bars.venue);
                        callback(true, bars, {});
                        return;
                    }
                    if (failure.isEmpty())
                        failure = QStringLiteral("No data");
                }

                // Only a ticker Yahoo does not know there may be meant for another exchange. After a
                // time-out or a rate limit the retry would answer with a different company.
                if (reply->error() == QNetworkReply::ContentNotFoundError) {
                    if (listings.size() > 1) {
                        yahoo_request(listings.mid(1), timeframe, lookback_days, callback);
                        return;
                    }
                    failure = QStringLiteral("%1 is not listed").arg(listings.first().ticker);
                }
                callback(false, {}, failure);
            });
}

} // namespace fincept::algo
