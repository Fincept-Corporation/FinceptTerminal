// Unit tests for src/services/llm/ModelCatalog.{h,cpp} (pure, Qt Core only): the output cap of a
// model and the limit one request is sent with. The rule under test: a cap is either known (the
// provider's own list, or the documented table) or unknown (0) — never a guess, and only a known
// one may lower the number the user set.

#include "services/llm/ModelCatalog.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTest>

#include <cmath>
#include <initializer_list>
#include <optional>
#include <utility>

using fincept::ai_chat::ModelCatalog;
using fincept::ai_chat::ModelFacts;

namespace {
/// A model list that only states output caps.
QHash<QString, ModelFacts> caps(std::initializer_list<std::pair<const char*, int>> list) {
    QHash<QString, ModelFacts> out;
    for (const auto& [model, tokens] : list)
        out[QString::fromLatin1(model)].output_cap = tokens;
    return out;
}
int cap(const char* provider, const char* model) {
    return ModelCatalog::output_cap(QString::fromLatin1(provider), QString::fromLatin1(model));
}
int limit(const char* provider, const char* model, int user, bool streamed) {
    return ModelCatalog::reply_limit(QString::fromLatin1(provider), QString::fromLatin1(model), user, streamed);
}
} // namespace

class TstModelCatalog : public QObject {
    Q_OBJECT

  private slots:
    void documented_models();
    void dated_ids_find_their_model();
    void unknown_models_stay_unknown();
    void learned_caps_win();
    void user_limit_is_only_lowered_to_a_known_cap();
    void unset_limit_per_provider();
    void harnesses_get_no_limit();
    void openai_shaped_bodies();
    void what_a_model_takes_in();
    void pictures_and_pdfs();
    void attached_text_fits_the_model();
    void who_takes_a_temperature_data();
    void who_takes_a_temperature();
    void the_temperature_that_is_sent();
    void a_temperature_stays_on_the_providers_scale();
};

void TstModelCatalog::documented_models() {
    QCOMPARE(cap("anthropic", "claude-opus-5-6"), 128000);
    QCOMPARE(cap("anthropic", "claude-opus-4-5"), 64000);
    // The old table gave these two 64000 — more than the API accepts.
    QCOMPARE(cap("anthropic", "claude-opus-4-1"), 32000);
    QCOMPARE(cap("anthropic", "claude-opus-4"), 32000);
    QCOMPARE(cap("openai", "gpt-4o"), 16384);
    QCOMPARE(cap("groq", "openai/gpt-oss-120b"), 65536);
    QCOMPARE(cap("gemini", "gemini-3.8-flash"), 65536);
    QCOMPARE(cap("google", "gemini-3.8-flash"), 65536); // the other name of the same provider
    QCOMPARE(cap("deepseek", "deepseek-flash"), 393216);
    QCOMPARE(cap("fincept", "MiniMax-M2.7"), 8192);
    QCOMPARE(cap("fincept", ""), 8192);
    QCOMPARE(cap("Anthropic", " Claude-Opus-5-6 "), 128000);
}

void TstModelCatalog::dated_ids_find_their_model() {
    QCOMPARE(cap("anthropic", "claude-haiku-4-5-20251001"), 64000);
    QCOMPARE(cap("anthropic", "claude-opus-4-20250514"), 32000);
    QCOMPARE(cap("openai", "gpt-4o-2024-08-06"), 16384);
    QCOMPARE(cap("openai", "gpt-4o-mini-2024-07-18"), 16384);
    QCOMPARE(cap("openai", "gpt-4.1-mini-2025-04-14"), 32768);
}

