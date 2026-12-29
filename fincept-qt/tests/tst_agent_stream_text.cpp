// AgentStreamText.h: what the agent runtime wrote is what the user reads.
//
// The cases live in scripts/agents/finagent_core/tests/stream_text_cases.json; the Python test
// proves that the writer turns every `text` into `wire`, this one that the reader turns it back.
#include "services/agents/AgentStreamText.h"
#include "services/agents/AgentTypes.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using fincept::services::agent_result_limitations;
using fincept::services::agent_stream_line;
using fincept::services::agent_stream_text;

class TstAgentStreamText : public QObject {
    Q_OBJECT
  private slots:
    void every_text_comes_back_unchanged_data();
    void every_text_comes_back_unchanged();
    void words_of_consecutive_tokens_stay_apart();
    void only_the_line_end_is_cut();
    void odd_lines();
    void limitations_are_shown_below_the_answer();
};

void TstAgentStreamText::every_text_comes_back_unchanged_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("wire");

    QFile file(QStringLiteral(FINCEPT_SOURCE_DIR "/scripts/agents/finagent_core/tests/stream_text_cases.json"));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
    const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
    QVERIFY(cases.size() > 20);
    for (const QJsonValue& value : cases) {
        const QJsonObject c = value.toObject();
        QTest::newRow(qPrintable(c.value(QStringLiteral("name")).toString()))
            << c.value(QStringLiteral("text")).toString() << c.value(QStringLiteral("wire")).toString();
    }
}

void TstAgentStreamText::every_text_comes_back_unchanged() {
    QFETCH(QString, text);
    QFETCH(QString, wire);

    // Python ends a line with "\r\n" on Windows, with "\n" elsewhere.
    for (const char* line_end : {"\n", "\r\n", ""}) {
        const QByteArray raw = "TOKEN: " + wire.toUtf8() + line_end;
        const QString line = agent_stream_line(raw);
        QVERIFY(line.startsWith(QLatin1String("TOKEN:")));
        QCOMPARE(agent_stream_text(line, QLatin1StringView("TOKEN:")), text);
    }
}

void TstAgentStreamText::words_of_consecutive_tokens_stay_apart() {
    QString answer;
    for (const char* raw : {"TOKEN: The market \r\n", "TOKEN: fell \r\n", "TOKEN:  by\r\n", "TOKEN:  2%.\\n\\n\r\n"})
        answer += agent_stream_text(agent_stream_line(raw), QLatin1StringView("TOKEN:"));
    QCOMPARE(answer, QStringLiteral("The market fell  by 2%.\n\n"));
}

void TstAgentStreamText::only_the_line_end_is_cut() {
    QCOMPARE(agent_stream_line("{\"success\": true}\r\n"), QStringLiteral("{\"success\": true}"));
    QCOMPARE(agent_stream_line("  two spaces  \n"), QStringLiteral("  two spaces  "));
    QCOMPARE(agent_stream_line("\n"), QString());
    QCOMPARE(agent_stream_line(""), QString());
}

void TstAgentStreamText::odd_lines() {
    const QLatin1StringView done("DONE:");
    QCOMPARE(agent_stream_text(QStringLiteral("DONE:"), done), QString());
    QCOMPARE(agent_stream_text(QStringLiteral("DONE: "), done), QString());
    // Without the separating space the text still arrives whole.
    QCOMPARE(agent_stream_text(QStringLiteral("DONE:ok"), done), QStringLiteral("ok"));
    // The writer never sends these; an unknown escape and a lone backslash stay as they are.
    QCOMPARE(agent_stream_text(QStringLiteral("DONE: \\t \\"), done), QStringLiteral("\\t \\"));
}

void TstAgentStreamText::limitations_are_shown_below_the_answer() {
    fincept::services::AgentExecutionResult r;
    r.response = QStringLiteral("Buy.");
    r.limitations = agent_result_limitations(QJsonDocument::fromJson(R"({"success": true})").object());
    QCOMPARE(r.display_text(), r.response);

    r.limitations = agent_result_limitations(
        QJsonDocument::fromJson(R"({"warnings": ["a", "b", "c"], "limitations": ["a", "b"]})").object());
    QCOMPARE(r.display_text(), QStringLiteral("Buy.\n\n> a\n\n> b"));

    r.response.clear(); // no answer: nothing to put them under
    QCOMPARE(r.display_text(), QString());
}

QTEST_APPLESS_MAIN(TstAgentStreamText)
#include "tst_agent_stream_text.moc"
