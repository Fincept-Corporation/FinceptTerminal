#pragma once
// LlmReplyEnd.h — why a provider ended a reply, read from the stop field of each API.
//
// A reply that ran into the output limit arrives as a normal HTTP 200 with normal text; only
// this field says it is incomplete. Thinking counts toward the limit, so a reasoning model can
// even spend all of it before the first word of the answer. Pure (Qt Core only); covered by
// tests/tst_llm_reply_end.cpp.

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLatin1String>
#include <QSet>
#include <QString>
#include <QStringList>

namespace fincept::ai_chat {

enum class ReplyEnd {
    Unknown,      ///< no stop field, or a value not listed below
    Complete,     ///< the model finished
    ToolCalls,    ///< it stopped to call tools
    OutputLimit,  ///< cut off: the reply (thinking included) used up its output limit
    ContextLimit, ///< cut off: conversation and reply no longer fit the model's context
    Filtered,     ///< declined by the model or blocked by the provider's content filter
    Interrupted,  ///< the provider stopped early for a reason of its own (overload, abort, …)
};

/// The provider's own word for why the reply ended, from a complete response body or from one
/// event of a stream. Empty when it carries none (every stream event but the closing one).
inline QString reply_stop_reason(const QJsonObject& body) {
    // OpenAI-compatible: choices[0].finish_reason (null until the last chunk).
    const QJsonArray choices = body.value(QLatin1String("choices")).toArray();
    if (!choices.isEmpty())
        return choices.first().toObject().value(QLatin1String("finish_reason")).toString();
    // Gemini: candidates[0].finishReason. A blocked prompt has no candidate at all.
    const QJsonArray candidates = body.value(QLatin1String("candidates")).toArray();
    if (!candidates.isEmpty())
        return candidates.first().toObject().value(QLatin1String("finishReason")).toString();
    const QString blocked =
        body.value(QLatin1String("promptFeedback")).toObject().value(QLatin1String("blockReason")).toString();
    if (!blocked.isEmpty())
        return QStringLiteral("prompt_blocked: ") + blocked;
    // Anthropic: the message's stop_reason; in a stream, the message_delta event's.
    const QString direct = body.value(QLatin1String("stop_reason")).toString();
    return direct.isEmpty()
               ? body.value(QLatin1String("delta")).toObject().value(QLatin1String("stop_reason")).toString()
               : direct;
}

/// The documented values of OpenAI-compatible APIs, Anthropic and Gemini.
inline ReplyEnd classify_stop_reason(const QString& stop_reason) {
    const QString r = stop_reason.trimmed().toLower();
    static const QSet<QString> complete = {QStringLiteral("stop"), QStringLiteral("end_turn"),
                                           QStringLiteral("stop_sequence")};
    static const QSet<QString> tools = {QStringLiteral("tool_calls"), QStringLiteral("tool_use"),
                                        QStringLiteral("function_call")};
    static const QSet<QString> output = {QStringLiteral("length"), QStringLiteral("max_tokens"),
                                         QStringLiteral("max_output_tokens"), QStringLiteral("continuation")};
    static const QSet<QString> context = {QStringLiteral("model_context_window_exceeded"),
                                          QStringLiteral("model_length")};
    static const QSet<QString> filtered = {
        QStringLiteral("content_filter"),     QStringLiteral("refusal"),    QStringLiteral("safety"),
        QStringLiteral("recitation"),         QStringLiteral("blocklist"),  QStringLiteral("spii"),
        QStringLiteral("prohibited_content"), QStringLiteral("escalation"), QStringLiteral("pup_limited_disabled"),
        QStringLiteral("image_safety"),       QStringLiteral("sensitive"),  QStringLiteral("language")};
    static const QSet<QString> interrupted = {QStringLiteral("insufficient_system_resource"),
                                              QStringLiteral("aborted"),
                                              QStringLiteral("abort"),
                                              QStringLiteral("error"),
                                              QStringLiteral("network_error"),
                                              QStringLiteral("schema_enforcement_failed"),
                                              QStringLiteral("pause_turn"),
                                              QStringLiteral("malformed_function_call"),
                                              QStringLiteral("malformed_response"),
                                              QStringLiteral("unexpected_tool_call"),
                                              QStringLiteral("too_many_tool_calls"),
                                              QStringLiteral("missing_thought_signature"),
                                              QStringLiteral("other")};
    if (complete.contains(r))
        return ReplyEnd::Complete;
    if (tools.contains(r))
        return ReplyEnd::ToolCalls;
    if (output.contains(r))
        return ReplyEnd::OutputLimit;
    if (context.contains(r))
        return ReplyEnd::ContextLimit;
    if (filtered.contains(r) || r.startsWith(QLatin1String("prompt_blocked")))
        return ReplyEnd::Filtered;
    if (interrupted.contains(r))
        return ReplyEnd::Interrupted;
    return ReplyEnd::Unknown;
}

/// The text stops short of what the model was going to say.
inline bool reply_is_partial(ReplyEnd end) {
    return end == ReplyEnd::OutputLimit || end == ReplyEnd::ContextLimit || end == ReplyEnd::Filtered ||
           end == ReplyEnd::Interrupted;
}

/// Asking the model to go on can produce the rest. (Not after a content filter.)
inline bool reply_can_continue(ReplyEnd end) {
    return end == ReplyEnd::OutputLimit || end == ReplyEnd::Interrupted;
}

/// For the user: why the text above is not the whole reply. Empty when it is.
/// `output_limit` is the limit the request was sent with, in tokens; 0 = the model's own.
inline QString reply_end_notice(ReplyEnd end, const QString& stop_reason, int output_limit) {
    switch (end) {
        case ReplyEnd::OutputLimit:
            return output_limit > 0
                       ? QCoreApplication::translate("LlmReplyEnd",
                                                     "This reply is cut off. It used up the limit of %L1 tokens per "
                                                     "reply, which includes the model's thinking.")
                             .arg(output_limit)
                       : QCoreApplication::translate("LlmReplyEnd",
                                                     "This reply is cut off. It reached the longest reply this model "
                                                     "gives.");
        case ReplyEnd::ContextLimit:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "This reply is cut off. The conversation is now too long for this "
                                               "model. Start a new chat to go on.");
        case ReplyEnd::Filtered:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "The provider stopped this reply, so it is not complete (reason given: "
                                               "%1).")
                .arg(stop_reason);
        case ReplyEnd::Interrupted:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "The provider ended this reply early, so it is not complete (reason "
                                               "given: %1).")
                .arg(stop_reason);
        case ReplyEnd::Unknown:
        case ReplyEnd::Complete:
        case ReplyEnd::ToolCalls:
            break;
    }
    return {};
}

