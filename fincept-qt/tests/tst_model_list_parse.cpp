// Unit tests for src/services/llm/ModelListParse.{h,cpp} (pure, Qt Core only).
//
// parse_model_list() is what LlmService::fetch_models() runs on a worker thread
// (it used to run on the GUI thread; OpenRouter's list alone is over 1 MB): a
// provider's "list models" answer → the sorted ids the settings model picker shows.
//
// MSVC: raw string literals are kept out of macro arguments (QVERIFY / QCOMPARE).

#include "services/llm/ModelListParse.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QStringList>
#include <QTest>

using fincept::ai_chat::ModelFacts;
using fincept::ai_chat::parse_model_facts;
using fincept::ai_chat::parse_model_list;
using fincept::ai_chat::parse_ollama_context;
using fincept::ai_chat::ParsedModelList;

class TstModelListParse : public QObject {
    Q_OBJECT

  private slots:
    void openai_data_ids_sorted_case_insensitively();
    void anthropic_data_ids();
    void openrouter_large_list();
    void ollama_tags();
    void gemini_only_generate_content_and_prefix_removed();
    void fincept_shapes_and_fallback();
    void entries_without_an_id_are_skipped();
    void error_object_in_200_parses_to_an_empty_list();
    void unreadable_bodies_are_not_parsed();
    void facts_of_every_provider_that_states_them();
    void facts_under_every_providers_names();
    void a_bare_list_is_read();
    void models_that_do_not_chat_are_left_out();
    void facts_of_a_single_model_answer();
    void ollama_context_of_the_loaded_model();
};

void TstModelListParse::openai_data_ids_sorted_case_insensitively() {
    const QByteArray body = R"({"object":"list","data":[)"
                            R"({"id":"gpt-4o","object":"model","created":1715367049,"owned_by":"system"},)"
                            R"({"id":"o3-mini","object":"model","created":1737146383,"owned_by":"system"},)"
                            R"({"id":"dall-e-3","object":"model","created":1698785189,"owned_by":"system"},)"
                            R"({"id":"Babbage-002","object":"model","created":1692634615,"owned_by":"system"}]})";
    const ParsedModelList r = parse_model_list(QStringLiteral("openai"), body);
    QVERIFY(r.parsed);
    const QStringList expected = {QStringLiteral("Babbage-002"), QStringLiteral("dall-e-3"), QStringLiteral("gpt-4o"),
                                  QStringLiteral("o3-mini")};
    QCOMPARE(r.models, expected);
    // Any OpenAI-compatible provider (and a custom base URL) reads the same shape.
    QCOMPARE(parse_model_list(QStringLiteral("groq"), body).models, expected);
}

void TstModelListParse::anthropic_data_ids() {
    const QByteArray body =
        R"({"data":[)"
        R"({"type":"model","id":"claude-sonnet-4-5","display_name":"Claude Sonnet 4.5","created_at":"2025-09-29T00:00:00Z"},)"
        R"({"type":"model","id":"claude-opus-4-1","display_name":"Claude Opus 4.1","created_at":"2025-08-05T00:00:00Z"},)"
        R"({"type":"model","id":"claude-haiku-4-5","display_name":"Claude Haiku 4.5","created_at":"2025-10-01T00:00:00Z"}],)"
        R"("has_more":false,"first_id":"claude-sonnet-4-5","last_id":"claude-haiku-4-5"})";
    const ParsedModelList r = parse_model_list(QStringLiteral("Anthropic"), body);
    QVERIFY(r.parsed);
    const QStringList expected = {QStringLiteral("claude-haiku-4-5"), QStringLiteral("claude-opus-4-1"),
                                  QStringLiteral("claude-sonnet-4-5")};
    QCOMPARE(r.models, expected);
}

