// Unit tests for src/services/llm/LlmReplyEnd.h and LlmHistoryBudget.h (header-only, Qt Core).
//
// LlmReplyEnd: the stop field of each API, whole answers and stream events, and what the user
// is told about a reply that is not whole. LlmHistoryBudget: which turns of a long chat go
// out, and whether a request fits a local model's context.
//
// MSVC: raw string literals are kept out of macro arguments (QVERIFY / QCOMPARE).

#include "services/llm/LlmHistoryBudget.h"
#include "services/llm/LlmReplyEnd.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTest>

#include <vector>

using namespace fincept::ai_chat;
using Role = HistoryTurnSize::Role;

namespace {

QString reason_of(const char* body) {
    return reply_stop_reason(QJsonDocument::fromJson(body).object());
}

HistoryTurnSize turn(Role role, qsizetype size) {
    HistoryTurnSize t;
    t.role = role;
    t.size = size;
    return t;
}

} // namespace

class TstLlmReplyEnd : public QObject {
    Q_OBJECT

  private slots:
    void stop_field_of_every_api();
    void stream_events_without_a_reason();
    void documented_values_are_classified_data();
    void documented_values_are_classified();
    void only_partial_replies_get_a_notice();
    void an_empty_reply_always_says_why();
    void a_cut_off_reply_is_marked_outside_code_blocks_data();
    void a_cut_off_reply_is_marked_outside_code_blocks();

    void token_estimate_is_on_the_high_side();
    void short_chats_are_sent_whole();
    void oldest_turns_go_first_and_a_user_turn_opens();
    void newest_turn_is_kept_when_asked();
    void system_messages_are_never_dropped();
    void local_context_is_shared_out();
    void request_larger_than_the_context_is_reported();
    void dropped_messages_are_counted_in_words();
    void notices_that_differ_in_figures_only_are_the_same();
};

void TstLlmReplyEnd::stop_field_of_every_api() {
    struct Case {
        const char* body;
        const char* reason;
    };
    const Case cases[] = {
        {R"({"choices":[{"message":{"content":"x"},"finish_reason":"length"}]})", "length"},
        {R"({"type":"message","content":[],"stop_reason":"max_tokens"})", "max_tokens"},
        {R"({"candidates":[{"content":{},"finishReason":"MAX_TOKENS"}]})", "MAX_TOKENS"},
        {R"({"promptFeedback":{"blockReason":"SAFETY"}})", "prompt_blocked: SAFETY"},
        // Streams: the closing chunk / event.
        {R"({"choices":[{"delta":{},"finish_reason":"stop"}]})", "stop"},
        {R"({"type":"message_delta","delta":{"stop_reason":"refusal","stop_sequence":null}})", "refusal"},
    };
    for (const Case& c : cases)
        QCOMPARE(reason_of(c.body), QString::fromLatin1(c.reason));
}

void TstLlmReplyEnd::stream_events_without_a_reason() {
    const char* bodies[] = {
        R"({"choices":[{"delta":{"content":"a"},"finish_reason":null}]})",
        R"({"choices":[],"usage":{"total_tokens":3}})",
        R"({"type":"content_block_delta","delta":{"type":"text_delta","text":"a"}})",
        R"({"type":"message_start","message":{"stop_reason":null}})",
        "{}",
        "not json",
    };
    for (const char* body : bodies)
        QVERIFY2(reason_of(body).isEmpty(), body);
}

