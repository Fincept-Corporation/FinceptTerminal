// ProviderCatalog.cpp — see header.
#include "services/llm/ProviderCatalog.h"

#include "services/llm/LlmCost.h"
#include "ui/theme/ThemeTokens.h"

#include <QHash>
#include <QRegularExpression>
#include <QUrl>

namespace fincept::ai_chat {

namespace {

struct ProviderRow {
    enum class Address {
        Built,   ///< the provider's own, used while the user sets none
        Filled,  ///< the same, and shown in the settings' Base URL field to start from
        Asked,   ///< each user has one of their own: nothing works before it is entered
        Handled, ///< composed by the caller (fincept)
    };
    enum class Key { Needed, Optional, Account };

    const char* id;
    const char* name;
    Address address;
    const char* api; ///< what "/chat/completions" (or "/messages", "/models/…") is appended to
    Key key;
    const char* key_page;
    const char* key_variable;
    const char* color; ///< brand colour for the dark theme, see brand_color()
    /// Starter ids only, for a list that has not been fetched yet (the settings page's Fetch reads
    /// the provider's own). Providers retire models, and a retired id is refused on the first chat:
    /// every id here was in the provider's documentation or public model list in December 2026.
    QStringList models;
    const char* china_api = "";
};

const QList<ProviderRow>& provider_rows() {
    using A = ProviderRow::Address;
    using K = ProviderRow::Key;
    // One provider: id, name, address / key needed, where a key is made, its variable, colour / models.
    // clang-format off
    static const QList<ProviderRow> rows = {
        {"openai", "OpenAI", A::Built, "https://api.openai.com/v1",
         K::Needed, "https://platform.openai.com/api-keys", "OPENAI_API_KEY", "#10A37F",
         {"gpt-6.2-sol", "gpt-6.3-astra", "gpt-6.1-terra", "gpt-6-luna"}},
        {"anthropic", "Anthropic", A::Built, "https://api.anthropic.com/v1",
         K::Needed, "https://platform.claude.com/settings/keys", "ANTHROPIC_API_KEY", "#D97757",
         {"claude-opus-5-6", "claude-sonnet-5-6", "claude-haiku-5-5", "claude-fable-5-2", "claude-opus-5-5"}},
        {"gemini", "Gemini", A::Built, "https://generativelanguage.googleapis.com/v1beta",
         K::Needed, "https://aistudio.google.com/apikey", "GOOGLE_API_KEY", "#4285F4",
         {"gemini-3.8-flash", "gemini-4-carbon", "gemini-4-neon", "gemini-4-hydrogen", "gemini-3.5-flash-lite"}},
        {"groq", "Groq", A::Built, "https://api.groq.com/openai/v1",
         K::Needed, "https://console.groq.com/keys", "GROQ_API_KEY", "#F55036",
         {"openai/gpt-oss-120b", "openai/gpt-oss-20b", "qwen/qwen3.8-27b"}},
        {"deepseek", "DeepSeek", A::Built, "https://api.deepseek.com/v1",
         K::Needed, "https://platform.deepseek.com/api_keys", "DEEPSEEK_API_KEY", "#4D6BFE",
         {"deepseek-flash", "deepseek-v4-pro"}},
        {"openrouter", "OpenRouter", A::Built, "https://openrouter.ai/api/v1",
         K::Needed, "https://openrouter.ai/keys", "OPENROUTER_API_KEY", "#8B5CF6",
         {"openai/gpt-6.2-sol", "anthropic/claude-sonnet-5.6", "google/gemini-3.8-flash"}},
        {"minimax", "MiniMax", A::Filled, "https://api.minimax.io/v1",
         K::Needed, "https://platform.minimax.io", "MINIMAX_API_KEY", "#FF4D6A",
         {"MiniMax-M4", "MiniMax-M4-Highspeed", "MiniMax-M3.1-Flash", "MiniMax-M3"},
         "https://api.minimaxi.com/v1"},
        {"kimi", "Kimi", A::Filled, "https://api.moonshot.ai/v1",
         K::Needed, "https://platform.moonshot.ai/console/api-keys", "MOONSHOT_API_KEY", "#16D9C4",
         {"kimi-k3.1-pro", "kimi-k3.1-pro-highspeed", "kimi-k3"},
         "https://api.moonshot.cn/v1"},
        // Models on the user's own computer. No starters: the list only shows what is installed.
        {"ollama", "Ollama", A::Filled, "http://localhost:11434",
         K::Optional, "", "OLLAMA_API_KEY", "#9CA3AF",
         {}},
        {"lmstudio", "LM Studio", A::Filled, "http://localhost:1234/v1",
         K::Optional, "", "LMSTUDIO_API_KEY", "#7C6CF2",
         {}},
        {"vllm", "vLLM", A::Filled, "http://localhost:8000/v1",
         K::Optional, "", "VLLM_API_KEY", "#30A2FF",
         {}},
        // The port in its current documentation; older versions listen on 8080.
        {"llama_cpp", "llama.cpp", A::Filled, "http://localhost:9931/v1",
         K::Optional, "", "LLAMA_CPP_API_KEY", "#FF8236",
         {}},
        {"xai", "xAI", A::Built, "https://api.x.ai/v1",
         K::Needed, "https://console.x.ai", "XAI_API_KEY", "#E7E9EA",
         {"grok-4.7", "grok-4.6", "grok-4.5", "grok-4.3"}},
        {"mistral", "Mistral", A::Filled, "https://api.mistral.ai/v1",
         K::Needed, "https://console.mistral.ai/api-keys", "MISTRAL_API_KEY", "#FA520F",
         {"mistral-large-latest", "mistral-5-flash", "mistral-small-latest", "mistral-5-nano"}},
        {"cohere", "Cohere", A::Filled, "https://api.cohere.ai/compatibility/v1",
         K::Needed, "https://dashboard.cohere.com/api-keys", "COHERE_API_KEY", "#FF7759",
         {"command-a-plus-05-2026", "command-a-reasoning-08-2025", "command-a-03-2025", "command-r7b-12-2024"}},
        {"qwen", "Qwen (Alibaba Cloud)", A::Filled, "https://dashscope-intl.aliyuncs.com/compatible-mode/v1",
         K::Needed, "https://modelstudio.console.alibabacloud.com/model/settings/api-key", "DASHSCOPE_API_KEY", "#8A7CFF",
         {"qwen3.7-plus", "qwen4-max", "qwen3.8-flash"},
         "https://dashscope.aliyuncs.com/compatible-mode/v1"},
        {"zai", "Z.AI (GLM)", A::Filled, "https://api.z.ai/api/paas/v4",
         K::Needed, "https://z.ai/manage-apikey/apikey-list", "ZAI_API_KEY", "#5B8CFF",
         {"glm-5.4", "glm-5.3", "glm-5.3-flash", "glm-5.3-flashx"},
         "https://open.bigmodel.cn/api/paas/v4"},
        {"together", "Together AI", A::Filled, "https://api.together.ai/v1",
         K::Needed, "https://api.together.ai/settings/api-keys", "TOGETHER_API_KEY", "#5EA0FF",
         {"zai-org/GLM-5.3", "deepseek-ai/DeepSeek-V4.1-Flash", "MiniMaxAI/MiniMax-M3.1-Flash",
          "zai-org/GLM-5.3-Flash", "Qwen/Qwen3.5-9B"}},
        {"fireworks", "Fireworks AI", A::Filled, "https://api.fireworks.ai/inference/v1",
         K::Needed, "https://app.fireworks.ai/settings/users/api-keys", "FIREWORKS_API_KEY", "#9A5BFF",
         {"accounts/fireworks/models/kimi-k3", "accounts/fireworks/models/glm-5p3",
          "accounts/fireworks/models/glm-5p3-flash"}},
        {"cerebras", "Cerebras", A::Filled, "https://api.cerebras.ai/v1",
         K::Needed, "https://cloud.cerebras.ai", "CEREBRAS_API_KEY", "#F15A29",
         {"gpt-oss-120b", "qwen-3.8-27b"}},
        {"nvidia", "NVIDIA NIM", A::Filled, "https://integrate.api.nvidia.com/v1",
         K::Needed, "https://build.nvidia.com/settings/api-keys", "NVIDIA_API_KEY", "#76B900",
         {"nvidia/nemotron-3-ultra-550b-a55b", "moonshotai/kimi-k3.1-pro", "minimaxai/minimax-m3.1-flash",
          "z-ai/glm-5.3-flash", "qwen/qwen4-35b-a3b"}},
        {"sambanova", "SambaNova", A::Filled, "https://api.sambanova.ai/v1",
         K::Needed, "https://cloud.sambanova.ai/apis", "SAMBANOVA_API_KEY", "#EE7624",
         {"gpt-oss-120b", "MiniMax-M3.1-Flash", "GLM-5.3", "gemma-4-31B-it"}},
        {"huggingface", "Hugging Face", A::Filled, "https://router.huggingface.co/v1",
         K::Needed, "https://huggingface.co/settings/tokens", "HF_TOKEN", "#FFD21E",
         {"zai-org/GLM-5.4", "moonshotai/Kimi-K3.1-Pro", "deepseek-ai/DeepSeek-V4.1-Flash",
          "openai/gpt-oss-120b", "Qwen/Qwen4-35B-A3B"}},
        {"deepinfra", "DeepInfra", A::Filled, "https://api.deepinfra.com/v1/openai",
         K::Needed, "https://deepinfra.com/dash/api_keys", "DEEPINFRA_API_KEY", "#4FB6C9",
         {"zai-org/GLM-5.4", "moonshotai/Kimi-K3.1-Pro", "deepseek-ai/DeepSeek-V4.1-Flash", "Qwen/Qwen3.7-Max"}},
        {"novita", "Novita AI", A::Filled, "https://api.novita.ai/openai/v1",
         K::Needed, "https://novita.ai/settings/key-management", "NOVITA_API_KEY", "#23D57C",
         {"zai-org/glm-5.4", "moonshotai/kimi-k3.1-pro", "deepseek/deepseek-v4.1-flash"}},
        {"siliconflow", "SiliconFlow", A::Filled, "https://api.siliconflow.com/v1",
         K::Needed, "https://cloud.siliconflow.com/account/ak", "SILICONFLOW_API_KEY", "#A78BFA",
         {},
         "https://api.siliconflow.cn/v1"},
        {"nebius", "Nebius Token Factory", A::Filled, "https://api.tokenfactory.nebius.com/v1",
         K::Needed, "https://tokenfactory.nebius.com", "NEBIUS_API_KEY", "#C6F24E",
         {}},
        // A deployment is asked for under the name its owner gave it: there are no starters.
        {"azure", "Azure OpenAI", A::Asked, "",
         K::Needed, "https://ai.azure.com", "AZURE_OPENAI_API_KEY", "#3A96DD",
         {}},
        {"bedrock", "Amazon Bedrock", A::Filled, "https://bedrock-runtime.us-east-1.amazonaws.com/openai/v1",
         K::Needed, "https://console.aws.amazon.com/bedrock", "AWS_BEARER_TOKEN_BEDROCK", "#FF9900",
         {"openai.gpt-oss-120b-1:0"}},
        {"fincept", "Fincept LLM (recommended)", A::Handled, "",
         K::Account, "", "FINCEPT_API_KEY", "#FF8800",
         {"MiniMax-M2.7", "MiniMax-M2.7-highspeed", "MiniMax-M2.5", "MiniMax-M2.5-highspeed"}},
        // AstraFlow by UCloud, an aggregator (global and China). It lists no OpenAI, Claude or Gemini model.
        {"astraflow", "AstraFlow", A::Filled, "https://api-us-ca.umodelverse.ai/v1",
         K::Needed, "", "ASTRAFLOW_API_KEY", "#38BDF8",
         {"kimi-k3.1-pro", "deepseek-v4-pro-0813", "deepseek-v4.1-flash", "qwen3.8-max", "qwen3.8-flash",
          "glm-5.4", "minimax-m4", "kimi-k3"}},
        {"astraflow_cn", "AstraFlow CN", A::Filled, "https://api.modelverse.cn/v1",
         K::Needed, "", "ASTRAFLOW_CN_API_KEY", "#38BDF8",
         {"kimi-k3.1-pro", "deepseek-v4-pro-0813", "deepseek-v4.1-flash", "qwen3.8-max", "qwen3.8-flash",
          "glm-5.4", "minimax-m4", "kimi-k3"}},
        // An aggregator of 500+ models (OpenAI, Claude, Gemini, DeepSeek, Qwen, …) under their upstream ids.
        {"aihubmix", "AIHubMix", A::Filled, "https://aihubmix.com/v1",
         K::Needed, "https://aihubmix.com/token", "AIHUBMIX_API_KEY", "#F59E0B",
         {"gpt-6.2-sol", "gpt-6.3-astra", "gpt-6-luna", "claude-opus-5-6", "claude-sonnet-5-6",
          "claude-haiku-5-5", "gemini-3.8-flash", "gemini-4-carbon", "deepseek-v4-pro", "qwen3.8-max",
          "qwen3.8-flash", "grok-4.7"}},
    };
    // clang-format on
    return rows;
}

/// The table's name of a provider ("google" is "gemini" to the settings).
QString provider_key(const QString& provider) {
    const QString p = provider.trimmed().toLower();
    return p == QLatin1String("google") ? QStringLiteral("gemini") : p;
}

const ProviderRow* provider_row(const QString& provider) {
    static const QHash<QString, const ProviderRow*> index = [] {
        QHash<QString, const ProviderRow*> by_id;
        for (const ProviderRow& row : provider_rows())
            by_id.insert(QString::fromLatin1(row.id), &row);
        return by_id;
    }();
    return index.value(provider_key(provider), nullptr);
}

/// What the request paths are appended to. Users paste an address in many forms: a server's root,
/// with a slash at the end, or a whole endpoint out of a code sample.
QString provider_api_root(const QString& p, const QString& base_url) {
    QString root = base_url.trimmed();
    if (root.isEmpty()) {
        const ProviderRow* row = provider_row(p);
        root = row ? QString::fromLatin1(row->api) : QString();
    }
    if (root.isEmpty())
        return {};
    if (p == QLatin1String("azure")) {
        // Azure's portal shows a resource, a project and a deployment address. Its API for all of them:
        // https://learn.microsoft.com/azure/foundry/openai/api-version-lifecycle
        const QUrl url(root);
        if (url.host().endsWith(QLatin1String(".azure.com"), Qt::CaseInsensitive))
            return url.scheme() + QStringLiteral("://") + url.authority() + QStringLiteral("/openai/v1");
    }
    while (root.endsWith(QLatin1Char('/')))
        root.chop(1);
    for (const QLatin1String endpoint : {QLatin1String("/chat/completions"), QLatin1String("/messages")})
        if (root.endsWith(endpoint))
            return root.chopped(endpoint.size());
    // DeepInfra and Gemini's OpenAI-compatible API have the version before the last part.
    static const QRegularExpression versioned(QStringLiteral("/v\\d+[a-zA-Z]*(?:/openai)?$"));
    if (!versioned.match(root).hasMatch())
        root += p == QLatin1String("gemini") ? QStringLiteral("/v1beta") : QStringLiteral("/v1");
    return root;
}

} // namespace

const QStringList& ProviderCatalog::known_providers() {
    static const QStringList ids = [] {
        QStringList out;
        for (const ProviderRow& row : provider_rows())
            out << QString::fromLatin1(row.id);
        return out;
    }();
    return ids;
}

// AtlasCloud is banned by Fincept and has been removed as a provider. This hard
// block ensures it stays unreachable even if someone re-adds "atlascloud" to a
// config row by hand or points an OpenAI-compatible provider's base_url at
// api.atlascloud.ai.
bool ProviderCatalog::is_blocked(const QString& provider, const QString& base_url) {
    if (provider.toLower() == "atlascloud")
        return true;
    return base_url.toLower().contains(QStringLiteral("atlascloud"));
}

bool ProviderCatalog::is_harness(const QString& provider) {
    return provider.startsWith(QLatin1String("harness:"), Qt::CaseInsensitive) && provider.size() > 8;
}

QString ProviderCatalog::harness_id(const QString& provider) {
    return is_harness(provider) ? provider.mid(8).toLower() : QString();
}

QString ProviderCatalog::display_name(const QString& provider_id) {
    if (is_harness(provider_id)) {
        // The registry's descriptor is the source of the full name; this is the
        // short form for lists that only have the provider string.
        static const QHash<QString, QString> kHarnessNames = {
            {"claude", "Claude Code"},     {"codex", "Codex"},       {"grok", "Grok"},      {"cursor", "Cursor"},
            {"copilot", "GitHub Copilot"}, {"gemini", "Gemini CLI"}, {"qwen", "Qwen Code"},
        };
        const QString id = harness_id(provider_id);
        return kHarnessNames.value(id, id) + QStringLiteral(" (harness)");
    }
    if (const ProviderRow* row = provider_row(provider_id))
        return QString::fromLatin1(row->name);
    // One the user set up: its name with a capital letter.
    if (provider_id.isEmpty())
        return provider_id;
    QString s = provider_id;
    s[0] = s[0].toUpper();
    return s;
}

QString ProviderCatalog::default_base_url(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row && row->address == ProviderRow::Address::Filled ? QString::fromLatin1(row->api) : QString();
}

QStringList ProviderCatalog::fallback_models(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row ? row->models : QStringList();
}

bool ProviderCatalog::requires_api_key(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row && row->key == ProviderRow::Key::Needed;
}

bool ProviderCatalog::is_local(const QString& provider) {
    return ModelPrices::is_local(provider);
}

bool ProviderCatalog::is_custom(const QString& provider) {
    return !provider.trimmed().isEmpty() && !provider_row(provider) && !is_harness(provider);
}

QString ProviderCatalog::custom_id(const QString& name) {
    static const QRegularExpression other(QStringLiteral("[^\\p{L}\\p{N}]+")); // letters of any script
    QString id = name.trimmed().toLower().replace(other, QStringLiteral("-")).left(40);
    while (id.startsWith(QLatin1Char('-')))
        id.remove(0, 1);
    while (id.endsWith(QLatin1Char('-')))
        id.chop(1);
    // Names the agents read as another provider (model_facts.py), besides the table's own.
    static const QStringList taken = {
        QStringLiteral("google"),    QStringLiteral("claude"),   QStringLiteral("gpt"), QStringLiteral("moonshot"),
        QStringLiteral("dashscope"), QStringLiteral("vertexai"), QStringLiteral("aws"), QStringLiteral("ibm")};
    return provider_row(id) || taken.contains(id) || is_blocked(id) ? QString() : id;
}

QString ProviderCatalog::key_page(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row ? QString::fromLatin1(row->key_page) : QString();
}

QString ProviderCatalog::china_base_url(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row ? QString::fromLatin1(row->china_api) : QString();
}

QString ProviderCatalog::key_variable(const QString& provider) {
    const ProviderRow* row = provider_row(provider);
    return row ? QString::fromLatin1(row->key_variable) : QString();
}

std::pair<QByteArray, QByteArray> ProviderCatalog::auth_header(const QString& provider, const QString& api_key) {
    const QByteArray key = api_key.toUtf8();
    if (key.isEmpty())
        return {};
    const QString p = provider_key(provider);
    if (p == QLatin1String("anthropic"))
        return {"x-api-key", key};
    if (p == QLatin1String("gemini"))
        return {"x-goog-api-key", key};
    if (p == QLatin1String("azure"))
        return {"api-key", key};
    if (p == QLatin1String("fincept"))
        return {"X-API-Key", key};
    return {"Authorization", "Bearer " + key};
}

bool ProviderCatalog::is_openai_compatible(const QString& provider) {
    const QString p = provider_key(provider);
    return p != QLatin1String("anthropic") && p != QLatin1String("gemini") && p != QLatin1String("fincept") &&
           !is_harness(p);
}

// Third-party brand colours, written for the dark theme. They are stored with
// arena agents, so they are fixed values; screens draw them through
// ui::colors::legible() / tint().
QString ProviderCatalog::brand_color(const QString& provider) {
    // Harnesses carry their vendor's colour.
    static const QHash<QString, QString> kHarnessColors = {{"harness:claude", "#D97757"}, {"harness:codex", "#10A37F"}};
    const QString p = provider_key(provider);
    if (const ProviderRow* row = provider_row(p))
        return QString::fromLatin1(row->color);
    if (const auto it = kHarnessColors.constFind(p); it != kHarnessColors.constEnd())
        return it.value();
    // Unknown provider: one of the dark preset's categorical chart colours
    // (fixed values, never the active theme's), picked by name.
    const auto& palette = ui::THEME_OBSIDIAN.chart_palette;
    return QString::fromLatin1(palette[static_cast<size_t>(qHash(p) % palette.size())]);
}

QString ProviderCatalog::chat_endpoint(const QString& provider, const QString& base_url, const QString& model) {
    const QString p = provider_key(provider);
    if (p == QLatin1String("fincept") || is_harness(p))
        return {}; // fincept: the caller composes AppConfig::api_base_url() + "/research/chat"
    // Gemini's body is not OpenAI-shaped, so a custom address gets the native path as well.
    if (p == QLatin1String("gemini") && base_url.contains(QLatin1String(":generateContent")))
        return base_url.trimmed();
    const QString root = provider_api_root(p, base_url);
    if (root.isEmpty())
        return {};
    if (p == QLatin1String("gemini"))
        return root + QStringLiteral("/models/") + model + QStringLiteral(":generateContent");
    return root + (p == QLatin1String("anthropic") ? QStringLiteral("/messages") : QStringLiteral("/chat/completions"));
}

QString ProviderCatalog::models_endpoint(const QString& provider, const QString& base_url) {
    const QString p = provider_key(provider);
    if (p == QLatin1String("fincept") || is_harness(p) || is_blocked(p, base_url))
        return {};
    if (p == QLatin1String("ollama")) // its own list of what is installed
        return ollama_root(base_url) + QStringLiteral("/api/tags");
    if (base_url.contains(QLatin1String("/models")))
        return base_url.trimmed();
    const QString root = provider_api_root(p, base_url);
    // Bedrock's recommended endpoint answers chats only (bedrock-mantle has a list).
    if (root.isEmpty() || QUrl(root).host().startsWith(QLatin1String("bedrock-runtime.")))
        return {};
    if (p == QLatin1String("anthropic"))
        return root + QStringLiteral("/models?limit=1000");
    if (p == QLatin1String("gemini"))
        return root + QStringLiteral("/models?pageSize=1000");
    return root + QStringLiteral("/models");
}

QString ProviderCatalog::sdk_base_url(const QString& provider, const QString& base_url) {
    const QString p = provider_key(provider);
    if (base_url.trimmed().isEmpty())
        return default_base_url(p);
    if (p == QLatin1String("ollama"))
        return ollama_root(base_url);
    return is_openai_compatible(p) ? provider_api_root(p, base_url) : base_url.trimmed();
}

QString ProviderCatalog::ollama_root(const QString& base_url) {
    QString root = base_url.trimmed().isEmpty() ? default_base_url(QStringLiteral("ollama")) : base_url.trimmed();
    while (root.endsWith(QLatin1Char('/')))
        root.chop(1);
    static const QRegularExpression openai_part(QStringLiteral("/v1(?:/chat/completions)?$"));
    return root.remove(openai_part);
}

} // namespace fincept::ai_chat
