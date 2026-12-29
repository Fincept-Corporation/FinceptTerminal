// Unit tests for src/services/llm/ProviderCatalog.{h,cpp} (pure, Qt Core only): the table of model
// providers, where a request goes and which header carries the key.
//
// The addresses of the hosted providers were checked against their servers in December 2026: each
// answered a chat request that carried an invalid key with a refusal of the key.
#include "services/llm/ProviderCatalog.h"
#include "ui/theme/ThemeTokens.h"

#include <QSet>
#include <QTest>
#include <QUrl>

namespace fincept::ui {
const ThemeTokens THEME_OBSIDIAN{}; // only its chart palette is read, for a provider without a colour
}

using fincept::ai_chat::ProviderCatalog;

class TstProviderCatalog : public QObject {
    Q_OBJECT

  private slots:
    void every_row_is_complete();
    void requests_go_to_the_providers_own_address_data();
    void requests_go_to_the_providers_own_address();
    void an_address_is_taken_in_every_form_users_paste_data();
    void an_address_is_taken_in_every_form_users_paste();
    void azure_needs_an_address();
    void model_lists();
    void what_the_agents_are_given();
    void the_key_travels_in_the_right_header();
    void who_needs_a_key();
    void providers_the_user_names();
    void the_banned_provider_stays_unreachable();
};

void TstProviderCatalog::every_row_is_complete() {
    QSet<QString> ids, names;
    for (const QString& id : ProviderCatalog::known_providers()) {
        QVERIFY2(id == id.toLower() && !ids.contains(id), qPrintable(id));
        ids.insert(id);
        const QString name = ProviderCatalog::display_name(id);
        QVERIFY2(!name.isEmpty() && !names.contains(name), qPrintable(id));
        names.insert(name);
        QVERIFY2(ProviderCatalog::brand_color(id).startsWith(QLatin1Char('#')), qPrintable(id));
        QVERIFY2(!ProviderCatalog::key_variable(id).isEmpty(), qPrintable(id));
        QVERIFY2(!ProviderCatalog::is_custom(id), qPrintable(id));
        const QStringList models = ProviderCatalog::fallback_models(id);
        QCOMPARE(QSet<QString>(models.begin(), models.end()).size(), models.size());
        for (const QString& page : {ProviderCatalog::key_page(id), ProviderCatalog::china_base_url(id)})
            QVERIFY2(page.isEmpty() || (QUrl(page).isValid() && page.startsWith(QLatin1String("https://"))),
                     qPrintable(id));
    }
    QVERIFY(ids.size() >= 30);
}

void TstProviderCatalog::requests_go_to_the_providers_own_address_data() {
    QTest::addColumn<QString>("chat");
    const auto row = [](const char* id, const char* chat) { QTest::newRow(id) << QString::fromLatin1(chat); };
    row("openai", "https://api.openai.com/v1/chat/completions");
    row("anthropic", "https://api.anthropic.com/v1/messages");
    row("gemini", "https://generativelanguage.googleapis.com/v1beta/models/m:generateContent");
    row("google", "https://generativelanguage.googleapis.com/v1beta/models/m:generateContent");
    row("groq", "https://api.groq.com/openai/v1/chat/completions");
    row("deepseek", "https://api.deepseek.com/v1/chat/completions");
    row("openrouter", "https://openrouter.ai/api/v1/chat/completions");
    row("xai", "https://api.x.ai/v1/chat/completions");
    row("mistral", "https://api.mistral.ai/v1/chat/completions");
    row("cohere", "https://api.cohere.ai/compatibility/v1/chat/completions");
    row("qwen", "https://dashscope-intl.aliyuncs.com/compatible-mode/v1/chat/completions");
    row("zai", "https://api.z.ai/api/paas/v4/chat/completions");
    row("kimi", "https://api.moonshot.ai/v1/chat/completions");
    row("minimax", "https://api.minimax.io/v1/chat/completions");
    row("together", "https://api.together.ai/v1/chat/completions");
    row("fireworks", "https://api.fireworks.ai/inference/v1/chat/completions");
    row("cerebras", "https://api.cerebras.ai/v1/chat/completions");
    row("nvidia", "https://integrate.api.nvidia.com/v1/chat/completions");
    row("sambanova", "https://api.sambanova.ai/v1/chat/completions");
    row("huggingface", "https://router.huggingface.co/v1/chat/completions");
    row("deepinfra", "https://api.deepinfra.com/v1/openai/chat/completions");
    row("novita", "https://api.novita.ai/openai/v1/chat/completions");
    row("siliconflow", "https://api.siliconflow.com/v1/chat/completions");
    row("nebius", "https://api.tokenfactory.nebius.com/v1/chat/completions");
    row("bedrock", "https://bedrock-runtime.us-east-1.amazonaws.com/openai/v1/chat/completions");
    row("ollama", "http://localhost:11434/v1/chat/completions");
    row("lmstudio", "http://localhost:1234/v1/chat/completions");
    row("vllm", "http://localhost:8000/v1/chat/completions");
    row("llama_cpp", "http://localhost:9931/v1/chat/completions");
    row("astraflow", "https://api-us-ca.umodelverse.ai/v1/chat/completions");
    row("astraflow_cn", "https://api.modelverse.cn/v1/chat/completions");
    row("aihubmix", "https://aihubmix.com/v1/chat/completions");
    row("azure", "");
    row("fincept", "");
    row("harness:claude", "");
}