void TstLlmReplyEnd::documented_values_are_classified_data() {
    QTest::addColumn<QString>("reason");
    QTest::addColumn<int>("end");
    const auto row = [](const char* reason, ReplyEnd end) {
        QTest::newRow(reason) << QString::fromLatin1(reason) << static_cast<int>(end);
    };
    row("stop", ReplyEnd::Complete);
    row("STOP", ReplyEnd::Complete);
    row("end_turn", ReplyEnd::Complete);
    row("stop_sequence", ReplyEnd::Complete);
    row("tool_calls", ReplyEnd::ToolCalls);
    row("tool_use", ReplyEnd::ToolCalls);
    row("function_call", ReplyEnd::ToolCalls);
    row("length", ReplyEnd::OutputLimit);
    row("max_tokens", ReplyEnd::OutputLimit);
    row("MAX_TOKENS", ReplyEnd::OutputLimit);
    row("model_context_window_exceeded", ReplyEnd::ContextLimit);
    row("content_filter", ReplyEnd::Filtered);
    row("refusal", ReplyEnd::Filtered);
    row("SAFETY", ReplyEnd::Filtered);
    row("RECITATION", ReplyEnd::Filtered);
    row("prompt_blocked: OTHER", ReplyEnd::Filtered);
    row("insufficient_system_resource", ReplyEnd::Interrupted);
    row("MALFORMED_FUNCTION_CALL", ReplyEnd::Interrupted);
    row("OTHER", ReplyEnd::Interrupted);
    row("", ReplyEnd::Unknown);
    row("something_new", ReplyEnd::Unknown);
}

void TstLlmReplyEnd::documented_values_are_classified() {
    QFETCH(QString, reason);
    QFETCH(int, end);
    QCOMPARE(static_cast<int>(classify_stop_reason(reason)), end);
}

void TstLlmReplyEnd::only_partial_replies_get_a_notice() {
    for (ReplyEnd whole : {ReplyEnd::Unknown, ReplyEnd::Complete, ReplyEnd::ToolCalls}) {
        QVERIFY(!reply_is_partial(whole));
        QVERIFY(!reply_can_continue(whole));
        QVERIFY(reply_end_notice(whole, QStringLiteral("x"), 100).isEmpty());
    }
    for (ReplyEnd part : {ReplyEnd::OutputLimit, ReplyEnd::ContextLimit, ReplyEnd::Filtered, ReplyEnd::Interrupted}) {
        QVERIFY(reply_is_partial(part));
        QVERIFY(!reply_end_notice(part, QStringLiteral("x"), 0).isEmpty());
    }
    // "Continue" cannot help after a filter, nor when the chat no longer fits.
    QVERIFY(reply_can_continue(ReplyEnd::OutputLimit));
    QVERIFY(reply_can_continue(ReplyEnd::Interrupted));
    QVERIFY(!reply_can_continue(ReplyEnd::Filtered));
    QVERIFY(!reply_can_continue(ReplyEnd::ContextLimit));

    // The limit that was sent is named; without one none is made up.
    QVERIFY(reply_end_notice(ReplyEnd::OutputLimit, QString(), 500).contains(QLatin1String("500")));
    const QString own_limit = reply_end_notice(ReplyEnd::OutputLimit, QString(), 0);
    QVERIFY(!own_limit.contains(QLatin1Char('0')));
    QVERIFY(reply_end_notice(ReplyEnd::Filtered, QStringLiteral("SAFETY"), 0).contains(QLatin1String("SAFETY")));
}

void TstLlmReplyEnd::an_empty_reply_always_says_why() {
    for (ReplyEnd end : {ReplyEnd::Unknown, ReplyEnd::Complete, ReplyEnd::ToolCalls, ReplyEnd::OutputLimit,
                         ReplyEnd::ContextLimit, ReplyEnd::Filtered, ReplyEnd::Interrupted}) {
        QVERIFY(!empty_reply_error(end, QStringLiteral("x"), 0).isEmpty());
        QVERIFY(!empty_reply_error(end, QStringLiteral("x"), 700).contains(QLatin1Char('%')));
    }
    QVERIFY(empty_reply_error(ReplyEnd::OutputLimit, QString(), 700).contains(QLatin1String("700")));
}

