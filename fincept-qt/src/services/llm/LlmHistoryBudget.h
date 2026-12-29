#pragma once
// LlmHistoryBudget.h — how much of a conversation goes out with a request.
//
// The whole conversation is re-posted every time, so a long chat eventually no longer fits
// the model. The oldest turns are then left out, and the user is told. Pure (Qt Core only);
// covered by tests/tst_llm_reply_end.cpp.

#include <QCoreApplication>
#include <QString>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace fincept::ai_chat {

/// One turn, reduced to what the budget needs.
struct HistoryTurnSize {
    enum class Role { System, User, Assistant };
    Role role = Role::User;
    qsizetype size = 0; ///< characters or tokens, whichever the budget counts
};

/// Rough number of tokens in a text, on the high side: 3.5 characters per token for Latin
/// script (JSON and code included), one per character for other scripts such as Chinese.
inline qsizetype approx_tokens(const QString& text) {
    qsizetype latin = 0;
    for (const QChar c : text)
        if (c.unicode() < 0x250)
            ++latin;
    return (latin * 2 + 6) / 7 + (text.size() - latin);
}

/// Index of the first turn to send, the oldest being left out until the rest fits `budget`.
/// Leading system messages are always sent and count toward it; when nothing has to go, the
/// result is their number. What is sent opens on a user turn: Anthropic and Gemini refuse a
/// conversation that starts with the assistant. `keep_newest`: send the latest turn even when
/// it is over the budget on its own.
inline std::size_t history_keep_from(const std::vector<HistoryTurnSize>& turns, qsizetype budget, bool keep_newest) {
    std::size_t first_turn = 0;
    qsizetype used = 0;
    while (first_turn < turns.size() && turns[first_turn].role == HistoryTurnSize::Role::System)
        used += turns[first_turn++].size;
    qsizetype total = used;
    for (std::size_t i = first_turn; i < turns.size(); ++i)
        total += turns[i].size;
    if (total <= budget)
        return first_turn;

    std::size_t keep_from = turns.size();
    while (keep_from > first_turn) {
        const qsizetype size = turns[keep_from - 1].size;
        const bool newest = keep_from == turns.size();
        if (used + size > budget && !(newest && keep_newest))
            break;
        used += size;
        --keep_from;
    }
    while (keep_from < turns.size() && turns[keep_from].role == HistoryTurnSize::Role::Assistant)
        ++keep_from;
    return keep_from;
}

/// A request to a model whose context is known (a local one), all in tokens.
struct ContextFit {
    std::size_t keep_from = 0; ///< see history_keep_from
    qsizetype needed = 0;      ///< what the request itself takes, without earlier turns
    bool request_fits = true;  ///< `needed` is within the context
};

/// Fit the history between what is always sent (`fixed`: instructions, tools, the message) and
/// the room the reply needs: the user's own limit, else a quarter of the context, and never
/// more than half of it.
inline ContextFit fit_history_to_context(const std::vector<HistoryTurnSize>& turns, qsizetype fixed, int context,
                                         int user_reply_limit) {
    // Role markers and separators around each message.
    constexpr qsizetype kPerMessage = 6;
    std::vector<HistoryTurnSize> padded = turns;
    for (HistoryTurnSize& t : padded)
        t.size += kPerMessage;
    ContextFit fit;
    fit.needed = fixed + 2 * kPerMessage;
    fit.request_fits = fit.needed < context;
    const int reply = std::min(user_reply_limit > 0 ? user_reply_limit : context / 4, context / 2);
    const qsizetype room = std::max<qsizetype>(0, context - fit.needed - reply);
    fit.keep_from = history_keep_from(padded, room, /*keep_newest=*/false);
    return fit;
}

/// For the user: `dropped` older messages of the chat were not sent. Empty for none.
inline QString history_dropped_notice(int dropped) {
    if (dropped <= 0)
        return {};
    if (dropped == 1)
        return QCoreApplication::translate("LlmHistoryBudget",
                                           "The oldest message of this chat was not sent: the conversation is too long "
                                           "for this model, so it no longer knows what that message said.");
    return QCoreApplication::translate(
               "LlmHistoryBudget", "The %L1 oldest messages of this chat were not sent: the conversation is too long "
                                   "for this model, so it no longer knows what they said.")
        .arg(dropped);
}

/// A notice without its figures. A long chat leaves out a little more with every question:
/// two notices that differ only in numbers say the same thing, and are shown once.
inline QString notice_without_figures(const QString& notice) {
    QString letters;
    for (const QChar c : notice)
        if (c.isLetter())
            letters.append(c);
    return letters;
}

/// For the user: this request alone is more than a local model's context holds.
inline QString context_too_small_notice(int context, qsizetype needed, bool tools_on) {
    const QString text =
        tools_on ? QCoreApplication::translate(
                       "LlmHistoryBudget",
                       "Ollama runs this model with room for %L1 tokens, and this request needs about %L2 before any "
                       "reply. Ollama cuts off what does not fit, so the answer may have missed part of it. Raise the "
                       "context length in Ollama, or switch the tools off.")
                 : QCoreApplication::translate(
                       "LlmHistoryBudget",
                       "Ollama runs this model with room for %L1 tokens, and this request needs about %L2 before any "
                       "reply. Ollama cuts off what does not fit, so the answer may have missed part of it. Raise the "
                       "context length in Ollama.");
    return text.arg(context).arg(needed);
}

} // namespace fincept::ai_chat
