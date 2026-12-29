// ArenaReply.h: one Alpha Arena decision over HTTP. The rules under test: a model that thinks has
// room and time for it, a reply that was cut off says so, only the answer itself can become a
// decision, and every token that was paid for is counted.
#include "services/alpha_arena/ArenaDecisionParser.h"
#include "services/alpha_arena/ArenaReply.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QTest>

using namespace fincept::arena;

namespace {

QJsonObject body_of(const QString& provider, const QString& model, int max_tokens = kArenaReplyTokens) {
    ArenaLlmRequest req;
    req.provider = provider;
    req.model_id = model;
    req.system_prompt = QStringLiteral("S");
    req.user_prompt = QStringLiteral("U");
    req.max_tokens = max_tokens;
    return QJsonDocument::fromJson(arena_request_body(req)).object();
}

// A decision as the model writes it.
const char* const kDecision = "{\\\"actions\\\":[{\\\"action\\\":\\\"hold\\\",\\\"reason\\\":\\\"flat\\\"}]}";

QByteArray openai_reply(const QByteArray& message, const QByteArray& finish_reason, int completion_tokens = 20) {
    return "{\"choices\":[{\"message\":" + message + ",\"finish_reason\":\"" + finish_reason +
           "\"}],\"usage\":{\"prompt_tokens\":900,\"completion_tokens\":" + QByteArray::number(completion_tokens) +
           "}}";
}

} // namespace

class TstArenaReply : public QObject {
    Q_OBJECT
  private slots:
    void time_for_a_decision();
    void time_for_the_repair();
    void limit_in_every_dialect();
    void users_limit_wins();
    void plain_replies();
    void thinking_that_used_up_the_limit();
    void reply_cut_off_in_the_middle();
    void limit_that_was_not_ours();
    void thinking_never_becomes_the_decision();
    void declined();
    void errors_and_odd_bodies();
};

void TstArenaReply::time_for_a_decision() {
    QCOMPARE(arena_decision_timeout_ms(60), 60000);   // the shortest cadence
    QCOMPARE(arena_decision_timeout_ms(180), 150000); // the default: done before the next round
    QCOMPARE(arena_decision_timeout_ms(3600), 300000);
    QCOMPARE(arena_decision_timeout_ms(0), 60000);
    for (int cadence = 90; cadence <= 3600; cadence += 30)
        QVERIFY(arena_decision_timeout_ms(cadence) < cadence * 1000);
}

void TstArenaReply::time_for_the_repair() {
    QCOMPARE(arena_repair_timeout_ms(180, 20000), 130000); // what the first try left over
    QCOMPARE(arena_repair_timeout_ms(180, 149000), 60000); // never less than a minute
    QCOMPARE(arena_repair_timeout_ms(60, 0), 60000);
    QCOMPARE(arena_repair_timeout_ms(3600, 4000000000LL), 60000);
}

void TstArenaReply::limit_in_every_dialect() {
    // Without a limit of the user's: room to think, but not without end.
    QCOMPARE(body_of("anthropic", "claude-opus-5-6").value("max_tokens").toInt(), kArenaReplyTokens);
    QCOMPARE(
        body_of("gemini", "gemini-3.8-flash").value("generationConfig").toObject().value("maxOutputTokens").toInt(),
        kArenaReplyTokens);
    QCOMPARE(
        body_of("google", "gemini-3.8-flash").value("generationConfig").toObject().value("maxOutputTokens").toInt(),
        kArenaReplyTokens);
    const QJsonObject openai = body_of("OpenAI", "gpt-6.2-sol");
    QCOMPARE(openai.value("max_completion_tokens").toInt(), kArenaReplyTokens);
    QVERIFY(!openai.contains("max_tokens"));
    QCOMPARE(body_of("deepseek", "deepseek-flash").value("max_tokens").toInt(), kArenaReplyTokens);
    // A gateway that passes parameters on unchanged: the model decides which field it reads.
    QCOMPARE(body_of("aihubmix", "gpt-5.1").value("max_completion_tokens").toInt(), kArenaReplyTokens);
    // /research/chat has no such field, and names the model only when one was chosen.
    const QJsonObject fincept = body_of("fincept", "fincept-llm");
    QCOMPARE(fincept.keys(), QStringList{"messages"});
    QCOMPARE(body_of("fincept", "MiniMax-M2.7").value("model").toString(), QStringLiteral("MiniMax-M2.7"));
    // One piece, no stream flag, no temperature (thinking models refuse it).
    for (const char* provider : {"openai", "anthropic", "deepseek", "ollama"}) {
        const QJsonObject b = body_of(provider, "m");
        QVERIFY2(!b.contains("stream") && !b.contains("temperature"), provider);
    }
}