void TstProviderCatalog::requests_go_to_the_providers_own_address() {
    QFETCH(QString, chat);
    const QString id = QString::fromLatin1(QTest::currentDataTag());
    QCOMPARE(ProviderCatalog::chat_endpoint(id, {}, QStringLiteral("m")), chat);
    // The same when Settings has filled the address in, and with the field's old upper-case ids.
    QCOMPARE(ProviderCatalog::chat_endpoint(id.toUpper(), ProviderCatalog::default_base_url(id), QStringLiteral("m")),
             chat);
}

void TstProviderCatalog::an_address_is_taken_in_every_form_users_paste_data() {
    QTest::addColumn<QString>("provider");
    QTest::addColumn<QString>("address");
    QTest::addColumn<QString>("chat");
    const auto row = [](const char* provider, const char* address, const char* chat) {
        QTest::newRow(address) << QString::fromLatin1(provider) << QString::fromLatin1(address)
                               << QString::fromLatin1(chat);
    };
    row("my-server", "http://localhost:1234", "http://localhost:1234/v1/chat/completions");
    row("my-server", "http://localhost:1234/", "http://localhost:1234/v1/chat/completions");
    row("my-server", " http://localhost:1234/v1/ ", "http://localhost:1234/v1/chat/completions");
    row("my-server", "https://p.example/v1/chat/completions", "https://p.example/v1/chat/completions");
    row("my-server", "https://p.example/api/chat/completions", "https://p.example/api/chat/completions");
    row("zai", "https://open.bigmodel.cn/api/paas/v4", "https://open.bigmodel.cn/api/paas/v4/chat/completions");
    row("my-server", "https://generativelanguage.googleapis.com/v1beta/openai/",
        "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions");
    row("anthropic", "https://proxy.local", "https://proxy.local/v1/messages");
    row("anthropic", "https://api.minimax.io/anthropic/v1/messages", "https://api.minimax.io/anthropic/v1/messages");
    row("gemini", "https://gw.example.com", "https://gw.example.com/v1beta/models/m:generateContent");
    row("ollama", "http://192.168.1.5:11434", "http://192.168.1.5:11434/v1/chat/completions");
    row("ollama", "https://ollama.com/v1", "https://ollama.com/v1/chat/completions");
    // Azure's portal shows a resource, a project and a deployment; all have the same API.
    row("azure", "https://r.openai.azure.com/", "https://r.openai.azure.com/openai/v1/chat/completions");
    row("azure", "https://r.openai.azure.com/openai/v1/", "https://r.openai.azure.com/openai/v1/chat/completions");
    row("azure", "https://r.services.ai.azure.com/api/projects/p",
        "https://r.services.ai.azure.com/openai/v1/chat/completions");
    row("azure", "https://r.openai.azure.com/openai/deployments/d/chat/completions?api-version=2024-10-21",
        "https://r.openai.azure.com/openai/v1/chat/completions");
    row("azure", "https://gateway.example.com/azure/v1", "https://gateway.example.com/azure/v1/chat/completions");
}

