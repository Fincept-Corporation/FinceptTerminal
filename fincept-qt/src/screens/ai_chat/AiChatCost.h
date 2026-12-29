#pragma once
// AiChatCost.h — what an answer, a chat and a day cost, as the chat says it. The figures are
// LlmCostLedger's; what is not known is said, never shown as zero.

#include "services/llm/LlmCost.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

namespace fincept::screens::aichat {

/// "$0.0123", "≥ $0.0123" when a part of the cost is not known.
inline QString cost_amount(double usd, bool partial = false) {
    namespace fmt = fincept::ui::formatting;
    const bool tiny = usd > 0 && usd < 0.00005; // a short question to a small model: not nothing
    if (partial)
        return QStringLiteral("≥ ") + fmt::vendor_cost(tiny ? 0.0 : usd, usd < 1 ? 4 : 2);
    if (tiny)
        return QStringLiteral("< ") + fmt::vendor_cost(0.0001, 4);
    return fmt::vendor_cost(usd, usd > 0 && usd < 1 ? 4 : 2);
}

struct CostView {
    QString text; ///< empty: nothing was asked that costs dollars
    QString tip;
};

inline QString cost_text(const ai_chat::CostSum& sum) {
    if (sum.answers == 0)
        return {};
    if (!sum.known())
        return QCoreApplication::translate("AiChatCost", "not known");
    return cost_amount(sum.usd, !sum.whole());
}

namespace cost_detail {

inline void explain(QStringList& lines, const ai_chat::CostSum& sum, const QDate& prices_of) {
    if (sum.known() && prices_of.isValid())
        lines << QCoreApplication::translate("AiChatCost",
                                             "Tokens as the provider reported them, at its list price of %1. "
                                             "Discounts, free quotas and taxes are not included. An agent harness "
                                             "reports its own cost.")
                     .arg(ui::formatting::calendar_date(prices_of));
    if (!sum.whole())
        lines << QCoreApplication::translate("AiChatCost",
                                             "Answers whose cost is not known, or only in part: %1. The model is not "
                                             "in the price list, the provider did not report the tokens, or a request "
                                             "was given up half-way.")
                     .arg(sum.partial + sum.unknown);
}

} // namespace cost_detail

/// `uncounted`: the chat has answers from before `since`, when the counting began.
inline CostView chat_cost_view(ai_chat::CostSum sum, bool uncounted, const QDateTime& since, const QDate& prices_of) {
    CostView v;
    QStringList lines;
    if (sum.answers > 0) {
        lines << QCoreApplication::translate("AiChatCost", "This chat: %1. Answers counted: %2.")
                     .arg(cost_text(sum), QString::number(sum.answers));
        cost_detail::explain(lines, sum, prices_of);
    }
    if (uncounted) {
        lines << (since.isValid()
                      ? QCoreApplication::translate("AiChatCost", "Answers from before %1 were not counted.")
                            .arg(ui::formatting::date_time(since))
                      : QCoreApplication::translate("AiChatCost", "The answers of this chat were not counted."));
        sum.add(ai_chat::AnswerCost{});
    }
    v.text = cost_text(sum);
    v.tip = lines.join(QLatin1Char('\n'));
    return v;
}

inline CostView day_cost_view(const ai_chat::CostSum& sum, const QDate& prices_of) {
    CostView v;
    v.text = cost_text(sum);
    if (v.text.isEmpty())
        return v;
    QStringList lines;
    lines << QCoreApplication::translate("AiChatCost", "Today: %1. Answers counted: %2.")
                 .arg(v.text, QString::number(sum.answers))
          << QCoreApplication::translate("AiChatCost",
                                         "AI Chat, Quick Chat, Quick Ask, reports and workflows with your own API "
                                         "keys. Agents and the Alpha Arena are not included.");
    cost_detail::explain(lines, sum, prices_of);
    v.tip = lines.join(QLatin1Char('\n'));
    return v;
}

/// Whether the answers of a provider cost dollars: Fincept's cost credits, a model on this computer nothing.
inline bool costs_dollars(const QString& provider) {
    return !provider.isEmpty() && provider != QLatin1String("fincept") && !ai_chat::ModelPrices::is_local(provider);
}

} // namespace fincept::screens::aichat