void TstArenaReply::users_limit_wins() {
    QCOMPARE(body_of("anthropic", "claude-opus-5-6", 40000).value("max_tokens").toInt(), 40000);
    QCOMPARE(body_of("anthropic", "claude-opus-5-6", 1000).value("max_tokens").toInt(), 1000);
    QCOMPARE(body_of("openai", "gpt-4o", 40000).value("max_completion_tokens").toInt(), 16384); // all it can write
}

void TstArenaReply::plain_replies() {
    const ArenaLlmResult o =
        arena_read_reply("openai", openai_reply(QByteArray("{\"content\":\"") + kDecision + "\"}", "stop"), 16000);
    QVERIFY(o.success);
    QVERIFY(o.partial.isEmpty());
    QCOMPARE(o.prompt_tokens, 900);
    QCOMPARE(o.completion_tokens, 20);
    QVERIFY(parse_decision(o.content, {"BTC"}, 5).ok());

    const ArenaLlmResult a = arena_read_reply(
        "anthropic",
        QByteArray(R"({"content":[{"type":"thinking","thinking":"","signature":"s"},{"type":"text","text":")") +
            kDecision +
            R"("}],"stop_reason":"end_turn","usage":{"input_tokens":7,"cache_read_input_tokens":100,"output_tokens":3}})",
        16000);
    QVERIFY(a.success);
    QVERIFY(parse_decision(a.content, {"BTC"}, 5).ok());
    QCOMPARE(a.prompt_tokens, 107);

    // Gemini reports thinking beside the answer; both are paid for.
    const ArenaLlmResult g = arena_read_reply(
        "gemini",
        QByteArray(R"({"candidates":[{"content":{"parts":[{"thought":true,"text":"hm"},{"text":")") + kDecision +
            R"("}]},"finishReason":"STOP"}],)"
            R"("usageMetadata":{"promptTokenCount":9,"candidatesTokenCount":4,"thoughtsTokenCount":700}})",
        16000);
    QVERIFY(g.success);
    QVERIFY(!g.content.contains("hm"));
    QCOMPARE(g.completion_tokens, 704);

    // Fincept answers in its own envelope.
    const ArenaLlmResult f =
        arena_read_reply("fincept",
                         QByteArray(R"({"success":true,"message":"Success","data":)") +
                             openai_reply(QByteArray("{\"content\":\"") + kDecision + "\"}", "stop") + "}",
                         0);
    QVERIFY(f.success);
    QCOMPARE(f.prompt_tokens, 900);
}

void TstArenaReply::thinking_that_used_up_the_limit() {
    // The case that used to halt every thinking model after three rounds as "empty completion".
    const ArenaLlmResult a =
        arena_read_reply("anthropic",
                         R"({"content":[{"type":"thinking","thinking":"","signature":"s"}],"stop_reason":"max_tokens",)"
                         R"("usage":{"input_tokens":900,"output_tokens":16000}})",
                         16000);
    QVERIFY(!a.success);
    QVERIFY2(a.error.contains("while thinking"), qPrintable(a.error));
    QVERIFY2(a.error.contains(QLocale().toString(16000)), qPrintable(a.error));
    QCOMPARE(a.completion_tokens, 16000); // paid for, so counted

    const ArenaLlmResult o = arena_read_reply(
        "openai", openai_reply(R"({"content":"","reasoning_content":"BTC looks"})", "length", 16000), 16000);
    QVERIFY(!o.success);
    QVERIFY2(o.error.contains("while thinking"), qPrintable(o.error));

    const ArenaLlmResult g =
        arena_read_reply("gemini",
                         R"({"candidates":[{"content":{"role":"model"},"finishReason":"MAX_TOKENS"}],)"
                         R"("usageMetadata":{"promptTokenCount":9,"thoughtsTokenCount":15996}})",
                         16000);
    QVERIFY(!g.success);
    QVERIFY2(g.error.contains("while thinking"), qPrintable(g.error));
    QCOMPARE(g.completion_tokens, 15996);
}

