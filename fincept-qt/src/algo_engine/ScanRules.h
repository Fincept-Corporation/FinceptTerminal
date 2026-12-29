#pragma once
// ScanRules — what the one-shot scanner, the background watches and the live universe scan have in
// common: how much history their rules need, which exchange their symbols are read on, and when a
// match is a new one.

#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/RuleReport.h"
#include "services/algo_trading/AlgoRuleLogic.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fincept::algo::scan {

/// Bars without which the slowest of these rules has no value yet. (A crossing of a bare price takes
/// one more, which the evaluator says itself.)
inline int bars_needed(const QJsonArray& conditions) {
    return services::algo::rules::warmup_bars(conditions, {}, 2);
}

/// Bars to evaluate them on. Averages that weigh old bars (EMA, RSI, ATR) go on changing long after
/// their first value: with too few bars a scan and a chart disagree. VWAP adds up from the session's
/// open, so it takes the whole session.
inline int history_bars(const QJsonArray& conditions) {
    const auto leaves = report::rule_leaves(conditions);
    const bool vwap = std::any_of(leaves.cbegin(), leaves.cend(), [](const QJsonObject& leaf) {
        return leaf.value(QStringLiteral("indicator")).toString() == QLatin1String("VWAP") ||
               (leaf.value(QStringLiteral("compare_mode")).toString() == QLatin1String("indicator") &&
                leaf.value(QStringLiteral("compare_indicator")).toString() == QLatin1String("VWAP"));
    });
    return std::max(bars_needed(conditions), vwap ? 500 : 250);
}

/// Calendar days that hold `bars` bars on any exchange: the shortest trading days have four hours,
/// and weekends and holidays have none.
inline int history_days(int bars, const QString& timeframe) {
    const int bar_s = bar_seconds_for(timeframe);
    const double per_day = bar_s < 86400 ? std::max(1, 4 * 3600 / bar_s) : 86400.0 / bar_s;
    return static_cast<int>(std::ceil(std::ceil(bars / per_day) * 1.5)) + 4;
}

/// The exchange a stored scan names for its bare symbols: the market it covers, or the one of the
/// list they came from. Empty = none was given; they are then read where the account usually trades.
inline QString named_exchange(const QString& universe, const QJsonObject& actions) {
    if (universe.size() > 3 && universe.endsWith(QLatin1String("_EQ")))
        return universe.chopped(3);
    if (universe == QLatin1String("NIFTY50"))
        return QStringLiteral("NSE");
    return actions.value(QStringLiteral("exchange")).toString();
}

/// Reports a match once: when the rules become true, and at most every `cooldown_ms`.
struct MatchGate {
    bool armed = true;
    int64_t last_fired_ms = 0;

    bool fires(const GroupEvalResult& result, int64_t now_ms, int64_t cooldown_ms) {
        if (result.unknown)
            return false; // missing data changes nothing
        if (!result.triggered) {
            armed = true;
            return false;
        }
        if (!armed || now_ms - last_fired_ms < cooldown_ms)
            return false;
        armed = false;
        last_fired_ms = now_ms;
        return true;
    }
};

/// How many symbols of a scan have an answer, and what the others wait for. A symbol the rules cannot
/// be decided on never matches, which looks like "no match" unless the scan says so.
struct Coverage {
    int decided = 0;
    int elsewhere = 0; ///< not traded at the scan's broker
    int loading = 0;   ///< history still being read
    int unpriced = 0;  ///< the exchange is open, and no quote has come yet
    int undecided = 0; ///< no bars, or a rule without a value on them
    QString why;       ///< of the first undecided one

    int total() const { return decided + elsewhere + loading + unpriced + undecided; }
    bool complete() const { return decided == total(); }
    bool operator==(const Coverage&) const = default;
};

/// "47 of 50 symbols evaluated · 2 without a live price · 1 without an answer (INFY: SMA: ...)"
inline QString coverage_text(const Coverage& c) {
    QStringList parts{
        QCoreApplication::translate("fincept::algo::scan", "%1 of %2 symbols evaluated").arg(c.decided).arg(c.total())};
    if (c.loading > 0)
        parts << QCoreApplication::translate("fincept::algo::scan", "%1 loading history").arg(c.loading);
    if (c.unpriced > 0)
        parts << QCoreApplication::translate("fincept::algo::scan", "%1 without a live price").arg(c.unpriced);
    if (c.elsewhere > 0)
        parts << QCoreApplication::translate("fincept::algo::scan", "%1 not traded at this broker").arg(c.elsewhere);
    if (c.undecided > 0)
        parts << QCoreApplication::translate("fincept::algo::scan", "%1 without an answer (%2)")
                     .arg(c.undecided)
                     .arg(c.why);
    return parts.join(QStringLiteral(" · "));
}

} // namespace fincept::algo::scan
