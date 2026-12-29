// src/services/backtesting/BacktestBrokerData.h
//
// Pre-fetches historical OHLC for a backtest from the first active Indian broker
// (via IBroker::get_history) and returns it as a JSON candle map for injection
// into the Python backtest providers. Runs the broker I/O on a worker thread.
// Only symbols of the broker's own exchanges are asked for (RELIANCE.NS, BSE:TCS, NFO:...):
// a bare name is a US share here, and HAL of New York is another company than HAL of Mumbai.
#pragma once

#include "trading/TradingTypes.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

#include <functional>

namespace fincept::services::backtest {

/// A broker's bars as the engines read them: [{t,o,h,l,c,v}, ...]. `t` = the start of the bar on the
/// exchange's clock, in seconds; a daily bar's is the midnight of its session.
inline QJsonArray bt_engine_bars(const QVector<trading::BrokerCandle>& candles, bool daily, const QTimeZone& zone) {
    QJsonArray bars;
    for (const auto& c : candles) {
        const QDateTime start = QDateTime::fromMSecsSinceEpoch(c.timestamp, zone);
        const QTime clock = daily ? QTime(0, 0) : start.time();
        bars.append(QJsonObject{{"t", QDateTime(start.date(), clock, QTimeZone::UTC).toSecsSinceEpoch()},
                                {"o", c.open},
                                {"h", c.high},
                                {"l", c.low},
                                {"c", c.close},
                                {"v", c.volume}});
    }
    return bars;
}

class BacktestBrokerData {
  public:
    /// `candles`: {symbol as it was given: bt_engine_bars()}. `errors`: {symbol: why the broker has no
    /// bars of it}, for the others that are listed there. Both are empty without a broker or when it
    /// trades none of the symbols. `cb` is invoked on `context`'s thread.
    using Callback = std::function<void(QJsonObject candles, QJsonObject errors, QString broker_id)>;

    /// Non-blocking; call on the GUI thread. Fetches on a worker thread, then marshals `cb` onto `context`.
    static void fetch(QObject* context, const QStringList& symbols, const QString& start_date, const QString& end_date,
                      const QString& interval, Callback cb);

    /// True when at least one *active* account belongs to an Indian broker.
    static bool has_active_indian_broker();
};

} // namespace fincept::services::backtest