void TstProviderCatalog::an_address_is_taken_in_every_form_users_paste() {
    QFETCH(QString, provider);
    QFETCH(QString, address);
    QFETCH(QString, chat);
    QCOMPARE(ProviderCatalog::chat_endpoint(provider, address, QStringLiteral("m")), chat);
}

void TstProviderCatalog::azure_needs_an_address() {
    QVERIFY(ProviderCatalog::default_base_url(QStringLiteral("azure")).isEmpty());
    QVERIFY(ProviderCatalog::chat_endpoint(QStringLiteral("azure"), QStringLiteral("  "), {}).isEmpty());
    QVERIFY(ProviderCatalog::chat_endpoint(QStringLiteral("my-server"), {}, {}).isEmpty());
    QVERIFY(ProviderCatalog::models_endpoint(QStringLiteral("my-server"), {}).isEmpty());
}

void TstProviderCatalog::model_lists() {
    const auto list = [](const char* provider, const char* address = "") {
        return ProviderCatalog::models_endpoint(QString::fromLatin1(provider), QString::fromLatin1(address));
    };
    QCOMPARE(list("openai"), QStringLiteral("https://api.openai.com/v1/models"));
    QCOMPARE(list("anthropic"), QStringLiteral("https://api.anthropic.com/v1/models?limit=1000"));
    QCOMPARE(list("gemini"), QStringLiteral("https://generativelanguage.googleapis.com/v1beta/models?pageSize=1000"));
    QCOMPARE(list("gemini", "https://gw.example.com"),
             QStringLiteral("https://gw.example.com/v1beta/models?pageSize=1000"));
    // An address that was cleared used to be "Unknown provider" for these.
    QCOMPARE(list("minimax"), QStringLiteral("https://api.minimax.io/v1/models"));
    QCOMPARE(list("astraflow"), QStringLiteral("https://api-us-ca.umodelverse.ai/v1/models"));
    QCOMPARE(list("fireworks"), QStringLiteral("https://api.fireworks.ai/inference/v1/models"));
    QCOMPARE(list("ollama"), QStringLiteral("http://localhost:11434/api/tags"));
    QCOMPARE(list("ollama", "http://box:11434/v1/"), QStringLiteral("http://box:11434/api/tags"));
    QCOMPARE(list("lmstudio", "http://localhost:1234"), QStringLiteral("http://localhost:1234/v1/models"));
    QCOMPARE(list("my-server", "https://p.example/v1/chat/completions"), QStringLiteral("https://p.example/v1/models"));
    QCOMPARE(list("my-server", "https://p.example/x/models"), QStringLiteral("https://p.example/x/models"));
    QVERIFY(list("bedrock").isEmpty());                                      // answers chats only …
    QCOMPARE(list("bedrock", "https://bedrock-mantle.us-east-1.api.aws/v1"), // … and this one lists
             QStringLiteral("https://bedrock-mantle.us-east-1.api.aws/v1/models"));
    QVERIFY(list("fincept").isEmpty());
    QVERIFY(list("harness:codex").isEmpty());
}

void TstProviderCatalog::what_the_agents_are_given() {
    const auto sdk = [](const char* provider, const char* address = "") {
        return ProviderCatalog::sdk_base_url(QString::fromLatin1(provider), QString::fromLatin1(address));
    };
    QVERIFY(sdk("openai").isEmpty()); // the agents know these addresses
    QCOMPARE(sdk("zai"), QStringLiteral("https://api.z.ai/api/paas/v4"));
    QCOMPARE(sdk("my-server", "http://localhost:1234"), QStringLiteral("http://localhost:1234/v1"));
    QCOMPARE(sdk("my-server", "https://p.example/v1/chat/completions"), QStringLiteral("https://p.example/v1"));
    QCOMPARE(sdk("azure", "https://r.openai.azure.com"), QStringLiteral("https://r.openai.azure.com/openai/v1"));
    QCOMPARE(sdk("ollama", "http://box:11434/v1"), QStringLiteral("http://box:11434"));
    QCOMPARE(sdk("ollama"), QStringLiteral("http://localhost:11434"));
    QCOMPARE(sdk("anthropic", "https://api.minimax.io/anthropic"), QStringLiteral("https://api.minimax.io/anthropic"));
}

