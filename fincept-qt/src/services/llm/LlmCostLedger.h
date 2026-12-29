#pragma once
// LlmCostLedger.h — what the answers of API models cost, per chat and per day. LlmService enters every
// finished answer of every AI feature that asks through it (AI Chat, Quick Chat, Quick Ask, reports,
// workflow nodes). Agents are separate processes with a budget of their own, the Alpha Arena has its own
// client, and Fincept's models cost credits: none of them is in here.
//
// GUI thread only (settings database). Kept as one settings value (LlmCost.h, CostBook).

#include "services/llm/LlmCost.h"

#include <QObject>

namespace fincept::ai_chat {

/// The price list, read once (any thread).
const ModelPrices& model_prices();

class LlmCostLedger : public QObject {
    Q_OBJECT
  public:
    static LlmCostLedger& instance();

    /// One finished answer. `chat` = its chat session, empty when it belongs to none.
    void add(const QString& chat, const AnswerCost& cost);
    /// The chat is being deleted. What it cost stays in the sum of its days.
    void forget_chat(const QString& chat);

    CostSum chat(const QString& id);
    CostSum today();
    /// When the counting began; invalid = nothing has been counted yet.
    QDateTime since();

  signals:
    void changed();

  private:
    LlmCostLedger() = default;
    /// True once the stored book has been read. Until then nothing may be written over it.
    bool load();
    void store();

    CostBook book_;
    bool loaded_ = false;
};

} // namespace fincept::ai_chat
