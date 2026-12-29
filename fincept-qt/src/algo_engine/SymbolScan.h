#pragma once
// SymbolScan — one symbol of a live universe scan: its bars, built from history and quotes, and
// whether the scan's rules have just become true on them. RealtimeScanRunner feeds one per symbol.

#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/CandleAggregator.h"
#include "algo_engine/ConditionEvaluator.h"
#include "algo_engine/RuleReport.h"
#include "algo_engine/ScanRules.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace fincept::algo {

class SymbolScan {
  public:
    struct Rules {
        Rules(const QJsonArray& nodes, const QString& join, const QString& timeframe, int64_t cooldown)
            : conditions(nodes),
              logic(join),
              leaves(report::rule_leaves(nodes)),
              bars_needed(scan::bars_needed(nodes)),
              per_quote(timeframe.compare(QLatin1String("live"), Qt::CaseInsensitive) == 0),
              cooldown_ms(cooldown) {}

        QJsonArray conditions;
        QString logic;
        QVector<QJsonObject> leaves;
        int bars_needed;
        /// The "live" timeframe: a crossing is one between two quotes, as in a deployment. On
        /// every other it is one between two bars, as in the backtest and the one-shot scan.
        bool per_quote;
        int64_t cooldown_ms;
    };

    enum class State {
        Loading,   ///< its history is still being read
        Unpriced,  ///< the exchange is open, and no quote has come yet
        Undecided, ///< a rule has no value: see why()
        Decided,
    };

    SymbolScan(const QString& symbol, const QString& timeframe, int bars, const core::market::Venue* venue)
        : bars_(symbol, timeframe_from_string(effective_bar_timeframe(timeframe)), bars, nullptr, venue),
          venue_(venue) {}

    /// The symbol's history, or why there is none.
    void warm(const QVector<OhlcvCandle>& history, const QString& error, int64_t now_ms) {
        loaded_ = true;
        has_history_ = !history.isEmpty();
        why_ = has_history_ ? QString() : error;
        if (has_history_)
            bars_.warm_from(history, now_ms);
        changed_ = true;
    }

    void quote(double price, double volume, int64_t quote_ms, int64_t now_ms) {
        // A placeholder of 0 or a last trade of another day is no price of now.
        if (!(price > 0) || !quote_time_usable(quote_ms, now_ms))
            return;
        bars_.on_tick(price, volume, quote_ms, now_ms);
        price_ = price;
        changed_ = true;
    }

    /// The comparisons that hold, when the rules have become true since the last call.
    std::optional<QString> new_match(const Rules& rules, int64_t now_ms) {
        if (!changed_)
            return std::nullopt;
        changed_ = false;

        QVector<OhlcvCandle> window = bars_.closed_candles();
        const auto forming = bars_.forming_candle();
        if (forming)
            window.append(*forming);
        // Without its history a symbol waits until its live bars are enough for the rules.
        if (window.isEmpty() || (!has_history_ && window.size() < rules.bars_needed)) {
            state_ = loaded_ ? State::Undecided : State::Loading;
            return std::nullopt;
        }
        // While the exchange trades, closed bars alone are the past.
        if (!forming && regular_session_open(venue_, now_ms)) {
            state_ = State::Unpriced;
            return std::nullopt;
        }
        if (!(price_ > 0))
            price_ = window.last().close;

        QVector<OhlcvCandle> before; // the window at the quote before
        if (rules.per_quote && seen_) {
            const auto end = std::find_if(window.cbegin(), window.cend(),
                                          [this](const OhlcvCandle& bar) { return bar.open_time >= seen_->open_time; });
            before = window.first(end - window.cbegin());
            before.append(*seen_);
        }
        seen_ = window.last();

        const auto* previous = before.isEmpty() ? nullptr : &before;
        const auto result = ConditionEvaluator::evaluate_group(rules.conditions, rules.logic, window, false, previous);
        state_ = result.unknown ? State::Undecided : State::Decided;
        why_ = report::undecided_reason(result);
        if (!gate_.fires(result, now_ms, rules.cooldown_ms))
            return std::nullopt;
        const auto all = ConditionEvaluator::evaluate_group(rules.conditions, rules.logic, window, true, previous);
        return report::holding_texts(rules.leaves, all).join(QStringLiteral(" & "));
    }

    double price() const { return price_; }
    State state() const { return state_; }
    const QString& why() const { return why_; }

  private:
    CandleAggregator bars_;
    const core::market::Venue* venue_;
    scan::MatchGate gate_;
    std::optional<OhlcvCandle> seen_; // last bar of the window at the last evaluation
    double price_ = 0;
    bool loaded_ = false;
    bool has_history_ = false;
    bool changed_ = false; // since the last evaluation
    State state_ = State::Loading;
    QString why_;
};

} // namespace fincept::algo
