// src/algo_engine/AlgoScanner.cpp
#include "algo_engine/AlgoScanner.h"

#include "algo_engine/AlgoMarket.h"
#include "algo_engine/ConditionEvaluator.h"
#include "algo_engine/RuleReport.h"
#include "algo_engine/ScanRules.h"
#include "algo_engine/ScanSignal.h"
#include "core/logging/Logger.h"

#include <QJsonDocument>

#include <algorithm>
#include <cmath>

namespace fincept::algo {

namespace {

QString scanner_bias_key(scan_signal::Bias b) {
    switch (b) {
    case scan_signal::Bias::Bullish:
        return QStringLiteral("bullish");
    case scan_signal::Bias::Bearish:
        return QStringLiteral("bearish");
    case scan_signal::Bias::Neutral:
        break;
    }
    return QStringLiteral("neutral");
}

} // namespace

AlgoScanner& AlgoScanner::instance() {
    static AlgoScanner s;
    return s;
}

void AlgoScanner::scan(const QJsonArray& conditions, const QStringList& symbols, const QString& timeframe,
                       int lookback_days, const QString& logic, DataSource source, const QString& broker_id,
                       const QString& account_id, const QString& exchange_hint, bool this_listing_only) {
    if (conditions.isEmpty()) {
        emit scan_error(QStringLiteral("No conditions provided"));
        return;
    }
    if (symbols.isEmpty()) {
        emit scan_error(QStringLiteral("No symbols provided"));
        return;
    }

    LOG_DEBUG("AlgoScanner",
              QString("Scanning %1 symbols via %2").arg(symbols.size()).arg(data_source_to_string(source)));

    const QVector<QJsonObject> leaves = report::rule_leaves(conditions);

    // The rules are evaluated on the latest bar, but every indicator needs history
    // behind it, whatever range was asked for.
    lookback_days = std::max(lookback_days, scan::history_days(scan::history_bars(conditions), timeframe));

    CandleDataFetcher::instance().fetch_multi(
        symbols, timeframe, lookback_days, source, broker_id, account_id,
        [this, conditions, logic, leaves](const QHash<QString, FetchedBars>& data,
                                          const QMap<QString, QString>& fetch_errors) {
            QJsonArray matches_arr;
            QStringList all_errors;
            for (auto it = fetch_errors.begin(); it != fetch_errors.end(); ++it)
                all_errors.append(QStringLiteral("%1: %2").arg(it.key(), it.value()));
            int scanned = 0;

            for (auto it = data.begin(); it != data.end(); ++it) {
                const auto& candles = it.value().candles;
                // full_details: every rule with its met flag (OR logic short-circuited
                // after the first hit, AND exported only up to evaluation order).
                const auto eval = ConditionEvaluator::evaluate_group(conditions, logic, candles, /*full_details*/ true);
                if (eval.unknown) {
                    // Neither a match nor a "no": the rules have no value on these bars.
                    all_errors.append(QStringLiteral("%1: %2").arg(it.key(), report::undecided_reason(eval)));
                    continue;
                }
                scanned++;
                if (!eval.triggered)
                    continue;

                QJsonObject mo;
                mo["symbol"] = it.key();
                mo["exchange"] = venue_id_of(it.value().venue);
                const OhlcvCandle& last = candles.last();
                mo["price"] = last.close;
                mo["bar_time"] = static_cast<double>(last.open_time);
                // Change vs the previous SESSION's last close (exchange trading date),
                // whatever the bar size.
                double prev_close = std::nan("");
                for (int i = candles.size() - 2; i >= 0; --i) {
                    if (candles[i].session_date != last.session_date || last.session_date == 0) {
                        prev_close = candles[i].close;
                        break;
                    }
                }
                if (std::isfinite(prev_close) && prev_close > 0) {
                    mo["prev_close"] = prev_close;
                    mo["change_pct"] = (last.close / prev_close - 1.0) * 100.0;
                }
                QJsonArray spark;
                for (int i = std::max(0, static_cast<int>(candles.size()) - 60); i < candles.size(); ++i)
                    spark.append(candles[i].close);
                mo["spark"] = spark;

                // Rule details with their original definitions (for the direction).
                const bool aligned = eval.details.size() == leaves.size();
                QJsonArray conds, matched_defs;
                int matched = 0;
                for (int i = 0; i < eval.details.size(); ++i) {
                    const auto& d = eval.details[i];
                    QJsonObject def = aligned ? leaves[i] : QJsonObject{};
                    if (def.isEmpty()) {
                        def["indicator"] = d.indicator;
                        def["field"] = d.field;
                        def["operator"] = d.op;
                        def["value"] = d.target_value;
                    }
                    const auto rb = scan_signal::classify(def);
                    QJsonObject co;
                    co["text"] = report::leaf_text(def, d.negated);
                    co["indicator"] = d.indicator;
                    co["field"] = d.field;
                    co["operator"] = d.op;
                    co["value"] =
                        std::isfinite(d.target_value) ? QJsonValue(d.target_value) : QJsonValue(QJsonValue::Null);
                    co["value_moves"] = def.value("compare_mode").toString() == QLatin1String("indicator");
                    co["computed"] = std::isfinite(d.computed_value) ? QJsonValue(d.computed_value)
                                                                     : QJsonValue(QJsonValue::Null);
                    const bool holds = report::holds(d);
                    co["met"] = holds; // does THIS rule hold (OR groups match on one)
                    co["negated"] = d.negated;
                    co["bias"] = scanner_bias_key(d.negated ? scan_signal::Bias::Neutral : rb.bias);
                    co["bias_reason"] = d.negated ? QString() : rb.reason;
                    if (!d.error.isEmpty())
                        co["error"] = d.error;
                    conds.append(co);
                    if (holds) {
                        ++matched;
                        if (!d.negated) // "not oversold" says nothing about the direction
                            matched_defs.append(def);
                    }
                }
                mo["conditions"] = conds;
                mo["matched"] = matched;
                mo["bias"] = scanner_bias_key(scan_signal::combine(matched_defs));
                matches_arr.append(mo);
            }

            QJsonObject out;
            out["success"] = true;
            out["total_scanned"] = scanned; // decided one way or the other
            out["requested"] = static_cast<int>(data.size() + fetch_errors.size());
            // Leaf rules, not top-level nodes: a nested group counted as ONE condition,
            // so "2/3 matched" could not be compared with the per-rule columns.
            out["condition_count"] = static_cast<int>(leaves.size());
            out["matches"] = matches_arr;

            QJsonArray err_arr;
            for (const auto& e : all_errors) {
                QJsonObject eo;
                eo["error"] = e;
                err_arr.append(eo);
            }
            out["errors"] = err_arr;

            emit scan_complete(out);
            LOG_DEBUG("AlgoScanner",
                      QString("Scan done: %1 matches / %2 scanned").arg(matches_arr.size()).arg(scanned));
        },
        exchange_hint, this_listing_only);
}

} // namespace fincept::algo
