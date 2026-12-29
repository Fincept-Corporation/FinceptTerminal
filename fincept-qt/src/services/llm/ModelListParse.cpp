#include "services/llm/ModelListParse.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QSet>

namespace fincept::ai_chat {

/// What one model entry states, under the names each provider gives it.
static ModelFacts model_list_facts(const QString& provider_lower, const QJsonObject& entry) {
    ModelFacts f;
    const auto number = [](const QJsonValue& v) { return v.toInt(0) > 0 ? v.toInt(0) : 0; };
    if (provider_lower == QLatin1String("anthropic")) {
        f.output_cap = number(entry.value(QLatin1String("max_tokens")));
        f.context_window = number(entry.value(QLatin1String("max_input_tokens")));
    } else if (provider_lower == QLatin1String("gemini") || provider_lower == QLatin1String("google")) {
        f.output_cap = number(entry.value(QLatin1String("outputTokenLimit")));
        f.context_window = number(entry.value(QLatin1String("inputTokenLimit")));
    } else if (provider_lower == QLatin1String("openrouter")) {
        const QJsonObject top = entry.value(QLatin1String("top_provider")).toObject();
        f.output_cap = number(top.value(QLatin1String("max_completion_tokens")));
        f.context_window = number(entry.value(QLatin1String("context_length")));
        const QJsonValue modalities =
            entry.value(QLatin1String("architecture")).toObject().value(QLatin1String("input_modalities"));
        if (modalities.isArray()) {
            const QJsonArray in = modalities.toArray();
            f.images =
                in.contains(QJsonValue(QStringLiteral("image"))) ? ModelFacts::Reads::Yes : ModelFacts::Reads::No;
            // Without "file" OpenRouter still takes a PDF, but reads it with a paid service of its own.
            f.pdfs = in.contains(QJsonValue(QStringLiteral("file"))) ? ModelFacts::Reads::Yes : ModelFacts::Reads::No;
        }
    } else if (provider_lower != QLatin1String("openai") && provider_lower != QLatin1String("xai")) {
        // These two state nothing, so a figure under their name is another server's (ModelCatalog's
        // table has their models). Everyone else answers in OpenAI's shape and adds facts under names of their own.
        // DeepInfra keeps them in "metadata"; its max_tokens there is the context, not the reply.
        const QJsonObject meta = entry.value(QLatin1String("metadata")).toObject();
        for (const char* name : {"context_window",     // Groq
                                 "context_length",     // Together, SambaNova, DeepInfra
                                 "context_size",       // Novita
                                 "max_context_length", // Mistral
                                 "max_model_len"}) {   // vLLM
            if (f.context_window == 0)
                f.context_window = number(entry.value(QLatin1String(name)));
            if (f.context_window == 0)
                f.context_window = number(meta.value(QLatin1String(name)));
        }
        for (const char* name : {"max_completion_tokens", // Groq, SambaNova
                                 "max_output_tokens"})    // Novita
            if (f.output_cap == 0)
                f.output_cap = number(entry.value(QLatin1String(name)));
        // Hugging Face / Novita list what goes in; Mistral says whether the model sees.
        QJsonValue in = entry.value(QLatin1String("architecture")).toObject().value(QLatin1String("input_modalities"));
        if (!in.isArray())
            in = entry.value(QLatin1String("input_modalities"));
        const QJsonValue vision = entry.value(QLatin1String("capabilities")).toObject().value(QLatin1String("vision"));
        if (in.isArray() || vision.isBool())
            f.images = vision.toBool() || in.toArray().contains(QJsonValue(QStringLiteral("image")))
                           ? ModelFacts::Reads::Yes
                           : ModelFacts::Reads::No;
    }
    return f;
}

/// Whether an entry says itself that it is no chat model: these lists also name the provider's
/// embedding, picture and speech models, and a chat with one of those is refused.
static bool model_list_no_chat(const QJsonObject& entry) {
    if (entry.value(QLatin1String("capabilities")).toObject().value(QLatin1String("completion_chat")) ==
        QJsonValue(false)) // Mistral
        return true;
    // Together, Vercel ("type"), Novita ("model_type"). Any word not listed here stays in the list.
    static const QSet<QString> other = {
        QStringLiteral("embedding"), QStringLiteral("image"),         QStringLiteral("audio"),
        QStringLiteral("video"),     QStringLiteral("rerank"),        QStringLiteral("reranking"),
        QStringLiteral("speech"),    QStringLiteral("transcription"), QStringLiteral("transcribe"),
        QStringLiteral("realtime"),  QStringLiteral("moderation")};
    for (const char* name : {"type", "model_type"})
        if (other.contains(entry.value(QLatin1String(name)).toString().toLower()))
            return true;
    // DeepInfra tags every model with what it is for.
    const QJsonValue tags = entry.value(QLatin1String("metadata")).toObject().value(QLatin1String("tags"));
    if (!tags.isArray() || tags.toArray().contains(QJsonValue(QStringLiteral("chat"))))
        return false;
    for (const char* tag : {"embed", "image-gen", "video-gen", "tts", "stt"})
        if (tags.toArray().contains(QJsonValue(QString::fromLatin1(tag))))
            return true;
    return false;
}

ParsedModelList parse_model_list(const QString& provider, const QByteArray& body) {
    ParsedModelList out;
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isNull())
        return out;
    out.parsed = true;
    const QJsonObject root = doc.object();
    const QString p = provider.toLower();
    QStringList& models = out.models;