void TstModelListParse::openrouter_large_list() {
    // OpenRouter's /api/v1/models: ~300+ entries with pricing, architecture and
    // parameter lists — well over 1 MB. Built here at that size.
    QByteArray body = R"({"data":[)";
    const int n = 3000;
    for (int i = n - 1; i >= 0; --i) {
        const QByteArray id = "vendor" + QByteArray::number(i % 37) + "/model-" + QByteArray::number(i);
        body += R"({"id":")" + id + R"(","canonical_slug":")" + id + R"(","name":"Vendor: Model )" +
                QByteArray::number(i) +
                R"(","created":1731000000,"description":"A long description of the model that goes on for a while )"
                R"(to make the payload realistic in size, mentioning context windows and tool use.",)"
                R"("context_length":131072,"architecture":{"modality":"text->text","input_modalities":["text"],)"
                R"("output_modalities":["text"],"tokenizer":"Other","instruct_type":null},)"
                R"("pricing":{"prompt":"0.0000003","completion":"0.0000012","request":"0","image":"0"},)"
                R"("top_provider":{"context_length":131072,"max_completion_tokens":8192,"is_moderated":false},)"
                R"("per_request_limits":null,"supported_parameters":["tools","tool_choice","max_tokens",)"
                R"("temperature","top_p","stop","frequency_penalty","presence_penalty","seed","response_format"]})";
        if (i > 0)
            body += ',';
    }
    body += "]}";
    QVERIFY(body.size() > 1024 * 1024);

    QElapsedTimer t;
    t.start();
    const ParsedModelList r = parse_model_list(QStringLiteral("openrouter"), body);
    qInfo("openrouter-sized list: %lld bytes parsed in %lld ms", static_cast<long long>(body.size()),
          static_cast<long long>(t.elapsed()));
    QVERIFY(r.parsed);
    QCOMPARE(r.models.size(), n);
    for (int i = 1; i < r.models.size(); ++i)
        QVERIFY(QString::compare(r.models.at(i - 1), r.models.at(i), Qt::CaseInsensitive) <= 0);
    QVERIFY(r.models.contains(QStringLiteral("vendor0/model-0")));
}

void TstModelListParse::ollama_tags() {
    const QByteArray body = R"({"models":[)"
                            R"({"name":"llama3.2:latest","model":"llama3.2:latest","modified_at":"2025-01-01T00:00:00Z",)"
                            R"("size":2019393189,"digest":"a80c4f17","details":{"family":"llama","parameter_size":"3.2B"}},)"
                            R"({"name":"Qwen2.5:7b","model":"Qwen2.5:7b","size":4683087332},)"
                            R"({"name":"deepseek-r1:8b","model":"deepseek-r1:8b"}]})";
    const ParsedModelList r = parse_model_list(QStringLiteral("Ollama"), body);
    QVERIFY(r.parsed);
    const QStringList expected = {QStringLiteral("deepseek-r1:8b"), QStringLiteral("llama3.2:latest"),
                                  QStringLiteral("Qwen2.5:7b")};
    QCOMPARE(r.models, expected);
    // The OpenAI-compatible reading of the same body finds nothing ("data" absent).
    QVERIFY(parse_model_list(QStringLiteral("openai"), body).models.isEmpty());
}

void TstModelListParse::gemini_only_generate_content_and_prefix_removed() {
    const QByteArray body =
        R"({"models":[)"
        R"({"name":"models/gemini-2.5-pro","supportedGenerationMethods":["generateContent","countTokens"]},)"
        R"({"name":"models/text-embedding-004","supportedGenerationMethods":["embedContent"]},)"
        R"({"name":"models/gemini-2.0-flash","supportedGenerationMethods":["generateContent"]},)"
        R"({"name":"aqa","supportedGenerationMethods":["generateAnswer"]}],"nextPageToken":"x"})";
    const QStringList expected = {QStringLiteral("gemini-2.0-flash"), QStringLiteral("gemini-2.5-pro")};
    QCOMPARE(parse_model_list(QStringLiteral("gemini"), body).models, expected);
    QCOMPARE(parse_model_list(QStringLiteral("google"), body).models, expected);
}

