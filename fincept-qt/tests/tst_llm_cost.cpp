// tst_llm_cost.cpp — what the requests to a model cost (src/services/llm/LlmCost.h) and how the chat says
// it (src/screens/ai_chat/AiChatCost.h). The prices come from the file the agents' budget reads, and
// their Python test (finagent_core/tests/test_model_facts.py) runs the same cases.

#include "screens/ai_chat/AiChatCost.h"
#include "services/llm/LlmCost.h"

#include <QFile>
#include <QTest>

using namespace fincept::ai_chat;
namespace chat = fincept::screens::aichat;

namespace {

QByteArray file(const char* path) {
    QFile f(QStringLiteral(FINCEPT_SOURCE_DIR "/scripts/agents/finagent_core/") + QString::fromLatin1(path));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

const ModelPrices& prices() {
    static const ModelPrices p = ModelPrices::from_json(file("model_prices.json"));
    return p;
}

QJsonObject json(const char* text) {
    return QJsonDocument::fromJson(text).object();
}

bool close(double a, double b) {
    return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b));
}

const QDateTime kNow(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::UTC);

} // namespace

class TstLlmCost : public QObject {
    Q_OBJECT
  private slots:
    void request_data();
    void request();
    void a_file_that_is_no_price_list();
    void use_as_openai_tells_it();
    void use_as_the_others_tell_it();
    void openrouter_tells_what_it_charged();
    void nothing_was_reported();
    void an_answer_of_many_requests();
    void what_is_not_known_stays_unknown();
    void days_and_chats();
    void the_book_survives_the_disk();
    void a_book_that_could_not_be_read_at_first();
    void old_days_leave_the_book();
    void amounts_in_words();
    void sums_in_words();
    void answers_from_before_the_counting();
};

void TstLlmCost::request_data() {
    QTest::addColumn<QJsonObject>("c");
    const QJsonArray cases = QJsonDocument::fromJson(file("tests/request_cost_cases.json")).array();
    QVERIFY(cases.size() > 25);
    for (const QJsonValue& v : cases)
        QTest::newRow(qPrintable(v.toObject().value(QStringLiteral("name")).toString())) << v.toObject();
}

void TstLlmCost::request() {
    QFETCH(QJsonObject, c);
    TokenUse use;
    use.prompt = c.value(QStringLiteral("prompt")).toInteger();
    use.reply = c.value(QStringLiteral("reply")).toInteger();
    use.cache_read = c.value(QStringLiteral("cache_read")).toInteger();
    use.cache_write = c.value(QStringLiteral("cache_write")).toInteger();
    const QString at = c.value(QStringLiteral("at")).toString();
    const std::optional<double> usd =
        prices().cost(c.value(QStringLiteral("provider")).toString(), c.value(QStringLiteral("model")).toString(),
                      c.value(QStringLiteral("base_url")).toString(), use,
                      at.isEmpty() ? kNow : QDateTime::fromString(at, Qt::ISODate));
    const QJsonValue expected = c.value(QStringLiteral("usd"));
    QCOMPARE(usd.has_value(), !expected.isNull());
    if (usd)
        QVERIFY2(close(*usd, expected.toDouble()), qPrintable(QString::number(*usd, 'g', 15)));
}

void TstLlmCost::a_file_that_is_no_price_list() {
    QVERIFY(prices().read_on().isValid());
    TokenUse use;
    use.prompt = 1000;
    for (const char* text : {"", "[]", "{}", "not json", R"({"providers": 5})", R"({"providers": {"openai": 7}})",
                             R"({"providers": {"openai": {"host": "api.openai.com", "models": {"gpt-4o": 3}}}})"}) {
        const ModelPrices p = ModelPrices::from_json(text);
        QVERIFY(!p.cost(QStringLiteral("openai"), QStringLiteral("gpt-4o"), QString(), use, kNow));
    }
}