    if (p == QLatin1String("gemini") || p == QLatin1String("google")) {
        const QJsonArray arr = root.value(QLatin1String("models")).toArray();
        for (const QJsonValue& v : arr) {
            const QJsonObject m = v.toObject();
            // Only models that can answer a chat (generateContent).
            const QJsonArray methods = m.value(QLatin1String("supportedGenerationMethods")).toArray();
            bool can_generate = false;
            for (const QJsonValue& method : methods) {
                if (method.toString() == QLatin1String("generateContent")) {
                    can_generate = true;
                    break;
                }
            }
            if (!can_generate)
                continue;
            QString name = m.value(QLatin1String("name")).toString();
            if (name.startsWith(QLatin1String("models/")))
                name = name.mid(7);
            if (name.isEmpty())
                continue;
            models.append(name);
            if (const ModelFacts f = model_list_facts(p, m); f != ModelFacts{})
                out.facts.insert(name, f);
        }
    } else if (p == QLatin1String("ollama")) {
        const QJsonArray arr = root.value(QLatin1String("models")).toArray();
        for (const QJsonValue& v : arr) {
            const QString name = v.toObject().value(QLatin1String("name")).toString();
            if (!name.isEmpty())
                models.append(name);
        }
    } else if (p == QLatin1String("fincept")) {
        // data may be either {"models":[...]} or a direct array.
        const QJsonValue data_val = root.value(QLatin1String("data"));
        QJsonArray arr;
        if (data_val.isObject())
            arr = data_val.toObject().value(QLatin1String("models")).toArray();
        else if (data_val.isArray())
            arr = data_val.toArray();
        for (const QJsonValue& v : arr) {
            const QString id = v.isString() ? v.toString() : v.toObject().value(QLatin1String("id")).toString();
            if (!id.isEmpty())
                models.append(id);
        }
        if (models.isEmpty())
            models = {QStringLiteral("MiniMax-M2.7"), QStringLiteral("MiniMax-M2.7-highspeed"),
                      QStringLiteral("MiniMax-M2.5")};
    } else {
        // OpenAI-compatible: {"data": [{"id": ...}]}. Together sends the bare list.
        const QJsonArray arr = doc.isArray() ? doc.array() : root.value(QLatin1String("data")).toArray();
        models.reserve(arr.size());
        for (const QJsonValue& v : arr) {
            const QJsonObject m = v.toObject();
            const QString id = m.value(QLatin1String("id")).toString();
            if (id.isEmpty() || model_list_no_chat(m))
                continue;
            models.append(id);
            if (const ModelFacts f = model_list_facts(p, m); f != ModelFacts{})
                out.facts.insert(id, f);
        }
    }

    models.sort(Qt::CaseInsensitive);
    return out;
}

QHash<QString, ModelFacts> parse_model_facts(const QString& provider, const QByteArray& body) {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QString id = root.value(QLatin1String("id")).toString();
    if (id.isEmpty())
        return parse_model_list(provider, body).facts;
    const ModelFacts f = model_list_facts(provider.toLower(), root);
    return f != ModelFacts{} ? QHash<QString, ModelFacts>{{id, f}} : QHash<QString, ModelFacts>{};
}

int parse_ollama_context(const QByteArray& body, const QString& model) {
    // Ollama lists every model with its tag; a name without one means ":latest".
    const auto tagged = [](QString name) {
        name = name.trimmed().toLower();
        return name.contains(QLatin1Char(':')) ? name : name + QStringLiteral(":latest");
    };
    const QJsonArray running = QJsonDocument::fromJson(body).object().value(QLatin1String("models")).toArray();
    for (const QJsonValue& v : running) {
        const QJsonObject m = v.toObject();
        for (const QLatin1String key : {QLatin1String("name"), QLatin1String("model")}) {
            const QString name = m.value(key).toString();
            if (!name.isEmpty() && tagged(name) == tagged(model))
                return m.value(QLatin1String("context_length")).toInt(0);
        }
    }
    return 0;
}

} // namespace fincept::ai_chat
