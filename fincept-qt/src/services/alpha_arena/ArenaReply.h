#pragma once
// ArenaReply — the pure parts of one arena decision over HTTP: how long a model may take, how
// much it may write, the request body in its provider's form, and the reply read back.
// Header-only, no network: tests/tst_arena_reply.cpp. ArenaLlmClient does the sending.

#include "services/llm/LlmContentExtractors.h"
#include "services/llm/LlmReplyEnd.h"
#include "services/llm/ModelCatalog.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>

namespace fincept::arena {

/// Longest reply asked for when the user set no limit for the model, in tokens. A decision is a
/// few hundred tokens, but thinking counts toward the limit and many models always think. There
/// is a limit at all because rounds run unattended, for days.
inline constexpr int kArenaReplyTokens = 16000;

/// Time for one decision. Thinking takes minutes, yet the answer should be there before the next
/// round is due: a round that is still running makes the next one wait.
inline int arena_decision_timeout_ms(int cadence_seconds) {
    return std::clamp(cadence_seconds - 30, 60, 300) * 1000;
}

/// Time for the one repair of a reply that could not be read: what the first try left over.
inline int arena_repair_timeout_ms(int cadence_seconds, qint64 first_try_ms) {
    const qint64 left = arena_decision_timeout_ms(cadence_seconds) - first_try_ms;
    return static_cast<int>(std::max<qint64>(left, 60000));
}

struct ArenaLlmRequest {
    QString provider, model_id, api_key, base_url, system_prompt, user_prompt;
    int max_tokens = kArenaReplyTokens; // the user's own limit for the model, when there is one
    int timeout_ms = 60000;
};

struct ArenaLlmResult {
    QString content, error;
    /// Set when the reply stopped short of its end: why, for the user, and the provider's own
    /// word for it. `content` is then what had arrived.
    QString partial, stop_reason;
    int prompt_tokens = 0, completion_tokens = 0; // thinking counts as completion
    qint64 latency_ms = 0;
    bool success = false;
};

/// The body of a decision request.
inline QByteArray arena_request_body(const ArenaLlmRequest& req) {
    using fincept::ai_chat::ModelCatalog;
    const QString p = req.provider.toLower();
    const auto limit = [&]() { return ModelCatalog::reply_limit(p, req.model_id, req.max_tokens, /*streamed=*/false); };

    QJsonObject body;
    if (p == QLatin1String("anthropic")) {
        body["model"] = req.model_id;
        body["max_tokens"] = limit();
        body["system"] = req.system_prompt;
        body["messages"] = QJsonArray{QJsonObject{{"role", "user"}, {"content", req.user_prompt}}};
    } else if (p == QLatin1String("gemini") || p == QLatin1String("google")) {
        body["systemInstruction"] = QJsonObject{{"parts", QJsonArray{QJsonObject{{"text", req.system_prompt}}}}};
        body["contents"] =
            QJsonArray{QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", req.user_prompt}}}}}};
        body["generationConfig"] = QJsonObject{{"maxOutputTokens", limit()}};
    } else { // OpenAI-compatible family + fincept (/research/chat takes OpenAI messages)
        body["messages"] = QJsonArray{QJsonObject{{"role", "system"}, {"content", req.system_prompt}},
                                      QJsonObject{{"role", "user"}, {"content", req.user_prompt}}};
        if (p != QLatin1String("fincept") || (req.model_id != QLatin1String("fincept-llm") && !req.model_id.isEmpty()))
            body["model"] = req.model_id;
        if (p != QLatin1String("fincept"))
            ModelCatalog::set_openai_limit(body, p, req.model_id, req.max_tokens);
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

/// The model's answer from a response body. `output_limit` is the limit the request was sent
/// with (0 = unknown), for the message when the model ran into it.
inline ArenaLlmResult arena_read_reply(const QString& provider, const QByteArray& body, int output_limit) {
    namespace llm = fincept::ai_chat;
    ArenaLlmResult r;
    const QString p = provider.toLower();
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    if (root.isEmpty()) {
        r.error = QStringLiteral("non-JSON response");
        return r;
    }
    // Fincept's /research/chat wraps the OpenAI payload in its API envelope:
    //   {"success":true,"message":"Success","data":{"choices":[…],"usage":{…}}}
    // and reports failures as {"success":false,"message":<string|object>}.
    const bool fincept = p == QLatin1String("fincept");
    if (fincept && root.value("success").isBool() && !root.value("success").toBool()) {
        const QJsonValue m = root.value("message");
        r.error = m.isObject() ? m.toObject().value("message").toString() : m.toString();
        if (r.error.isEmpty())
            r.error = QStringLiteral("Fincept request failed");
        return r;
    }
    const QJsonObject o = fincept && root.value("data").isObject() ? root.value("data").toObject() : root;
    if (const QJsonValue e = o.value("error"); !e.isUndefined() && !e.isNull()) {
        r.error = e.isObject() ? e.toObject().value("message").toString() : e.toString();
        if (r.error.isEmpty())
            r.error = QStringLiteral("provider error");
        return r;
    }

    // Only the answer itself, never the model's thinking in its place (reply_is_whole = false):
    // a trade idea the model wrote down and then dropped must not become its decision.
    if (p == QLatin1String("anthropic")) {
        r.content = llm::extract_anthropic_content_text(o.value("content").toArray(), false);
        const QJsonObject u = o.value("usage").toObject();
        r.prompt_tokens = u.value("input_tokens").toInt() + u.value("cache_creation_input_tokens").toInt() +
                          u.value("cache_read_input_tokens").toInt();
        r.completion_tokens = u.value("output_tokens").toInt();
    } else if (p == QLatin1String("gemini") || p == QLatin1String("google")) {
        const QJsonArray candidates = o.value("candidates").toArray();
        if (!candidates.isEmpty())
            r.content = llm::extract_gemini_parts_text(
                candidates.first().toObject().value("content").toObject().value("parts").toArray(), false);
        const QJsonObject u = o.value("usageMetadata").toObject();
        r.prompt_tokens = u.value("promptTokenCount").toInt();
        r.completion_tokens = u.value("candidatesTokenCount").toInt() + u.value("thoughtsTokenCount").toInt();
    } else {
        const QJsonArray choices = o.value("choices").toArray();
        if (!choices.isEmpty())
            r.content = llm::extract_openai_message_text(choices.first().toObject().value("message").toObject(), false);
        if (r.content.isEmpty()) // fincept /research/chat tolerant fallbacks
            r.content = o.value("content").toString();
        if (r.content.isEmpty())
            r.content = o.value("response").toString();
        const QJsonObject u = o.value("usage").toObject();
        r.prompt_tokens = u.value("prompt_tokens").toInt();
        r.completion_tokens = u.value("completion_tokens").toInt();
    }
    r.content = llm::strip_think_blocks(r.content);

    r.stop_reason = llm::reply_stop_reason(o);
    const llm::ReplyEnd end = llm::classify_stop_reason(r.stop_reason);
    // A reply that stopped well short of the limit met a smaller one: the model's own, or a
    // full context. Naming ours would send the user to the wrong setting.
    if (r.completion_tokens > 0 && r.completion_tokens < output_limit * 0.9)
        output_limit = 0;
    if (r.content.isEmpty()) {
        r.error = llm::empty_reply_error(end, r.stop_reason, output_limit);
        return r;
    }
    if (llm::reply_is_partial(end))
        r.partial = llm::reply_end_notice(end, r.stop_reason, output_limit);
    r.success = true;
    return r;
}

} // namespace fincept::arena
