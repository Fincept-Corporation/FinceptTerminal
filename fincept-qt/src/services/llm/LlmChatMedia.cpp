// LlmChatMedia.cpp — the PDFs and pictures of a chat on their way to a provider (ChatMedia.h),
// and the message arrays of the three request dialects.

#include "services/llm/ChatMediaStore.h"
#include "services/llm/LlmService.h"
#include "services/llm/ModelCatalog.h"

#include <QJsonDocument>

namespace fincept::ai_chat {

LlmService::PreparedChat LlmService::prepare_media(const QString& user_message,
                                                   const std::vector<ConversationMessage>& history,
                                                   const QString& model_label) const {
    PreparedChat out{user_message, history, {}};
    const auto has_media = [](const QString& text) { return !split_media(text).media.isEmpty(); };
    // Only what the user attached: a reply that begins like such a line is only text.
    std::vector<std::size_t> with_media;
    for (std::size_t i = 0; i < history.size(); ++i)
        if (history[i].role == QLatin1String("user") && has_media(history[i].content))
            with_media.push_back(i);
    if (with_media.empty() && !has_media(user_message))
        return out;

    if (provider_ == QLatin1String("ollama"))
        learn_ollama_vision();
    std::vector<OutgoingText> texts;
    for (const std::size_t i : with_media)
        texts.push_back({history[i].content});
    texts.push_back({user_message});
    out.notice = resolve_media(texts, media_rules(provider_, model_), ChatMediaStore::source(), model_label);
    for (std::size_t k = 0; k < with_media.size(); ++k) {
        out.history[with_media[k]].content = texts[k].text;
        out.history[with_media[k]].attached = texts[k].attached;
    }
    out.user_message = texts.back().text;
    return out;
}

void LlmService::learn_ollama_vision() const {
    if (ModelCatalog::reads_images(provider_, model_) != ModelFacts::Reads::Unknown)
        return;
    const QByteArray ask = QJsonDocument(QJsonObject{{"model", model_}}).toJson(QJsonDocument::Compact);
    const HttpResult r =
        eventloop_request("POST", ollama_root(base_url_) + QStringLiteral("/api/show"), ask, get_headers(), 5000);
    const QJsonValue able = QJsonDocument::fromJson(r.body).object().value(QLatin1String("capabilities"));
    if (!r.success || !able.isArray())
        return; // an Ollama from before it said so
    ModelFacts known;
    known.images =
        able.toArray().contains(QJsonValue(QStringLiteral("vision"))) ? ModelFacts::Reads::Yes : ModelFacts::Reads::No;
    ModelCatalog::learn(provider_, {{model_, known}});
}

QJsonArray LlmService::messages_json(const QString& user_message,
                                     const std::vector<ConversationMessage>& history) const {
    const bool gemini = provider_ == QLatin1String("gemini") || provider_ == QLatin1String("google");
    const bool anthropic = provider_ == QLatin1String("anthropic");
    const MediaDialect dialect = gemini      ? MediaDialect::Gemini
                                 : anthropic ? MediaDialect::Anthropic
                                             : MediaDialect::OpenAi;
    // The next question, and every round of tools, sends the files again. What stands before the
    // newest of them stays the same, and Anthropic charges a tenth for what it still has.
    std::size_t newest_with_media = history.size() + 1;
    for (std::size_t i = 0; i < history.size(); ++i)
        if (history[i].role == QLatin1String("user") && !split_media(history[i].content).media.isEmpty())
            newest_with_media = i;
    if (!split_media(user_message).media.isEmpty())
        newest_with_media = history.size();

    QJsonArray out;
    const auto add = [&](const QString& role, const QString& text, std::size_t index) {
        const SplitMessage m = role == QLatin1String("user") ? split_media(text) : SplitMessage{{}, text};
        if (gemini)
            out.append(QJsonObject{{"role", role == QLatin1String("assistant") ? "model" : "user"},
                                   {"parts", media_parts(dialect, m, &ChatMediaStore::read)}});
        else if (m.media.isEmpty())
            out.append(QJsonObject{{"role", role}, {"content", text}});
        else
            out.append(
                QJsonObject{{"role", role},
                            {"content", media_parts(dialect, m, &ChatMediaStore::read, index == newest_with_media)}});
    };
    // Anthropic and Gemini take the instructions beside the messages, not among them.
    const bool system_inside = !gemini && !anthropic;
    if (system_inside && !system_prompt_.isEmpty())
        out.append(QJsonObject{{"role", "system"}, {"content", system_prompt_}});
    for (std::size_t i = 0; i < history.size(); ++i)
        if (system_inside || history[i].role != QLatin1String("system"))
            add(history[i].role, history[i].content, i);
    add(QStringLiteral("user"), user_message, history.size());
    return out;
}

} // namespace fincept::ai_chat