void TstLlmCost::use_as_openai_tells_it() {
    TokenUse u =
        read_token_use(json(R"({"usage": {"prompt_tokens": 1000, "completion_tokens": 200, "total_tokens": 1200,
                 "prompt_tokens_details": {"cached_tokens": 600, "cache_write_tokens": 300},
                 "completion_tokens_details": {"reasoning_tokens": 150}}})"),
                       QStringLiteral("openai"));
    QCOMPARE(u.prompt, 1000);
    QCOMPARE(u.reply, 200); // the thinking is in it
    QCOMPARE(u.cache_read, 600);
    QCOMPARE(u.cache_write, 300);
    QCOMPARE(u.billed_usd, -1.0);

    u = read_token_use(json(R"({"usage": {"prompt_tokens": 1000, "completion_tokens": 20,
                                "prompt_cache_hit_tokens": 700, "prompt_cache_miss_tokens": 300}})"),
                       QStringLiteral("deepseek"));
    QCOMPARE(u.cache_read, 700);

    // The example of xAI's documentation: 32 + 9 + 110 of thinking = 151.
    const QJsonObject grok = json(R"({"usage": {"prompt_tokens": 32, "completion_tokens": 9, "total_tokens": 151,
                                      "prompt_tokens_details": {"cached_tokens": 8},
                                      "completion_tokens_details": {"reasoning_tokens": 110}}})");
    QCOMPARE(read_token_use(grok, QStringLiteral("xai")).reply, 119);
    QCOMPARE(read_token_use(grok, QStringLiteral("xai")).cache_read, 8);
}

void TstLlmCost::use_as_the_others_tell_it() {
    // Claude leaves the cached part out of input_tokens.
    TokenUse u = read_token_use(json(R"({"usage": {"input_tokens": 50, "cache_read_input_tokens": 4000,
                                         "cache_creation_input_tokens": 1000, "output_tokens": 300}})"),
                                QStringLiteral("anthropic"));
    QCOMPARE(u.prompt, 5050);
    QCOMPARE(u.cache_read, 4000);
    QCOMPARE(u.cache_write, 1000);
    QCOMPARE(u.reply, 300);

    // Gemini has the cached part inside, and the thinking beside the answer.
    u = read_token_use(json(R"({"usageMetadata": {"promptTokenCount": 900, "toolUsePromptTokenCount": 100,
                                "cachedContentTokenCount": 400, "candidatesTokenCount": 50,
                                "thoughtsTokenCount": 250, "totalTokenCount": 1300}})"),
                       QStringLiteral("gemini"));
    QCOMPARE(u.prompt, 1000);
    QCOMPARE(u.cache_read, 400);
    QCOMPARE(u.reply, 300);
}

void TstLlmCost::openrouter_tells_what_it_charged() {
    const TokenUse u = read_token_use(json(R"({"usage": {"prompt_tokens": 1000, "completion_tokens": 100,
                                               "cost": 0.0123, "is_byok": false,
                                               "cost_details": {"upstream_inference_cost": 0.01}}})"),
                                      QStringLiteral("openrouter"));
    QCOMPARE(u.billed_usd, 0.0123);
    // With the user's own provider key the fee is OpenRouter's and the rest the provider's.
    const TokenUse own = read_token_use(json(R"({"usage": {"prompt_tokens": 1000, "completion_tokens": 100,
                                                 "cost": 0.0005, "is_byok": true,
                                                 "cost_details": {"upstream_inference_cost": 0.01}}})"),
                                        QStringLiteral("openrouter"));
    QVERIFY(close(own.billed_usd, 0.0105));
    const AnswerCost c =
        answer_cost(prices(), QStringLiteral("openrouter"), QStringLiteral("x/unlisted"), QString(), {u, own}, kNow);
    QVERIFY(close(c.usd, 0.0228));
    QVERIFY(!c.partial);
    // The figure is theirs alone: another gateway's "cost" may be anything.
    QCOMPARE(
        read_token_use(json(R"({"usage": {"prompt_tokens": 1, "cost": 9}})"), QStringLiteral("aihubmix")).billed_usd,
        -1.0);
}

void TstLlmCost::nothing_was_reported() {
    for (const char* text : {"{}", R"({"usage": null})", R"({"usage": {}})", R"({"usage": {"prompt_tokens": "7"}})",
                             R"({"usage": {"prompt_tokens": -5}})"})
        QVERIFY(!read_token_use(json(text), QStringLiteral("openai")).reported());
}

void TstLlmCost::an_answer_of_many_requests() {
    // Two rounds of 60,000 tokens cost the low price of short prompts, not that of one of 120,000.
    TokenUse round;
    round.prompt = 60000;
    round.reply = 1000;
    AnswerCost c = answer_cost(prices(), QStringLiteral("anthropic"), QStringLiteral("claude-haiku-5-5"), QString(),
                               {round, round}, kNow);
    QVERIFY(close(c.usd, 2 * (0.006 + 0.0005)));
    QVERIFY(!c.partial);

    TokenUse stopped = round; // the prompt is known, the reply never came
    stopped.reply = 0;
    stopped.whole = false;
    c = answer_cost(prices(), QStringLiteral("anthropic"), QStringLiteral("claude-haiku-5-5"), QString(),
                    {round, stopped}, kNow);
    QVERIFY(close(c.usd, 0.0065 + 0.006));
    QVERIFY(c.partial);
}