void TstModelCatalog::unknown_models_stay_unknown() {
    // Another model whose name merely starts like a known one is not that model.
    QCOMPARE(cap("anthropic", "claude-opus-4-9"), 0);
    QCOMPARE(cap("anthropic", "claude-opus-6"), 0);
    QCOMPARE(cap("openai", "gpt-4o-audio-preview"), 0);
    QCOMPARE(cap("openai", "gpt-9"), 0);
    QCOMPARE(cap("gemini", "gemini-9-flash"), 0);
    QCOMPARE(cap("ollama", "llama3.2:latest"), 0);
    QCOMPARE(cap("openrouter", "anthropic/claude-opus-5.6"), 0); // its routes have their own caps
    QCOMPARE(cap("nobody", "claude-opus-5-6"), 0);
    QCOMPARE(cap("", ""), 0);
}

void TstModelCatalog::learned_caps_win() {
    QCOMPARE(cap("anthropic", "claude-test-1"), 0);
    ModelCatalog::learn(QStringLiteral("anthropic"),
                        caps({{"claude-test-1", 96000}, {"claude-test-2", 0}, {"claude-test-3", -5}}));
    QCOMPARE(cap("anthropic", "claude-test-1"), 96000);
    QCOMPARE(cap("anthropic", "CLAUDE-TEST-1"), 96000);
    QCOMPARE(cap("anthropic", "claude-test-2"), 0); // not a cap
    QCOMPARE(cap("anthropic", "claude-test-3"), 0);
    QCOMPARE(cap("openai", "claude-test-1"), 0); // per provider

    ModelCatalog::learn(QStringLiteral("groq"), caps({{"qwen/qwen3.8-27b", 40960}}));
    QCOMPARE(cap("groq", "qwen/qwen3.8-27b"), 40960); // newer than the table
    // The Fincept ceiling is the server's, not a model's.
    ModelCatalog::learn(QStringLiteral("fincept"), caps({{"m", 100000}}));
    QCOMPARE(cap("fincept", "m"), 8192);
}

void TstModelCatalog::user_limit_is_only_lowered_to_a_known_cap() {
    QCOMPARE(limit("anthropic", "claude-opus-5-6", 5000, true), 5000);
    QCOMPARE(limit("anthropic", "claude-opus-5-6", 5000, false), 5000);
    QCOMPARE(limit("anthropic", "claude-opus-4-5", 90000, true), 64000);
    QCOMPARE(limit("openai", "gpt-4o", 100000, true), 16384);
    // Unknown model: the user's word stands (it used to be cut to a guessed 8192).
    QCOMPARE(limit("anthropic", "claude-opus-7", 100000, true), 100000);
    QCOMPARE(limit("anthropic", "claude-opus-7", 100000, false), 100000);
    QCOMPARE(limit("openai", "gpt-9", 100000, true), 100000);
    QCOMPARE(limit("ollama", "llama3.2", 3000, true), 3000);
    QCOMPARE(limit("fincept", "x", 20000, false), 8192);
    QCOMPARE(limit("fincept", "x", 700, false), 700);
}

void TstModelCatalog::unset_limit_per_provider() {
    // Required by the API: the whole cap when the reply streams, what fits the wait when it
    // arrives in one piece.
    QCOMPARE(limit("anthropic", "claude-opus-5-6", 0, true), 128000);
    QCOMPARE(limit("anthropic", "claude-opus-5-6", 0, false), 20000);
    QCOMPARE(limit("anthropic", "claude-opus-7", 0, true), 32000);
    QCOMPARE(limit("anthropic", "claude-opus-7", 0, false), 20000);
    QCOMPARE(limit("fincept", "x", 0, true), 8192);
    // Everyone else applies the model's own default when nothing is sent.
    for (const char* p : {"openai", "xai", "groq", "kimi", "minimax", "gemini", "google", "ollama"}) {
        QVERIFY2(limit(p, "some-model", 0, true) == 0, p);
        QVERIFY2(limit(p, "some-model", 0, false) == 0, p);
        QVERIFY2(limit(p, "some-model", -1, false) == 0, p);
    }
    QCOMPARE(limit("openai", "gpt-4o", 0, true), 0);
    // DeepSeek's own default is 8K without thinking.
    QCOMPARE(limit("deepseek", "deepseek-flash", 0, true), 65536);
    QCOMPARE(limit("deepseek", "deepseek-next", 0, true), 0);
    // Gateways: a moderate number, lower when the route is known to allow less.
    QCOMPARE(limit("openrouter", "vendor/model", 0, true), 16384);
    ModelCatalog::learn(QStringLiteral("openrouter"), caps({{"vendor/small", 4096}, {"vendor/large", 128000}}));
    QCOMPARE(limit("openrouter", "vendor/small", 0, true), 4096);
    QCOMPARE(limit("openrouter", "vendor/large", 0, true), 16384);
    QCOMPARE(limit("openrouter", "vendor/large", 50000, true), 50000);
    QCOMPARE(limit("aihubmix", "gpt-4o", 0, false), 16384);
}