void TstLlmReplyEnd::a_cut_off_reply_is_marked_outside_code_blocks_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("closing"); // what has to be added before the mark
    const auto row = [](const char* name, const char* text, const char* closing) {
        QTest::newRow(name) << QString::fromLatin1(text) << QString::fromLatin1(closing);
    };
    row("empty", "", "");
    row("plain text", "Half a sen", "");
    row("closed block", "```py\nprint(1)\n```\nmore", "");
    row("open block", "```py\nprint(1", "\n```");
    row("open tilde block", "~~~\ntext", "\n~~~");
    row("longer fence around a shorter one", "````md\n```\ncode\n```\n", "\n````");
    row("other fence inside", "```\n~~~\ncode", "\n```");
    row("second block open", "```\na\n```\n\n```sql\nselect", "\n```");
    row("fence with text after it closes nothing", "```\ncode\n``` tail", "\n```");
    row("up to three spaces", "   ```\ncode", "\n```");
    row("four spaces are not a fence", "    ```\ncode", "");
    row("inline code", "Use ```x``` here", "");
    row("inline code at the start of a line", "```x``` is code", "");
}

void TstLlmReplyEnd::a_cut_off_reply_is_marked_outside_code_blocks() {
    QFETCH(QString, text);
    QFETCH(QString, closing);
    QCOMPARE(mark_cut_off(text), text + closing + QStringLiteral("\n\n*(cut off)*"));
    QVERIFY(!continue_request().trimmed().isEmpty());
}

void TstLlmReplyEnd::token_estimate_is_on_the_high_side() {
    QCOMPARE(approx_tokens(QString()), qsizetype(0));
    QCOMPARE(approx_tokens(QStringLiteral("a")), qsizetype(1));
    QCOMPARE(approx_tokens(QString(3500, QLatin1Char('a'))), qsizetype(1000));
    // One per character outside Latin script.
    QCOMPARE(approx_tokens(QString(100, QChar(0x4E2D))), qsizetype(100));
    QCOMPARE(approx_tokens(QString(35, QLatin1Char('a')) + QString(10, QChar(0x4E2D))), qsizetype(20));
}

void TstLlmReplyEnd::short_chats_are_sent_whole() {
    QCOMPARE(history_keep_from({}, 100, true), std::size_t(0));
    const std::vector<HistoryTurnSize> chat = {turn(Role::User, 40), turn(Role::Assistant, 60)};
    QCOMPARE(history_keep_from(chat, 100, true), std::size_t(0)); // exactly the budget
    QCOMPARE(history_keep_from(chat, 100, false), std::size_t(0));
    QCOMPARE(history_keep_from(chat, 99, false), std::size_t(2)); // the reply alone would open the transcript
}

void TstLlmReplyEnd::oldest_turns_go_first_and_a_user_turn_opens() {
    const std::vector<HistoryTurnSize> chat = {turn(Role::User, 10), turn(Role::Assistant, 10),
                                               turn(Role::User, 10), turn(Role::Assistant, 10),
                                               turn(Role::User, 10), turn(Role::Assistant, 10)};
    QCOMPARE(history_keep_from(chat, 60, true), std::size_t(0));
    QCOMPARE(history_keep_from(chat, 45, true), std::size_t(2));
    // 35 would leave turns 3..5, which open on the assistant: turn 3 goes too.
    QCOMPARE(history_keep_from(chat, 35, true), std::size_t(4));
    QCOMPARE(history_keep_from(chat, 0, false), std::size_t(6));
}

void TstLlmReplyEnd::newest_turn_is_kept_when_asked() {
    const std::vector<HistoryTurnSize> chat = {turn(Role::User, 10), turn(Role::Assistant, 10), turn(Role::User, 500)};
    QCOMPARE(history_keep_from(chat, 100, true), std::size_t(2));
    QCOMPARE(history_keep_from(chat, 100, false), std::size_t(3));
}