void TstLlmCost::what_is_not_known_stays_unknown() {
    TokenUse used;
    used.prompt = 1000;
    TokenUse silent;
    silent.whole = false;
    const auto cost = [](const QString& model, const QList<TokenUse>& requests) {
        return answer_cost(prices(), QStringLiteral("openai"), model, QString(), requests, kNow);
    };
    QVERIFY(cost(QStringLiteral("gpt-next"), {used}).usd < 0);
    QVERIFY(cost(QStringLiteral("gpt-4o"), {}).usd < 0);
    QVERIFY(cost(QStringLiteral("gpt-4o"), {silent}).usd < 0);
    QVERIFY(!cost(QStringLiteral("gpt-4o"), {silent}).partial); // not known at all
    QVERIFY(cost(QStringLiteral("gpt-4o"), {used, silent}).partial);
    QVERIFY(cost(QStringLiteral("gpt-4o"), {silent, used}).usd > 0);
}

void TstLlmCost::days_and_chats() {
    CostBook book;
    const QDate monday(2026, 12, 28);
    book.add(QStringLiteral("a"), monday, AnswerCost{0.25, false}, kNow);
    book.add(QStringLiteral("a"), monday.addDays(1), AnswerCost{0.5, true}, kNow.addDays(1));
    book.add(QStringLiteral("b"), monday.addDays(1), AnswerCost{}, kNow.addDays(1));
    book.add(QString(), monday.addDays(1), AnswerCost{1.0, false}, kNow.addDays(1)); // a report: no chat
    QCOMPARE(book.since, kNow);

    const CostSum a = book.chats.value(QStringLiteral("a"));
    QVERIFY(close(a.usd, 0.75));
    QCOMPARE(a.answers, 2);
    QCOMPARE(a.partial, 1);
    QVERIFY(a.known() && !a.whole());
    const CostSum b = book.chats.value(QStringLiteral("b"));
    QVERIFY(!b.known());
    QCOMPARE(b.partial, 0);
    QCOMPARE(book.chats.size(), 2);

    QVERIFY(close(book.day(monday).usd, 0.25));
    QVERIFY(book.day(monday).whole());
    QVERIFY(close(book.day(monday.addDays(1)).usd, 1.5));
    QCOMPARE(book.day(monday.addDays(1)).answers, 3);
    QCOMPARE(book.day(monday.addDays(2)).answers, 0);
}

void TstLlmCost::the_book_survives_the_disk() {
    CostBook book;
    book.add(QStringLiteral("a"), QDate(2026, 12, 28), AnswerCost{0.1 + 0.2, true}, kNow.addMSecs(700));
    book.add(QStringLiteral("a"), QDate(2026, 12, 28), AnswerCost{}, kNow);
    const std::optional<CostBook> read = CostBook::from_json(book.to_json());
    QVERIFY(read.has_value());
    QCOMPARE(read->since, book.since); // whole seconds: the times of the messages have no more
    const CostSum s = read->chats.value(QStringLiteral("a"));
    QVERIFY(close(s.usd, 0.3));
    QCOMPARE(s.answers, 2);
    QCOMPARE(s.partial, 1);
    QCOMPARE(s.unknown, 1);
    QCOMPARE(read->day(QDate(2026, 12, 28)).answers, 2);

    for (const char* text : {"", "[]", "{}", "{\"since\": 5}", "{\"since\": \"yesterday\"}", "{\"days\""})
        QVERIFY(!CostBook::from_json(text));
}

void TstLlmCost::a_book_that_could_not_be_read_at_first() {
    CostBook stored, meanwhile;
    stored.add(QStringLiteral("a"), QDate(2026, 12, 27), AnswerCost{1.0, false}, kNow.addDays(-1));
    stored.add(QStringLiteral("b"), QDate(2026, 12, 28), AnswerCost{2.0, false}, kNow.addDays(-1));
    meanwhile.add(QStringLiteral("b"), QDate(2026, 12, 28), AnswerCost{0.5, false}, kNow);
    stored.merge(meanwhile);
    QCOMPARE(stored.since, kNow.addDays(-1));
    QVERIFY(close(stored.day(QDate(2026, 12, 28)).usd, 2.5));
    QVERIFY(close(stored.chats.value(QStringLiteral("b")).usd, 2.5));
    QVERIFY(close(stored.chats.value(QStringLiteral("a")).usd, 1.0));
    meanwhile.merge(CostBook());
    QCOMPARE(meanwhile.since, kNow);
}