void TstModelListParse::fincept_shapes_and_fallback() {
    const QByteArray nested = R"({"success":true,"data":{"models":["MiniMax-M2.5","Custom-A"]}})";
    const QByteArray flat = R"({"data":[{"id":"x-model"},"y-model"]})";
    const QByteArray empty = R"({"data":{}})";
    const QStringList nested_expected = {QStringLiteral("Custom-A"), QStringLiteral("MiniMax-M2.5")};
    const QStringList flat_expected = {QStringLiteral("x-model"), QStringLiteral("y-model")};
    const QStringList fallback = {QStringLiteral("MiniMax-M2.5"), QStringLiteral("MiniMax-M2.7"),
                                  QStringLiteral("MiniMax-M2.7-highspeed")};
    QCOMPARE(parse_model_list(QStringLiteral("fincept"), nested).models, nested_expected);
    QCOMPARE(parse_model_list(QStringLiteral("fincept"), flat).models, flat_expected);
    QCOMPARE(parse_model_list(QStringLiteral("fincept"), empty).models, fallback);
}

void TstModelListParse::entries_without_an_id_are_skipped() {
    const QByteArray body = R"({"data":[{"id":""},{"name":"no id"},"bare string",{"id":"kept"}]})";
    const QStringList expected = {QStringLiteral("kept")};
    QCOMPARE(parse_model_list(QStringLiteral("xai"), body).models, expected);
}

void TstModelListParse::error_object_in_200_parses_to_an_empty_list() {
    // fetch_models() turns an empty list into "No models found".
    const QByteArray body = R"({"error":{"message":"Invalid API key","type":"invalid_request_error"}})";
    const ParsedModelList r = parse_model_list(QStringLiteral("openai"), body);
    QVERIFY(r.parsed);
    QVERIFY(r.models.isEmpty());
}

void TstModelListParse::unreadable_bodies_are_not_parsed() {
    for (const QByteArray& body : {QByteArray(), QByteArray("<html>502 Bad Gateway</html>"), QByteArray("{broken")}) {
        const ParsedModelList r = parse_model_list(QStringLiteral("openai"), body);
        QVERIFY2(!r.parsed, body.constData());
        QVERIFY(r.models.isEmpty());
    }
    // Not even the Fincept fallback for a body that is not a JSON object (as before).
    QVERIFY(parse_model_list(QStringLiteral("fincept"), "nope").models.isEmpty());
}

/// The facts of one model in a parsed list.
static ModelFacts fact(int output, int context, ModelFacts::Reads images = ModelFacts::Reads::Unknown,
                       ModelFacts::Reads pdfs = ModelFacts::Reads::Unknown) {
    ModelFacts f;
    f.output_cap = output;
    f.context_window = context;
    f.images = images;
    f.pdfs = pdfs;
    return f;
}

