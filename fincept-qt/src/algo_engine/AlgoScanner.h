// src/algo_engine/AlgoScanner.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/CandleDataFetcher.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>

namespace fincept::algo {

class AlgoScanner : public QObject {
    Q_OBJECT
  public:
    static AlgoScanner& instance();

    /// Result (scan_complete): {success, requested, total_scanned (symbols whose rules had an
    /// answer), condition_count (LEAF rules), matches: [{symbol, exchange (venue id of the
    /// listing), price, prev_close, change_pct, bar_time, spark: [closes],
    /// bias: bullish|bearish|neutral, matched, conditions: [{text (the rule as written),
    /// indicator, field, operator, value, value_moves (it is another indicator's, this bar's),
    /// computed, met (it holds), negated (it stands under a NOT), bias, bias_reason, error}]}],
    /// errors: [{error}] (one per symbol without an answer)}.
    /// `exchange_hint`, `this_listing_only`: see CandleDataFetcher::fetch.
    void scan(const QJsonArray& conditions, const QStringList& symbols, const QString& timeframe, int lookback_days,
              const QString& logic, DataSource source = DataSource::Auto, const QString& broker_id = {},
              const QString& account_id = {}, const QString& exchange_hint = {}, bool this_listing_only = false);

  signals:
    void scan_complete(const QJsonObject& result);
    void scan_error(const QString& error);

  private:
    AlgoScanner() = default;
    Q_DISABLE_COPY(AlgoScanner)
};

} // namespace fincept::algo