void TstModelCatalog::harnesses_get_no_limit() {
    QCOMPARE(cap("harness:claude", "claude-opus-5-6"), 0);
    QCOMPARE(limit("harness:claude", "claude-opus-5-6", 0, true), 0);
    QCOMPARE(limit("harness:codex", "x", 5000, true), 0);
}

void TstModelCatalog::openai_shaped_bodies() {
    const auto body = [](const char* provider, const char* model, int user, const QJsonObject& given) {
        QJsonObject b = given;
        ModelCatalog::set_openai_limit(b, QString::fromLatin1(provider), QString::fromLatin1(model), user);
        return b;
    };
    const QString current = QStringLiteral("max_completion_tokens");
    const QString older = QStringLiteral("max_tokens");
    const QJsonObject plain{{"model", "m"}};

    QCOMPARE(body("openai", "gpt-6.2-sol", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("xai", "grok-5", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("groq", "openai/gpt-oss-120b", 9000, plain), (QJsonObject{{"model", "m"}, {older, 9000}}));
    // AIHubMix passes parameters on unchanged, so the model behind it decides.
    QCOMPARE(body("aihubmix", "GPT-5.1", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("aihubmix", "o3-mini", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("aihubmix", "claude-opus-5-6", 9000, plain), (QJsonObject{{"model", "m"}, {older, 9000}}));

    // A deployment at Azure has the name its owner gave it; elsewhere OpenAI's reasoning models are
    // known by their name. OpenRouter translates the older field itself.
    QCOMPARE(body("azure", "my-deployment", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("my-gateway", "openai/gpt-6.2-sol", 9000, plain), (QJsonObject{{"model", "m"}, {current, 9000}}));
    QCOMPARE(body("my-gateway", "gpt-oss-120b", 9000, plain), (QJsonObject{{"model", "m"}, {older, 9000}}));
    QCOMPARE(body("openrouter", "openai/gpt-6.2-sol", 9000, plain), (QJsonObject{{"model", "m"}, {older, 9000}}));
    QCOMPARE(body("mistral", "mistral-large-latest", 9000, plain), (QJsonObject{{"model", "m"}, {older, 9000}}));

    // Nothing limits the reply: neither field, and no other key appears ("stream": null is not
    // valid everywhere). A field left from an earlier body is taken out.
    QCOMPARE(body("openai", "gpt-6.2-sol", 0, plain), plain);
    QCOMPARE(body("kimi", "kimi-k3", 0, QJsonObject{{"model", "m"}, {older, 4096}, {current, 1}}), plain);
    // "stream" is read, not changed.
    const QJsonObject streamed{{"model", "m"}, {"stream", true}};
    QCOMPARE(body("openai", "gpt-6.2-sol", 0, streamed), streamed);
}

void TstModelCatalog::what_a_model_takes_in() {
    const auto context = [](const char* provider, const char* model) {
        return ModelCatalog::context_window(QString::fromLatin1(provider), QString::fromLatin1(model));
    };
    QCOMPARE(context("anthropic", "claude-opus-5-6"), 1000000);
    QCOMPARE(context("anthropic", "claude-haiku-4-5-20251001"), 200000);
    QCOMPARE(context("openai", "gpt-6.2-sol"), 1050000);
    QCOMPARE(context("openai", "gpt-5.4"), 0); // listed, but its context was not looked up
    QCOMPARE(context("ollama", "llama3.2"), 0);

    // One list tells the context, another one the cap: neither forgets the other.
    ModelFacts first;
    first.context_window = 65536;
    ModelCatalog::learn(QStringLiteral("groq"), {{QStringLiteral("two-lists"), first}});
    ModelCatalog::learn(QStringLiteral("groq"), caps({{"two-lists", 8000}}));
    QCOMPARE(context("groq", "two-lists"), 65536);
    QCOMPARE(cap("groq", "two-lists"), 8000);
}

void TstModelCatalog::pictures_and_pdfs() {
    using Reads = ModelFacts::Reads;
    const auto images = [](const char* provider, const char* model) {
        return ModelCatalog::reads_images(QString::fromLatin1(provider), QString::fromLatin1(model));
    };
    const auto pdfs = [](const char* provider, const char* model) {
        return ModelCatalog::reads_pdfs(QString::fromLatin1(provider), QString::fromLatin1(model));
    };
    QVERIFY(images("anthropic", "claude-opus-9") == Reads::Yes && pdfs("anthropic", "claude-opus-9") == Reads::Yes);
    QVERIFY(images("google", "gemini-4-carbon") == Reads::Yes && pdfs("gemini", "gemini-4-carbon") == Reads::Yes);
    QVERIFY(images("openai", "gpt-6.2-sol") == Reads::Yes && pdfs("openai", "gpt-6.2-sol") == Reads::Yes);
    QVERIFY(images("openai", "gpt-3.5-turbo") == Reads::Unknown && pdfs("openai", "gpt-3.5-turbo") == Reads::Unknown);
    QVERIFY(images("groq", "qwen/qwen3.8-27b") == Reads::Yes && pdfs("groq", "qwen/qwen3.8-27b") == Reads::No);
    QVERIFY(images("groq", "openai/gpt-oss-120b") == Reads::No);
    QVERIFY(images("fincept", "MiniMax-M2.7") == Reads::No && pdfs("fincept", "MiniMax-M2.7") == Reads::No);
    QVERIFY(images("harness:claude", "claude-opus-5-6") == Reads::No && pdfs("harness:claude", "x") == Reads::No);
    QVERIFY(images("deepseek", "deepseek-flash") == Reads::Unknown && pdfs("deepseek", "deepseek-flash") == Reads::No);

    QVERIFY(images("openrouter", "vendor/seeing") == Reads::Unknown);
    ModelFacts seeing;
    seeing.images = Reads::Yes;
    seeing.pdfs = Reads::No;
    ModelCatalog::learn(QStringLiteral("openrouter"), {{QStringLiteral("vendor/seeing"), seeing}});
    QVERIFY(images("openrouter", "vendor/seeing") == Reads::Yes && pdfs("openrouter", "vendor/seeing") == Reads::No);
}

void TstModelCatalog::attached_text_fits_the_model() {
    const auto room = [](const char* provider, const char* model) {
        return static_cast<int>(
            ModelCatalog::attached_text_limit(QString::fromLatin1(provider), QString::fromLatin1(model)));
    };
    QCOMPARE(room("anthropic", "claude-haiku-4-5"), 200000);
    QCOMPARE(room("anthropic", "claude-opus-5-6"), 400000); // enough, whatever the context
    QCOMPARE(room("openai", "gpt-9"), 128000);              // not known: what current models take at least
    QCOMPARE(room("ollama", "llama3.2"), 4096);
    QCOMPARE(room("lmstudio", "qwen3"), 16384); // small as well, but it does not say how small
    ModelFacts local;
    local.context_window = 32768;
    ModelCatalog::learn(QStringLiteral("ollama"), {{QStringLiteral("llama3.2"), local}});
    QCOMPARE(room("ollama", "llama3.2"), 32768);
    QVERIFY(room("fincept", "MiniMax-M2.7") < 50000 * 2 / 3); // its server's limit, less the instructions
}

void TstModelCatalog::who_takes_a_temperature_data() {
    QTest::addColumn<QString>("provider");
    QTest::addColumn<QString>("model");
    QTest::addColumn<QJsonValue>("takes");
    QFile file(QStringLiteral(FINCEPT_SOURCE_DIR "/scripts/agents/finagent_core/tests/temperature_cases.json"));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
    const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
    QVERIFY(cases.size() > 30);
    for (const QJsonValue& v : cases) {
        const QString provider = v[QLatin1String("provider")].toString(), model = v[QLatin1String("model")].toString();
        QTest::newRow(qPrintable(provider + QLatin1Char('/') + model))
            << provider << model << v[QLatin1String("takes")];
    }
}

void TstModelCatalog::who_takes_a_temperature() {
    QFETCH(QString, provider);
    QFETCH(QString, model);
    QFETCH(QJsonValue, takes);
    const std::optional<bool> answer = ModelCatalog::takes_temperature(provider, model);
    QCOMPARE(answer.has_value(), takes.isBool());
    if (answer)
        QCOMPARE(*answer, takes.toBool());
}

void TstModelCatalog::the_temperature_that_is_sent() {
    const auto sent = [](const char* provider, const char* model, double wanted) {
        return ModelCatalog::temperature_to_send(QString::fromLatin1(provider), QString::fromLatin1(model), wanted)
            .value_or(-1);
    };
    for (const double wanted : {0.0, 0.2, 0.7, 1.0, 2.0}) { // never to a model that refuses it
        QCOMPARE(sent("anthropic", "claude-opus-5-6", wanted), -1.0);
        QCOMPARE(sent("openai", "gpt-6.2-sol", wanted), -1.0);
        QCOMPARE(sent("gemini", "gemini-4-carbon", wanted), -1.0);
        QCOMPARE(sent("fincept", "MiniMax-M2.7", wanted), -1.0);
        QCOMPARE(sent("harness:claude", "claude-opus-4-6", wanted), -1.0);
    }
    QCOMPARE(sent("openai", "gpt-4o", 0.7), 0.7); // what Settings shows is what is sent
    QCOMPARE(sent("groq", "openai/gpt-oss-120b", 0.0), 0.0);
    // Not known: the untouched default is nobody's wish, a changed one is.
    QCOMPARE(sent("aihubmix", "their-model", 0.7), -1.0);
    QCOMPARE(sent("aihubmix", "their-model", 0.2), 0.2);
    QCOMPARE(sent("gemini", "gemini-3.1-pro-preview", 0.7), -1.0); // "keep defaults"
    QCOMPARE(sent("gemini", "gemini-3.1-pro-preview", 1.2), 1.2);
    QCOMPARE(sent("anthropic", "claude-opus-4-6", 1.8), 1.0); // the end of its scale
    QCOMPARE(sent("openai", "gpt-4o", 1.8), 1.8);
    QCOMPARE(sent("openai", "gpt-4o", 0.30000000000000004), 0.3); // steps of the field
    QCOMPARE(sent("openai", "gpt-4o", -1), -1.0);
    QCOMPARE(sent("openai", "gpt-4o", std::nan("")), -1.0);
}

void TstModelCatalog::a_temperature_stays_on_the_providers_scale() {
    QFile file(QStringLiteral(FINCEPT_SOURCE_DIR "/scripts/agents/finagent_core/tests/temperature_scale_cases.json"));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
    const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
    QVERIFY(cases.size() > 10);
    for (const QJsonValue& v : cases) {
        const QString provider = v[QLatin1String("provider")].toString(), model = v[QLatin1String("model")].toString();
        const std::optional<double> sent =
            ModelCatalog::temperature_to_send(provider, model, v[QLatin1String("wanted")].toDouble());
        QVERIFY2(sent.value_or(-1) == v[QLatin1String("sent")].toDouble(-1), qPrintable(provider + u'/' + model));
    }
}

QTEST_GUILESS_MAIN(TstModelCatalog)
#include "tst_model_catalog.moc"