void TstLlmCost::old_days_leave_the_book() {
    CostBook book;
    const QDate first(2025, 1, 1);
    for (int i = 0; i < CostBook::kDaysKept + 10; ++i)
        book.add(QStringLiteral("a"), first.addDays(i), AnswerCost{1.0, false}, kNow);
    QCOMPARE(book.days.size(), qsizetype(CostBook::kDaysKept));
    QCOMPARE(book.day(first).answers, 0);
    QCOMPARE(book.day(first.addDays(CostBook::kDaysKept + 9)).answers, 1);
    QCOMPARE(book.chats.value(QStringLiteral("a")).answers, CostBook::kDaysKept + 10); // the chat keeps its sum
}

void TstLlmCost::amounts_in_words() {
    QCOMPARE(chat::cost_amount(0.0123), QStringLiteral("$0.0123"));
    QCOMPARE(chat::cost_amount(12.3456), QStringLiteral("$12.35"));
    QCOMPARE(chat::cost_amount(0), QStringLiteral("$0.00"));
    QCOMPARE(chat::cost_amount(0.00002), QStringLiteral("< $0.0001"));
    QCOMPARE(chat::cost_amount(0.0123, true), QStringLiteral("≥ $0.0123"));
    QCOMPARE(chat::cost_amount(0.00002, true), QStringLiteral("≥ $0.0000"));
}

void TstLlmCost::sums_in_words() {
    CostSum sum;
    QVERIFY(chat::cost_text(sum).isEmpty()); // nothing was asked: no "$0.00"
    QVERIFY(chat::day_cost_view(sum, QDate(2026, 12, 28)).tip.isEmpty());
    sum.add(AnswerCost{});
    QCOMPARE(chat::cost_text(sum), QStringLiteral("not known"));
    QVERIFY(!chat::day_cost_view(sum, QDate(2026, 12, 28)).tip.contains(QStringLiteral("list price")));
    sum.add(AnswerCost{0.5, false});
    QCOMPARE(chat::cost_text(sum), QStringLiteral("≥ $0.5000"));
    const QString tip = chat::day_cost_view(sum, QDate(2026, 12, 28)).tip;
    QVERIFY(tip.contains(QStringLiteral("Answers counted: 2")));
    QVERIFY(tip.contains(QStringLiteral("only in part: 1")));
    QVERIFY(tip.contains(QStringLiteral("2026")));
}

void TstLlmCost::answers_from_before_the_counting() {
    // Nothing counted and nothing missing: no figure at all.
    QVERIFY(chat::chat_cost_view(CostSum(), false, QDateTime(), QDate()).text.isEmpty());
    // Only old answers.
    chat::CostView v = chat::chat_cost_view(CostSum(), true, kNow, QDate());
    QCOMPARE(v.text, QStringLiteral("not known"));
    QVERIFY(v.tip.contains(QStringLiteral("before")));
    v = chat::chat_cost_view(CostSum(), true, QDateTime(), QDate());
    QCOMPARE(v.text, QStringLiteral("not known"));
    // Old and new ones: the sum is the least it was, and the count is that of the new.
    CostSum sum;
    sum.add(AnswerCost{0.25, false});
    v = chat::chat_cost_view(sum, true, kNow, QDate(2026, 12, 28));
    QCOMPARE(v.text, QStringLiteral("≥ $0.2500"));
    QVERIFY(v.tip.contains(QStringLiteral("Answers counted: 1")));

    QVERIFY(chat::costs_dollars(QStringLiteral("openai")));
    QVERIFY(chat::costs_dollars(QStringLiteral("harness:claude")));
    QVERIFY(!chat::costs_dollars(QStringLiteral("fincept")));
    QVERIFY(!chat::costs_dollars(QStringLiteral("ollama")));
    QVERIFY(!chat::costs_dollars(QString()));
}

QTEST_GUILESS_MAIN(TstLlmCost)
#include "tst_llm_cost.moc"