void TstProviderCatalog::the_key_travels_in_the_right_header() {
    const auto header = [](const char* provider, const char* key = "k") {
        const auto [name, value] =
            ProviderCatalog::auth_header(QString::fromLatin1(provider), QString::fromLatin1(key));
        return name.isEmpty() ? QByteArray() : name + ": " + value;
    };
    QCOMPARE(header("anthropic"), QByteArray("x-api-key: k"));
    QCOMPARE(header("gemini"), QByteArray("x-goog-api-key: k"));
    QCOMPARE(header("google"), QByteArray("x-goog-api-key: k"));
    QCOMPARE(header("azure"), QByteArray("api-key: k"));
    QCOMPARE(header("fincept"), QByteArray("X-API-Key: k"));
    for (const char* id : {"openai", "mistral", "bedrock", "ollama", "my-server"})
        QCOMPARE(header(id), QByteArray("Authorization: Bearer k"));
    QVERIFY(header("ollama", "").isEmpty());
}

void TstProviderCatalog::who_needs_a_key() {
    for (const char* id : {"openai", "google", "azure", "bedrock", "zai"})
        QVERIFY2(ProviderCatalog::requires_api_key(QString::fromLatin1(id)), id);
    for (const char* id : {"ollama", "lmstudio", "vllm", "llama_cpp", "fincept", "harness:claude", "my-server"})
        QVERIFY2(!ProviderCatalog::requires_api_key(QString::fromLatin1(id)), id);
    for (const char* id : {"ollama", "lmstudio", "vllm", "llama_cpp"})
        QVERIFY2(ProviderCatalog::is_local(QString::fromLatin1(id)), id);
    QVERIFY(!ProviderCatalog::is_local(QStringLiteral("my-server"))); // it may well cost money
}

void TstProviderCatalog::providers_the_user_names() {
    const auto id = [](const char* name) { return ProviderCatalog::custom_id(QString::fromUtf8(name)); };
    QCOMPARE(id("My Server"), QStringLiteral("my-server"));
    QCOMPARE(id("  LiteLLM (office) "), QStringLiteral("litellm-office"));
    QCOMPARE(id("\xe6\x88\x91\xe7\x9a\x84 1"), QString::fromUtf8("\xe6\x88\x91\xe7\x9a\x84-1")); // any script
    QCOMPARE(id("harness:claude"), QStringLiteral("harness-claude"));
    for (const char* taken : {"", " - ", "OpenAI", "google", "Claude", "atlascloud", "Mistral"})
        QVERIFY2(id(taken).isEmpty(), taken);
    QVERIFY(ProviderCatalog::is_custom(QStringLiteral("my-server")));
    QVERIFY(ProviderCatalog::is_openai_compatible(QStringLiteral("my-server")));
    QCOMPARE(ProviderCatalog::display_name(QStringLiteral("my-server")), QStringLiteral("My-server"));
    QVERIFY(ProviderCatalog::fallback_models(QStringLiteral("my-server")).isEmpty());
    for (const char* not_custom : {"", "google", "harness:claude", "OPENAI"})
        QVERIFY2(!ProviderCatalog::is_custom(QString::fromLatin1(not_custom)), not_custom);
}

void TstProviderCatalog::the_banned_provider_stays_unreachable() {
    QVERIFY(ProviderCatalog::is_blocked(QStringLiteral("AtlasCloud")));
    QVERIFY(ProviderCatalog::is_blocked(QStringLiteral("openai"), QStringLiteral("https://api.atlascloud.ai/v1")));
    QVERIFY(ProviderCatalog::models_endpoint(QStringLiteral("x"), QStringLiteral("https://api.atlascloud.ai/v1"))
                .isEmpty());
    QVERIFY(!ProviderCatalog::known_providers().contains(QStringLiteral("atlascloud")));
}

QTEST_GUILESS_MAIN(TstProviderCatalog)
#include "tst_provider_catalog.moc"
