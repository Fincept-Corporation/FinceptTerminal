// Per-provider chat-completion request shape builders.

#include "core/logging/Logger.h"
#include "mcp/McpProvider.h"
#include "mcp/McpService.h"
#include "services/llm/LlmRequestPolicy.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelCatalog.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace fincept::ai_chat {

namespace {
constexpr const char* kLlmBuildersTag = "LlmService";
}

void LlmService::apply_openai_token_limit(QJsonObject& body) const {
    ModelCatalog::set_openai_limit(body, provider_, model_, max_tokens_);
}

void LlmService::apply_gemini_token_limit(QJsonObject& body) const {
    // Unset, Gemini uses the model's own maximum. The limit covers thinking and answer.
    if (const int limit = resolved_max_tokens(); limit > 0)
        body["generationConfig"] = QJsonObject{{"maxOutputTokens", limit}};
}

void LlmService::apply_temperature(QJsonObject& body) const {
    const std::optional<double> t = ModelCatalog::temperature_to_send(provider_, model_, temperature_);
    if (!t)
        return;
    if (provider_ != QLatin1String("gemini") && provider_ != QLatin1String("google")) {
        body["temperature"] = *t;
        return;
    }
    QJsonObject config = body["generationConfig"].toObject();
    config["temperature"] = *t;
    body["generationConfig"] = config;
}

QJsonObject LlmService::build_openai_request(const QString& user_message,
                                             const std::vector<ConversationMessage>& history, bool stream,
                                             bool with_tools) {
    const QString model_lower = model_.toLower();

    // Models that reject `tools`: deepseek-reasoner, groq whisper-* (audio), groq llama-guard-* (classifier).
    const bool is_ds_reasoner = (provider_ == "deepseek" && model_lower.contains("reasoner"));
    const bool groq_no_tools =
        (provider_ == "groq" && (model_lower.startsWith("whisper-") || model_lower.contains("llama-guard")));

    QJsonObject req;
    req["model"] = model_;
    req["messages"] = messages_json(user_message, history);
    if (stream) {
        req["stream"] = true;
        if (detail::stream_usage_on_request(provider_, model_lower))
            req["stream_options"] = QJsonObject{{"include_usage", true}};
    }
    apply_openai_token_limit(req);
    apply_temperature(req);

    // Send tools on streaming requests too — the stream path detects tool_calls and falls back
    // to do_request to execute. Otherwise the model answers from training and tool calling silently breaks.
    const bool tools_effectively_on = detail::effective_tools_enabled(tools_enabled_);
    if (with_tools && tools_effectively_on && !is_ds_reasoner && !groq_no_tools) {
        QJsonArray tools =
            mcp::McpService::instance().format_tools_for_openai(detail::apply_request_policy(tool_filter_));
        if (!tools.isEmpty())
            req["tools"] = tools;
        LOG_DEBUG(kLlmBuildersTag, QString("OpenAI request: stream=%1 provider=%2 tools=%3 (count=%4)")
                                       .arg(stream ? "true" : "false", provider_, tools.isEmpty() ? "none" : "attached")
                                       .arg(tools.size()));
    } else {
        // Per request, and expected (tools switched off, summary turns, models without tools).
        LOG_DEBUG(kLlmBuildersTag, QString("OpenAI request: stream=%1 provider=%2 NO TOOLS — "
                                          "with_tools=%3 tools_effectively_on=%4 ds_reasoner=%5 groq_no_tools=%6")
                                      .arg(stream ? "true" : "false", provider_)
                                      .arg(with_tools ? "true" : "false")
                                      .arg(tools_effectively_on ? "true" : "false")
                                      .arg(is_ds_reasoner ? "true" : "false")
                                      .arg(groq_no_tools ? "true" : "false"));
    }
    return req;
}

QJsonObject LlmService::build_anthropic_request(const QString& user_message,
                                                const std::vector<ConversationMessage>& history, bool stream) {
    QJsonObject req;
    req["model"] = model_;
    req["messages"] = messages_json(user_message, history);
    req["max_tokens"] = resolved_max_tokens(stream);
    apply_temperature(req);
    if (!system_prompt_.isEmpty())
        req["system"] = system_prompt_;
    if (stream)
        req["stream"] = true;

    // Anthropic tools: bare {name, description, input_schema} — no OpenAI-style "type":"function" wrapper.
    QJsonArray ant_tools = build_anthropic_tools();
    if (!ant_tools.isEmpty())
        req["tools"] = ant_tools;
    return req;
}

QJsonArray LlmService::build_anthropic_tools() {
    if (!detail::effective_tools_enabled(tools_enabled_))
        return {};
    // Same selection as the OpenAI and Gemini paths (McpService shares it).
    return mcp::McpService::instance().format_tools_for_anthropic(detail::apply_request_policy(tool_filter_));
}

QJsonObject LlmService::build_gemini_request(const QString& user_message,
                                             const std::vector<ConversationMessage>& history) {
    QJsonObject req;
    req["contents"] = messages_json(user_message, history);
    apply_gemini_token_limit(req);
    apply_temperature(req);
    if (!system_prompt_.isEmpty()) {
        req["systemInstruction"] = QJsonObject{{"parts", QJsonArray{QJsonObject{{"text", system_prompt_}}}}};
    }

    // Gemini tools: tools[{functionDeclarations:[{name, description, parameters}]}].
    QJsonArray gem_tools = build_gemini_tools();
    if (!gem_tools.isEmpty())
        req["tools"] = gem_tools;

    return req;
}

QJsonArray LlmService::build_gemini_tools() {
    if (!detail::effective_tools_enabled(tools_enabled_))
        return {};
    // Gemini needs more than a reshuffle of the OpenAI payload: its
    // `parameters` field is an OpenAPI subset, not JSON Schema, and one
    // unrecognised key — or one parameterless tool sent as
    // {"type":"object","properties":{}} — fails the ENTIRE request rather than
    // the offending declaration. format_tools_for_gemini does that
    // translation; see mcp/GeminiSchema.h.
    return mcp::McpService::instance().format_tools_for_gemini(detail::apply_request_policy(tool_filter_));
}

// (Fincept has no request builder here: its chat goes through
// fincept_async_request in LlmFinceptAsync.cpp, which composes a flat prompt.)

} // namespace fincept::ai_chat
