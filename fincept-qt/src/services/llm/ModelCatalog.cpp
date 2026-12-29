// ModelCatalog.cpp — see header for design rationale.

#include "services/llm/ModelCatalog.h"

#include "services/llm/LlmCost.h"

#include <QLatin1String>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ai_chat {

namespace {

struct ModelCatalogEntry {
    const char* provider;  // lowercase
    const char* model;     // lowercase, without a date suffix
    int output_cap_tokens; // 0 = not known, like the next one
    int context_tokens;
    ModelFacts::Reads images;
};

constexpr auto kMcSees = ModelFacts::Reads::Yes;
constexpr auto kMcTextOnly = ModelFacts::Reads::No;
constexpr auto kMcNotSaid = ModelFacts::Reads::Unknown;

// Figures the providers publish, read on 2026-12-28. No wildcards: a model that is not listed
// is unknown. Add one only with its numbers from the provider's page.
const ModelCatalogEntry kModelCatalogTable[] = {
    // https://platform.claude.com/docs/en/docs/about-claude/models/overview
    {"anthropic", "claude-fable-5-2", 128000, 1000000, kMcSees},
    {"anthropic", "claude-fable-5-1", 128000, 1000000, kMcSees},
    {"anthropic", "claude-fable-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-mythos-5-2", 128000, 1000000, kMcSees},
    {"anthropic", "claude-mythos-5-1", 128000, 1000000, kMcSees},
    {"anthropic", "claude-mythos-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-5-6", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-5-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-4-8", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-4-7", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-4-6", 128000, 1000000, kMcSees},
    {"anthropic", "claude-opus-4-5", 64000, 200000, kMcSees},
    {"anthropic", "claude-opus-4-1", 32000, 200000, kMcSees},
    {"anthropic", "claude-opus-4", 32000, 200000, kMcSees},
    {"anthropic", "claude-sonnet-5-6", 128000, 1000000, kMcSees},
    {"anthropic", "claude-sonnet-5-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-sonnet-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-sonnet-4-6", 128000, 1000000, kMcSees},
    {"anthropic", "claude-sonnet-4-5", 64000, 200000, kMcSees},
    {"anthropic", "claude-sonnet-4", 64000, 200000, kMcSees},
    {"anthropic", "claude-haiku-5-5", 128000, 1000000, kMcSees},
    {"anthropic", "claude-haiku-4-5", 64000, 200000, kMcSees},

    // https://developers.openai.com/api/docs/models
    {"openai", "gpt-6.3-astra", 128000, 1050000, kMcSees},
    {"openai", "gpt-6.2-astra", 128000, 0, kMcSees},
    {"openai", "gpt-6.2-sol", 128000, 1050000, kMcSees},
    {"openai", "gpt-6.1-terra", 128000, 1050000, kMcSees},
    {"openai", "gpt-6.1-sol", 128000, 0, kMcSees},
    {"openai", "gpt-6-luna", 128000, 1050000, kMcSees},
    {"openai", "gpt-5.5", 128000, 0, kMcSees},
    {"openai", "gpt-5.4", 128000, 0, kMcSees},
    {"openai", "gpt-5.4-mini", 128000, 0, kMcSees},
    {"openai", "gpt-5.4-nano", 128000, 0, kMcSees},
    {"openai", "gpt-5.2", 128000, 0, kMcSees},
    {"openai", "gpt-5.1", 128000, 0, kMcSees},
    {"openai", "gpt-4.1", 32768, 0, kMcSees},
    {"openai", "gpt-4.1-mini", 32768, 0, kMcSees},
    {"openai", "gpt-4o", 16384, 128000, kMcSees},
    {"openai", "gpt-4o-mini", 16384, 128000, kMcSees},

    // https://aistudio.google.com/docs/models
    {"gemini", "gemini-4-carbon", 0, 1000000, kMcSees},
    {"gemini", "gemini-4-neon", 0, 1000000, kMcSees},
    {"gemini", "gemini-3.8-flash", 65536, 0, kMcSees},
    {"gemini", "gemini-3.6-flash", 65536, 0, kMcSees},
    {"gemini", "gemini-3.5-flash-lite", 65536, 0, kMcSees},
    {"gemini", "gemini-3.1-pro-preview", 65536, 0, kMcSees},

    // https://console.groq.com/docs/models, https://console.groq.com/docs/vision
    {"groq", "openai/gpt-oss-120b", 65536, 0, kMcTextOnly},
    {"groq", "openai/gpt-oss-20b", 65536, 0, kMcTextOnly},
    {"groq", "qwen/qwen3.8-27b", 16384, 0, kMcSees},
    {"groq", "minimaxai/minimax-m2.7", 131072, 0, kMcTextOnly},

    // https://api-docs.deepseek.com/quick_start/pricing
    {"deepseek", "deepseek-flash", 393216, 0, kMcNotSaid},
    {"deepseek", "deepseek-v4-pro", 393216, 0, kMcNotSaid},
};

// Accepted by every Claude model since Claude 4: what an unlisted one is asked for when its
// real cap could not be read. The field is required, so something has to be sent.
constexpr int kModelCatalogClaudeFallback = 32000;

// Longest reply asked for when it arrives in one piece: what even a slow model writes within
// the ten minutes such a request waits (detail::reply_timeout_ms).
constexpr int kModelCatalogOnePieceLimit = 20000;

QString model_catalog_provider_key(const QString& provider) {
    const QString p = provider.trimmed().toLower();
    return p == QLatin1String("google") ? QStringLiteral("gemini") : p;
}

/// `id` is `name` itself or a dated snapshot of it.
bool model_catalog_names(const QString& id, QLatin1String name) {
    if (!id.startsWith(name))
        return false;
    if (id.size() == name.size())
        return true;
    static const QRegularExpression snapshot(QStringLiteral("^-(?:latest|\\d{8}|\\d{4}-\\d{2}-\\d{2})$"));
    return snapshot.match(id.mid(name.size())).hasMatch();
}

/// "claude-opus-4-8" → 4, 8; "claude-sonnet-4-20250514" → 4, 0 (a date is no minor version);
/// "claude-3-5-sonnet-20241022" → 3, 5; "gemini-3.1-pro-preview" → 3, 1. Nothing when there is none.
std::optional<std::pair<int, int>> model_catalog_version(const QString& name) {
    static const QRegularExpression newer(QStringLiteral("^claude-[a-z]+-(\\d{1,2})(?:-(\\d{1,2}))?(?!\\d)"));
    static const QRegularExpression older(QStringLiteral("^claude-(\\d)(?:-(\\d))?(?=-|$)"));
    static const QRegularExpression gemini(QStringLiteral("^gemini-(\\d+)(?:\\.(\\d+))?"));
    for (const QRegularExpression* rx : {&newer, &older, &gemini})
        if (const QRegularExpressionMatch m = rx->match(name); m.hasMatch())
            return std::pair<int, int>(m.captured(1).toInt(), m.captured(2).toInt());
    return std::nullopt;
}

QMutex g_model_catalog_mutex;
QHash<QString, ModelFacts>& model_catalog_learned() { // guarded by g_model_catalog_mutex
    static QHash<QString, ModelFacts> facts;
    return facts;
}

QString model_catalog_learned_key(const QString& provider_key, const QString& model_lower) {
    return provider_key + QLatin1Char('\n') + model_lower;
}

} // namespace

ModelFacts ModelCatalog::facts(const QString& provider_key, const QString& model) {
    ModelFacts f;
    const QString id = model.trimmed().toLower();
    for (const ModelCatalogEntry& e : kModelCatalogTable) {
        if (provider_key != QLatin1String(e.provider) || !model_catalog_names(id, QLatin1String(e.model)))
            continue;
        f.output_cap = e.output_cap_tokens;
        f.context_window = e.context_tokens;
        f.images = e.images;
        break;
    }
    QMutexLocker lock(&g_model_catalog_mutex);
    const auto it = model_catalog_learned().constFind(model_catalog_learned_key(provider_key, id));
    if (it != model_catalog_learned().constEnd())
        f.merge(it.value());
    return f;
}

int ModelCatalog::output_cap(const QString& provider, const QString& model) {
    const QString p = model_catalog_provider_key(provider);
    // An agent harness ("harness:<id>") picks its own output budget: no cap is sent.
    if (p.startsWith(QLatin1String("harness:")))
        return 0;
    if (p == QLatin1String("fincept"))
        return kFinceptMaxOutputTokens; // whatever model answers behind it
    return facts(p, model).output_cap;
}

int ModelCatalog::context_window(const QString& provider, const QString& model) {
    return facts(model_catalog_provider_key(provider), model).context_window;
}

ModelFacts::Reads ModelCatalog::reads_images(const QString& provider, const QString& model) {
    const QString p = model_catalog_provider_key(provider);
    // Every current Claude and Gemini model does. The Fincept service and the harnesses are
    // given one text.
    if (p == QLatin1String("anthropic") || p == QLatin1String("gemini"))
        return ModelFacts::Reads::Yes;
    if (p == QLatin1String("fincept") || p.startsWith(QLatin1String("harness:")))
        return ModelFacts::Reads::No;
    return facts(p, model).images;
}

ModelFacts::Reads ModelCatalog::reads_pdfs(const QString& provider, const QString& model) {
    const QString p = model_catalog_provider_key(provider);
    if (p == QLatin1String("anthropic") || p == QLatin1String("gemini"))
        return ModelFacts::Reads::Yes;
    if (p == QLatin1String("openai"))  // https://developers.openai.com/api/docs/guides/file-inputs
        return reads_images(p, model); // "requires a model that accepts image inputs"
    if (p == QLatin1String("openrouter"))
        return facts(p, model).pdfs;
    return ModelFacts::Reads::No; // the other chat APIs document no file input
}

qsizetype ModelCatalog::attached_text_limit(const QString& provider, const QString& model) {
    const QString p = model_catalog_provider_key(provider);
    // Its server takes 50,000 characters in all, and the instructions and tools need a third.
    if (p == QLatin1String("fincept"))
        return 28000;
    int context = context_window(p, model);
    if (context <= 0) // Ollama runs a model with 4,096 tokens unless told otherwise; other servers here are small too
        context = p == QLatin1String("ollama") ? 4096 : ModelPrices::is_local(p) ? 16384 : 128000;
    // Tables and figures take a token for every three characters or so. What a very large context
    // would hold on top of 400,000 characters costs more than it helps.
    return std::clamp(context, 2000, 400000);
}

void ModelCatalog::learn(const QString& provider, const QHash<QString, ModelFacts>& learned) {
    const QString p = model_catalog_provider_key(provider);
    QMutexLocker lock(&g_model_catalog_mutex);
    for (auto it = learned.constBegin(); it != learned.constEnd(); ++it)
        model_catalog_learned()[model_catalog_learned_key(p, it.key().trimmed().toLower())].merge(it.value());
}

int ModelCatalog::reply_limit(const QString& provider, const QString& model, int user_limit, bool streamed) {
    const QString p = model_catalog_provider_key(provider);
    if (p.startsWith(QLatin1String("harness:")))
        return 0;
    const int cap = output_cap(p, model);
    if (user_limit > 0)
        return cap > 0 ? std::min(user_limit, cap) : user_limit;

    if (p == QLatin1String("fincept"))
        return kFinceptMaxOutputTokens;
    if (p == QLatin1String("anthropic")) {
        const int longest = cap > 0 ? cap : kModelCatalogClaudeFallback;
        return streamed ? longest : std::min(longest, kModelCatalogOnePieceLimit);
    }
    // Left to itself DeepSeek stops at 8K tokens when the model is not thinking.
    if (p == QLatin1String("deepseek") && cap > 0)
        return std::min(cap, 65536);
    // Gateways: some routes default to 4096 or less, while OpenRouter refuses a request whose
    // full limit the account's credits would not cover. A moderate number avoids both.
    if (p == QLatin1String("openrouter") || p == QLatin1String("aihubmix") || p == QLatin1String("astraflow") ||
        p == QLatin1String("astraflow_cn"))
        return cap > 0 ? std::min(cap, 16384) : 16384;
    return 0;
}

bool ModelCatalog::is_openai_family(const QString& model) {
    const QString m = model.trimmed().toLower();
    return m.startsWith(QLatin1String("gpt-")) || m.startsWith(QLatin1String("chatgpt")) ||
           m.startsWith(QLatin1String("o1")) || m.startsWith(QLatin1String("o3")) || m.startsWith(QLatin1String("o4"));
}

bool ModelCatalog::is_openai_reasoning(const QString& model) {
    const QString m = ModelPrices::canonical_model(model);
    static const QRegularExpression o_series(QStringLiteral("^o\\d+(?:-|$)"));
    static const QRegularExpression gpt(QStringLiteral("^gpt-(\\d+)"));
    const int generation = gpt.match(m).captured(1).toInt();
    return o_series.match(m).hasMatch() || (generation >= 5 && generation < 35); // gpt-35: Azure's name for gpt-3.5
}

std::optional<bool> ModelCatalog::takes_temperature(const QString& provider, const QString& model) {
    const QString p = model_catalog_provider_key(provider);
    // Neither the terminal's request to Fincept nor the command line of a harness has a place for one.
    if (p == QLatin1String("fincept") || p.startsWith(QLatin1String("harness:")))
        return false;
    const QString m = ModelPrices::canonical_model(model);
    const std::optional<std::pair<int, int>> version = model_catalog_version(m);
    if (m.startsWith(QLatin1String("claude"))) {
        // https://platform.claude.com/docs/en/build-with-claude/thinking/reference/configuration
        // From Claude 4.7 on any value but the default is an error.
        if (!version)
            return std::nullopt;
        return *version < std::pair<int, int>(4, 7);
    }
    if (is_openai_reasoning(model))
        return false;
    static const QRegularExpression chat_gpt(QStringLiteral("^(?:chatgpt-4|gpt-4|gpt-3\\.5|gpt-35|gpt-oss|gpt-audio)"));
    if (chat_gpt.match(m).hasMatch())
        return true;
    if (m.startsWith(QLatin1String("gemini"))) {
        // https://aistudio.google.com/docs/text-generation: from 3.5 on ignored without a word, and to be
        // removed from requests; "keep defaults" for the earlier models of generation 3.
        if (!version || (*version >= std::pair<int, int>(3, 0) && *version < std::pair<int, int>(3, 5)))
            return std::nullopt;
        return *version < std::pair<int, int>(3, 0);
    }
    if (p == QLatin1String("minimax")) // fixed at 1
        return false;
    if (p == QLatin1String("kimi") && m.startsWith(QLatin1String("kimi-k3"))) // its documentation lists none
        return false;
    // OpenRouter leaves out what a model does not know. The others document it for every model.
    for (const char* takes : {"groq", "deepseek", "xai", "openrouter", "ollama", "lmstudio", "vllm", "llama_cpp",
                              "mistral", "cohere", "qwen", "zai", "together", "fireworks", "cerebras", "sambanova"})
        if (p == QLatin1String(takes))
            return true;
    return std::nullopt;
}

std::optional<double> ModelCatalog::temperature_to_send(const QString& provider, const QString& model, double wanted) {
    if (!(wanted >= 0.0) || !std::isfinite(wanted))
        return std::nullopt;
    const double t = std::round(wanted * 100.0) / 100.0; // Settings has two decimals
    const std::optional<bool> takes = takes_temperature(provider, model);
    if (takes == false || (!takes && std::abs(t - kUntouchedTemperature) < 1e-9))
        return std::nullopt;
    if (ModelPrices::canonical_model(model).startsWith(QLatin1String("claude")))
        return std::min(t, 1.0);
    // Where a provider's own scale ends, from its API reference. A higher value is refused.
    static const QHash<QString, double> ends = {{QStringLiteral("zai"), 1.0},     {QStringLiteral("cohere"), 1.0},
                                                {QStringLiteral("nvidia"), 1.0},  {QStringLiteral("together"), 1.0},
                                                {QStringLiteral("mistral"), 1.5}, {QStringLiteral("qwen"), 1.99}};
    return std::min(t, ends.value(model_catalog_provider_key(provider), 2.0));
}

void ModelCatalog::set_openai_limit(QJsonObject& body, const QString& provider, const QString& model, int user_limit) {
    const QString p = model_catalog_provider_key(provider);
    const QString current = QStringLiteral("max_completion_tokens");
    const QString older = QStringLiteral("max_tokens");
    body.remove(current);
    body.remove(older);
    // value(), not operator[]: that would add "stream": null, which not every provider accepts.
    const int limit = reply_limit(p, model, user_limit, body.value(QLatin1String("stream")).toBool());
    if (limit <= 0)
        return;
    const bool openai = p == QLatin1String("openai") || p == QLatin1String("azure") || p == QLatin1String("xai") ||
                        (p == QLatin1String("aihubmix") && is_openai_family(model)) ||
                        // OpenRouter translates the older name for the model.
                        (p != QLatin1String("openrouter") && is_openai_reasoning(model));
    body.insert(openai ? current : older, limit);
}

} // namespace fincept::ai_chat
