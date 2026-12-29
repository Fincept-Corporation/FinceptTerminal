#pragma once
// QuantResultLogic.h — what the figures of a quant result allow to be said: in or out of the
// money, a real lead or luck. Header-only, Qt Core only; covered by tests/tst_quant_result_logic.cpp.

#include <QCoreApplication>
#include <QJsonObject>
#include <QString>

namespace fincept::screens::quant_logic {

/// Less than a year of daily returns: every figure "per year" is scaled up from them. Empty from a
/// year on.
inline QString scaled_up_note(int daily_returns) {
    if (daily_returns <= 0 || daily_returns >= 252)
        return {};
    return QCoreApplication::translate("QuantModulePanel",
                                       "The yearly figures are scaled up from %1 daily returns. With less than a year "
                                       "of data a few more days can change them completely.")
        .arg(daily_returns);
}

enum class Moneyness { In, At, Out };

/// At the money: the strike lies within 2 % of the spot price. Otherwise a call is worth exercising
/// above its strike, a put below it.
inline Moneyness option_moneyness(bool is_put, double spot, double strike) {
    if (!(spot > 0) || !(strike > 0))
        return Moneyness::At;
    const double ratio = spot / strike;
    if (ratio >= 0.98 && ratio <= 1.02)
        return Moneyness::At;
    return (ratio > 1.0) != is_put ? Moneyness::In : Moneyness::Out;
}

/// A forecast against its reference on the hold-out window.
enum class Lead {
    Real,     ///< ahead by more than chance
    Chance,   ///< ahead, but as far as luck would bring it
    None,     ///< not ahead
    TooShort, ///< the window is too short to tell
};

/// `test`: baseline_test / member_test of the lab's scripts (beats_by_more_than_chance).
inline Lead lead_of(const QJsonObject& test, const QJsonValue& score, const QJsonValue& reference) {
    if (!score.isDouble() || !reference.isDouble() || score.toDouble() <= reference.toDouble())
        return Lead::None;
    if (!test.value(QStringLiteral("p_value")).isDouble())
        return Lead::TooShort;
    return test.value(QStringLiteral("better")).toBool() ? Lead::Real : Lead::Chance;
}

/// The verdict card: `real` and `none` in the words of the comparison ("BEATS BASELINE", "NO EDGE").
inline QString lead_text(Lead lead, const QString& real, const QString& none) {
    switch (lead) {
        case Lead::Real:
            return real;
        case Lead::Chance:
            return QCoreApplication::translate("QuantModulePanel", "AHEAD, COULD BE LUCK");
        case Lead::TooShort:
            return QCoreApplication::translate("QuantModulePanel", "TOO FEW DAYS TO TELL");
        case Lead::None:
            break;
    }
    return none;
}

/// Why, in one or two sentences; empty when the forecast is not ahead at all.
inline QString lead_reason(Lead lead, const QJsonObject& test) {
    const int horizon = test.value(QStringLiteral("horizon")).toInt(1);
    const int tried = test.value(QStringLiteral("tried")).toInt(1);
    if (lead == Lead::None)
        return {};
    if (lead == Lead::TooShort)
        return QCoreApplication::translate(
                   "QuantModulePanel",
                   "Too few hold-out days to tell skill from luck: %1, at least %2 are needed for returns over %3 "
                   "day(s).")
            .arg(test.value(QStringLiteral("rows")).toInt())
            .arg(test.value(QStringLiteral("rows_needed")).toInt())
            .arg(horizon);
    const double percent = test.value(QStringLiteral("p_value")).toDouble() * 100.0;
    QString out =
        QCoreApplication::translate(
            "QuantModulePanel", "Luck alone would give a lead this large in %1% of cases. It counts as real below %2%.")
            .arg(percent < 0.1 ? QStringLiteral("< 0.1") : QString::number(percent, 'f', percent < 10 ? 1 : 0),
                 QString::number(test.value(QStringLiteral("level")).toDouble(0.05) * 100.0, 'g', 3));
    if (tried > 1)
        out += QLatin1Char(' ') +
               QCoreApplication::translate("QuantModulePanel", "This allows for having picked the best of %1 models.")
                   .arg(tried);
    if (horizon > 1)
        out += QLatin1Char(' ') +
               QCoreApplication::translate("QuantModulePanel", "It also allows for the overlap of the %1-day returns.")
                   .arg(horizon);
    return out;
}

} // namespace fincept::screens::quant_logic