void TstLlmReplyEnd::system_messages_are_never_dropped() {
    const std::vector<HistoryTurnSize> chat = {turn(Role::System, 50), turn(Role::User, 40), turn(Role::Assistant, 40),
                                               turn(Role::User, 30)};
    QCOMPARE(history_keep_from(chat, 160, true), std::size_t(1)); // everything: the first turn after the system one
    QCOMPARE(history_keep_from(chat, 100, true), std::size_t(3)); // 50 system + 30
    QCOMPARE(history_keep_from(chat, 60, false), std::size_t(4)); // the system message counts toward the budget
}

void TstLlmReplyEnd::local_context_is_shared_out() {
    // 4096 tokens, 2000 fixed: a quarter (1024) stays free for the reply, 12 for two message
    // frames, which leaves 1060 for earlier turns of 300 + 6 each.
    std::vector<HistoryTurnSize> chat;
    for (int i = 0; i < 10; ++i)
        chat.push_back(turn(i % 2 == 0 ? Role::User : Role::Assistant, 300));
    ContextFit fit = fit_history_to_context(chat, 2000, 4096, 0);
    QVERIFY(fit.request_fits);
    QCOMPARE(fit.needed, qsizetype(2012));
    QCOMPARE(fit.keep_from, std::size_t(8)); // three would fit, but the third is an assistant turn

    // The user's own reply limit takes the place of the quarter, up to half the context.
    fit = fit_history_to_context(chat, 2000, 4096, 200);
    QCOMPARE(fit.keep_from, std::size_t(4)); // 1884 / 306 = 6 turns
    fit = fit_history_to_context(chat, 2000, 4096, 100000);
    QCOMPARE(fit.keep_from, std::size_t(10)); // 4096 - 2012 - 2048 = 36

    fit = fit_history_to_context(chat, 2000, 262144, 0);
    QCOMPARE(fit.keep_from, std::size_t(0));
}

void TstLlmReplyEnd::request_larger_than_the_context_is_reported() {
    const std::vector<HistoryTurnSize> chat = {turn(Role::User, 10), turn(Role::Assistant, 10)};
    const ContextFit over = fit_history_to_context(chat, 5000, 4096, 0);
    QVERIFY(!over.request_fits);
    QCOMPARE(over.keep_from, std::size_t(2));
    // It fits, with less room than wanted for the reply: no false alarm, but no old turns either.
    const ContextFit tight = fit_history_to_context(chat, 3900, 4096, 0);
    QVERIFY(tight.request_fits);
    QCOMPARE(tight.keep_from, std::size_t(2));

    const QString with_tools = context_too_small_notice(4096, 5012, true);
    const QString without = context_too_small_notice(4096, 5012, false);
    QVERIFY(with_tools.contains(QLatin1String("tools")));
    QVERIFY(!without.contains(QLatin1String("tools")));
    QVERIFY(!with_tools.contains(QLatin1Char('%')) && !without.contains(QLatin1Char('%')));
}

void TstLlmReplyEnd::dropped_messages_are_counted_in_words() {
    QVERIFY(history_dropped_notice(0).isEmpty());
    QVERIFY(history_dropped_notice(-1).isEmpty());
    QVERIFY(!history_dropped_notice(1).contains(QLatin1Char('1')));
    QVERIFY(history_dropped_notice(12).contains(QLatin1String("12")));
}

void TstLlmReplyEnd::notices_that_differ_in_figures_only_are_the_same() {
    QVERIFY(notice_without_figures(QString()).isEmpty());
    QCOMPARE(notice_without_figures(history_dropped_notice(2)), notice_without_figures(history_dropped_notice(1234)));
    QCOMPARE(notice_without_figures(context_too_small_notice(4096, 5012, true)),
             notice_without_figures(context_too_small_notice(8192, 91000, true)));
    QVERIFY(notice_without_figures(history_dropped_notice(2)) !=
            notice_without_figures(context_too_small_notice(4096, 5012, true)));
}

QTEST_GUILESS_MAIN(TstLlmReplyEnd)
#include "tst_llm_reply_end.moc"