void TstArenaReply::reply_cut_off_in_the_middle() {
    const ArenaLlmResult r = arena_read_reply(
        "openai", openai_reply(R"({"content":"{\"actions\":[{\"action\":\"open\",\"coin\":\"BT"})", "length", 16000),
        16000);
    QVERIFY(r.success); // there is text, so the repair can be tried
    QVERIFY(!parse_decision(r.content, {"BTC"}, 5).ok());
    QVERIFY2(r.partial.contains("cut off"), qPrintable(r.partial));
    QCOMPARE(r.stop_reason, QStringLiteral("length"));
}

void TstArenaReply::limit_that_was_not_ours() {
    // 1,900 of 16,000 tokens: a local model whose context was full. Our number is not the reason.
    const ArenaLlmResult r = arena_read_reply("ollama", openai_reply(R"({"content":""})", "length", 1900), 16000);
    QVERIFY(!r.success);
    QVERIFY2(!r.error.contains(QLocale().toString(16000)), qPrintable(r.error));
}

void TstArenaReply::thinking_never_becomes_the_decision() {
    // The model wrote down an idea, dropped it and decided to hold. Read from the thinking, the
    // idea would be traded.
    const QByteArray idea =
        R"({\"actions\":[{\"action\":\"open\",\"coin\":\"BTC\",\"side\":\"long\",\"size_usd\":5000,\"leverage\":5,\"reason\":\"x\"}]})";
    const ArenaLlmResult tagged = arena_read_reply(
        "minimax",
        openai_reply("{\"content\":\"<think>Maybe " + idea + "? No.</think>" + QByteArray(kDecision) + "\"}", "stop"),
        16000);
    QVERIFY(tagged.success);
    const ParsedDecision d = parse_decision(tagged.content, {"BTC"}, 5);
    QVERIFY(d.ok());
    QCOMPARE(d.actions.size(), qsizetype(1));
    QVERIFY(d.actions.first().kind == ActionKind::Hold);

    // Only thinking, no answer: no decision at all.
    const ArenaLlmResult only = arena_read_reply(
        "deepseek", openai_reply("{\"content\":\"\",\"reasoning_content\":\"" + idea + "\"}", "stop"), 16000);
    QVERIFY(!only.success);
    QVERIFY(only.content.isEmpty());
    QVERIFY(!only.error.isEmpty());
}

void TstArenaReply::declined() {
    const ArenaLlmResult r = arena_read_reply(
        "anthropic", R"({"content":[],"stop_reason":"refusal","usage":{"input_tokens":5,"output_tokens":0}})", 16000);
    QVERIFY(!r.success);
    QVERIFY2(r.error.contains("refusal"), qPrintable(r.error));
}

void TstArenaReply::errors_and_odd_bodies() {
    QCOMPARE(arena_read_reply("openai", R"({"error":{"message":"bad key"}})", 0).error, QStringLiteral("bad key"));
    QCOMPARE(arena_read_reply("openai", R"({"error":"nope"})", 0).error, QStringLiteral("nope"));
    QCOMPARE(arena_read_reply("openai", "", 0).error, QStringLiteral("non-JSON response"));
    QCOMPARE(arena_read_reply("openai", "<html>", 0).error, QStringLiteral("non-JSON response"));
    QCOMPARE(arena_read_reply(
                 "fincept", R"({"success":false,"message":{"error":"insufficient_credits","message":"no credits"}})", 0)
                 .error,
             QStringLiteral("no credits"));
    // Some gateways send "error": null with a good reply.
    const ArenaLlmResult ok = arena_read_reply(
        "openrouter", R"({"error":null,"choices":[{"message":{"content":"x"},"finish_reason":"stop"}]})", 0);
    QVERIFY2(ok.success, qPrintable(ok.error));
    QVERIFY(!arena_read_reply("openai", R"({"choices":[]})", 0).success);
}

QTEST_APPLESS_MAIN(TstArenaReply)
#include "tst_arena_reply.moc"