/// For the user: why there is no reply text at all.
inline QString empty_reply_error(ReplyEnd end, const QString& stop_reason, int output_limit) {
    switch (end) {
        case ReplyEnd::OutputLimit:
            return output_limit > 0
                       ? QCoreApplication::translate("LlmReplyEnd",
                                                     "The model used up its limit of %L1 tokens while thinking, before "
                                                     "it wrote an answer. Raise Max Tokens in the LLM settings, or ask "
                                                     "for less at once.")
                             .arg(output_limit)
                       : QCoreApplication::translate("LlmReplyEnd",
                                                     "The model reached its longest reply while thinking, before it "
                                                     "wrote an answer. Ask for less at once.");
        case ReplyEnd::ContextLimit:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "The conversation is too long for this model, so it gave no answer. "
                                               "Start a new chat, or choose a model with a larger context.");
        case ReplyEnd::Filtered:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "The model or its provider declined to answer (reason given: %1).")
                .arg(stop_reason);
        case ReplyEnd::Interrupted:
            return QCoreApplication::translate("LlmReplyEnd",
                                               "The provider stopped before the model wrote an answer (reason given: "
                                               "%1). Please try again.")
                .arg(stop_reason);
        case ReplyEnd::Unknown:
        case ReplyEnd::Complete:
        case ReplyEnd::ToolCalls:
            break;
    }
    return QCoreApplication::translate("LlmReplyEnd", "The model returned an empty reply. Please try again.");
}

/// The text of a reply that is not whole, with a visible mark at its end. Once the text is
/// stored, copied or sent back to the model with the chat, the mark is all that still says so.
inline QString mark_cut_off(const QString& text) {
    // An open code block is closed first, or the mark would become part of the code. Fences
    // as Markdown has them: at most three spaces before the opening one.
    QString fence;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QString t = line.trimmed();
        if (t.isEmpty() || (t.front() != QLatin1Char('`') && t.front() != QLatin1Char('~')))
            continue;
        qsizetype run = 0;
        while (run < t.size() && t.at(run) == t.front())
            ++run;
        if (!fence.isEmpty()) {
            if (t.front() == fence.front() && run >= fence.size() && run == t.size())
                fence.clear();
        } else if (run >= 3 && line.indexOf(t.front()) <= 3 && t.indexOf(QLatin1Char('`'), run) < 0) {
            fence = t.left(run);
        }
    }
    QString out = text;
    if (!fence.isEmpty())
        out += QLatin1Char('\n') + fence;
    return out + QStringLiteral("\n\n*(") + QCoreApplication::translate("LlmReplyEnd", "cut off") +
           QStringLiteral(")*");
}

/// The message CONTINUE sends for a reply that was cut off (reply_can_continue).
inline QString continue_request() {
    return QCoreApplication::translate("LlmReplyEnd",
                                       "Continue exactly where your last reply stopped. Do not repeat what you "
                                       "already wrote.");
}

} // namespace fincept::ai_chat