void TstModelListParse::facts_of_every_provider_that_states_them() {
    using Facts = QHash<QString, ModelFacts>;
    const QByteArray anthropic = R"({"data":[{"id":"claude-a","max_input_tokens":1000000,"max_tokens":128000},)"
                                 R"({"id":"claude-b","max_tokens":null},{"id":"claude-c"}]})";
    const Facts anthropic_facts = {{QStringLiteral("claude-a"), fact(128000, 1000000)}};
    QVERIFY(parse_model_list(QStringLiteral("anthropic"), anthropic).facts == anthropic_facts);
    QCOMPARE(parse_model_list(QStringLiteral("anthropic"), anthropic).models.size(), 3);

    const QByteArray gemini =
        R"({"models":[{"name":"models/gemini-x","inputTokenLimit":1048576,"outputTokenLimit":65536,)"
        R"("supportedGenerationMethods":["generateContent"]},)"
        R"({"name":"models/embed","outputTokenLimit":1,"supportedGenerationMethods":["embedContent"]}]})";
    const Facts gemini_facts = {{QStringLiteral("gemini-x"), fact(65536, 1048576)}};
    QVERIFY(parse_model_list(QStringLiteral("gemini"), gemini).facts == gemini_facts);

    const QByteArray groq =
        R"({"data":[{"id":"openai/gpt-oss-120b","context_window":131072,"max_completion_tokens":65536}]})";
    const Facts groq_facts = {{QStringLiteral("openai/gpt-oss-120b"), fact(65536, 131072)}};
    QVERIFY(parse_model_list(QStringLiteral("Groq"), groq).facts == groq_facts);

    using Reads = ModelFacts::Reads;
    const QByteArray openrouter =
        R"({"data":[{"id":"v/a","context_length":200000,"top_provider":{"max_completion_tokens":8192},)"
        R"("architecture":{"input_modalities":["text","image","file"]}},)"
        R"({"id":"v/b","context_length":32000,"top_provider":{"max_completion_tokens":null},)"
        R"("architecture":{"input_modalities":["text"]}},)"
        R"({"id":"v/c","context_length":-1}]})";
    const Facts openrouter_facts = {{QStringLiteral("v/a"), fact(8192, 200000, Reads::Yes, Reads::Yes)},
                                    {QStringLiteral("v/b"), fact(0, 32000, Reads::No, Reads::No)}};
    QVERIFY(parse_model_list(QStringLiteral("openrouter"), openrouter).facts == openrouter_facts);

    // OpenAI's own list states none of it, whatever a look-alike server adds.
    const QByteArray other = R"({"data":[{"id":"m","context_window":131072,"max_tokens":4096}]})";
    QVERIFY(parse_model_list(QStringLiteral("openai"), other).facts.isEmpty());
    QVERIFY(parse_model_list(QStringLiteral("xai"), other).facts.isEmpty());
}

// Entries as the providers sent or documented them in December 2026.
void TstModelListParse::facts_under_every_providers_names() {
    using Reads = ModelFacts::Reads;
    const auto facts = [](const char* provider, const QByteArray& entry) {
        return parse_model_list(QString::fromLatin1(provider), R"({"data":[)" + entry + "]}").facts.value(
            QStringLiteral("m"));
    };
    const QByteArray sambanova = R"({"id":"m","context_length":131072,"max_completion_tokens":131072})";
    QVERIFY(facts("sambanova", sambanova) == fact(131072, 131072));
    const QByteArray novita = R"({"id":"m","model_type":"chat","context_size":1048576,"max_output_tokens":393216,)"
                              R"("input_modalities":["text","image"]})";
    QVERIFY(facts("novita", novita) == fact(393216, 1048576, Reads::Yes));
    const QByteArray mistral = R"({"id":"m","capabilities":{"completion_chat":true,"vision":false},)"
                               R"("max_context_length":32768})";
    QVERIFY(facts("mistral", mistral) == fact(0, 32768, Reads::No));
    // Its max_tokens is the context once more, no limit of the reply.
    const QByteArray deepinfra =
        R"({"id":"m","metadata":{"context_length":1000000,"max_tokens":1000000,"tags":["chat","vision"]}})";
    QVERIFY(facts("deepinfra", deepinfra) == fact(0, 1000000));
    const QByteArray huggingface = R"({"id":"m","architecture":{"input_modalities":["text"]}})";
    QVERIFY(facts("huggingface", huggingface) == fact(0, 0, Reads::No));
    const QByteArray vllm = R"({"id":"m","object":"model","max_model_len":16384})";
    QVERIFY(facts("vllm", vllm) == fact(0, 16384));
    QVERIFY(facts("my-server", vllm) == fact(0, 16384)); // one the user named
}

void TstModelListParse::a_bare_list_is_read() {
    const QByteArray together = R"([{"id":"b/two","type":"chat","context_length":262144},{"id":"a/one","type":"chat"}])";
    const ParsedModelList r = parse_model_list(QStringLiteral("together"), together);
    QVERIFY(r.parsed);
    QCOMPARE(r.models, (QStringList{QStringLiteral("a/one"), QStringLiteral("b/two")}));
    QCOMPARE(r.facts.value(QStringLiteral("b/two")).context_window, 262144);
}

void TstModelListParse::models_that_do_not_chat_are_left_out() {
    const auto ids = [](const QByteArray& list) {
        return parse_model_list(QStringLiteral("p"), R"({"data":)" + list + "}").models.join(QLatin1Char(','));
    };
    const QByteArray typed = R"([{"id":"a","type":"chat"},{"id":"b","type":"embedding"},{"id":"c","type":"image"},)"
                             R"({"id":"d","type":"language"},{"id":"e","model_type":"embedding"},{"id":"f"},)"
                             R"({"id":"g","type":"model"},{"id":"h","type":"a word nobody uses yet"}])";
    QCOMPARE(ids(typed), QStringLiteral("a,d,f,g,h"));
    const QByteArray mistral = R"([{"id":"a","capabilities":{"completion_chat":true}},)"
                               R"({"id":"b","capabilities":{"completion_chat":false}}])";
    QCOMPARE(ids(mistral), QStringLiteral("a"));
    const QByteArray deepinfra = R"([{"id":"a","metadata":{"tags":["reasoning","chat"]}},)"
                                 R"({"id":"b","metadata":{"tags":["embed"]}},{"id":"c","metadata":{"tags":["tts"]}},)"
                                 R"({"id":"d","metadata":{"tags":[]}},{"id":"e","metadata":null}])";
    QCOMPARE(ids(deepinfra), QStringLiteral("a,d,e"));
}

void TstModelListParse::facts_of_a_single_model_answer() {
    const QByteArray one = R"({"type":"model","id":"claude-new","display_name":"N","max_input_tokens":1000000,)"
                           R"("max_tokens":96000})";
    const QHash<QString, ModelFacts> expected = {{QStringLiteral("claude-new"), fact(96000, 1000000)}};
    QVERIFY(parse_model_facts(QStringLiteral("anthropic"), one) == expected);
    const QByteArray list = R"({"data":[{"id":"claude-new","max_tokens":96000,"max_input_tokens":1000000}]})";
    QVERIFY(parse_model_facts(QStringLiteral("anthropic"), list) == expected);
    const QByteArray without = R"({"type":"model","id":"claude-new","max_tokens":null})";
    QVERIFY(parse_model_facts(QStringLiteral("anthropic"), without).isEmpty());
    const QByteArray error = R"({"type":"error","error":{"type":"not_found_error","message":"model: x"}})";
    QVERIFY(parse_model_facts(QStringLiteral("anthropic"), error).isEmpty());
    QVERIFY(parse_model_facts(QStringLiteral("anthropic"), "garbage").isEmpty());
}

void TstModelListParse::ollama_context_of_the_loaded_model() {
    const QByteArray body = R"({"models":[)"
                            R"({"name":"llama3.2:latest","model":"llama3.2:latest","context_length":4096},)"
                            R"({"name":"Qwen3:8b","model":"Qwen3:8b","context_length":32768},)"
                            R"({"name":"old:1b","model":"old:1b"}]})";
    QCOMPARE(parse_ollama_context(body, QStringLiteral("llama3.2:latest")), 4096);
    QCOMPARE(parse_ollama_context(body, QStringLiteral("llama3.2")), 4096); // no tag means ":latest"
    QCOMPARE(parse_ollama_context(body, QStringLiteral("qwen3:8b")), 32768);
    QCOMPARE(parse_ollama_context(body, QStringLiteral("qwen3")), 0);  // ":latest" of it is not loaded
    QCOMPARE(parse_ollama_context(body, QStringLiteral("old:1b")), 0); // a server that does not say
    QCOMPARE(parse_ollama_context(body, QString()), 0);
    const QByteArray nothing_loaded = R"({"models":[]})";
    QCOMPARE(parse_ollama_context(nothing_loaded, QStringLiteral("llama3.2")), 0);
    QCOMPARE(parse_ollama_context("404 page not found", QStringLiteral("llama3.2")), 0);
}

QTEST_GUILESS_MAIN(TstModelListParse)
#include "tst_model_list_parse.moc"
