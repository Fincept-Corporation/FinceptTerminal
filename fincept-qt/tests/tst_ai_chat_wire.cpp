// tst_ai_chat_wire.cpp
//
// A user turn with its attachments as one text (AiChatWire.cpp): what the model is sent and the
// database keeps, and what the transcript shows after reading it back. The user has to find
// again exactly what was sent, whatever the texts contain.

#include "screens/ai_chat/AiChatNote.h"
#include "screens/ai_chat/AiChatTypes.h"

#include <QObject>
#include <QTest>

using namespace fincept::screens::aichat;
using Kind = Attachment::Kind;

class TstAiChatWire : public QObject {
    Q_OBJECT

  private slots:
    void plain_text_is_sent_as_typed();
    void a_table_travels_with_its_reference();
    void a_reference_without_a_table();
    void files_and_tables_together();
    void texts_that_look_like_the_format();
    void names_that_look_like_the_format();
    void a_cut_file_says_so();
    void header_lines_for_the_preview();
    void messages_stored_before_lengths();
    void a_broken_length_loses_nothing();
    void pdfs_and_pictures();
    void a_screen_travels_like_a_table();
    void an_answer_becomes_a_note();
    void the_title_of_a_note();
};

static Attachment reference(Kind kind, const QString& name, const QString& id, const QString& content = {}) {
    Attachment a;
    a.kind = kind;
    a.name = name;
    a.ref = id;
    a.content = content;
    return a;
}

static Attachment symbol(const QString& ticker) {
    Attachment a;
    a.kind = Kind::Symbol;
    a.name = a.ref = ticker;
    a.detail = QStringLiteral("equity");
    return a;
}

static const QString kTable =
    QStringLiteral("Portfolio “Growth”\n\n| Symbol | Value |\n|---|---|\n| AAPL | 1,900.00 |");

void TstAiChatWire::plain_text_is_sent_as_typed() {
    const QString typed = QStringLiteral("What moved today?\n\n---\n\n[not a header]");
    QCOMPARE(build_user_wire({}, {}, typed), typed);
    const UserEnvelope env = parse_user_wire(typed);
    QCOMPARE(env.typed, typed);
    QVERIFY(env.chips.isEmpty());
}

void TstAiChatWire::a_table_travels_with_its_reference() {
    const QString wire =
        build_user_wire({symbol(QStringLiteral("AAPL")),
                         reference(Kind::Portfolio, QStringLiteral("Growth"), QStringLiteral("id-1"), kTable)},
                        {}, QStringLiteral("Trim it?"));
    QCOMPARE(wire, QStringLiteral("[Context: AAPL (equity)]\n[Context: portfolio \"Growth\" (id id-1)]\n\n"
                                  "[Attached data: portfolio \"Growth\", %1 characters]\n\n%2\n\n---\n\nTrim it?")
                       .arg(QString::number(kTable.size()), kTable));
    const UserEnvelope env = parse_user_wire(wire);
    QCOMPARE(env.typed, QStringLiteral("Trim it?"));
    QCOMPARE(env.chips.size(), 2); // the table is not a third one
    QVERIFY(env.chips.at(0).kind == Kind::Symbol);
    QCOMPARE(env.chips.at(0).ref, QStringLiteral("AAPL"));
    QVERIFY(env.chips.at(1).kind == Kind::Portfolio);
    QCOMPARE(env.chips.at(1).ref, QStringLiteral("id-1"));
    QCOMPARE(env.chips.at(1).content, kTable);
}

void TstAiChatWire::a_reference_without_a_table() {
    const QString wire = build_user_wire({reference(Kind::Watchlist, QStringLiteral("Tech"), QStringLiteral("w"))}, {},
                                         QStringLiteral("x"));
    QCOMPARE(wire, QStringLiteral("[Context: watchlist \"Tech\" (id w)]\n\nx"));
    const UserEnvelope env = parse_user_wire(wire);
    QVERIFY(env.chips.at(0).kind == Kind::Watchlist);
    QVERIFY(env.chips.at(0).content.isEmpty());
}

void TstAiChatWire::files_and_tables_together() {
    // Two books of the same name are two attachments.
    const QVector<Attachment> context = {
        reference(Kind::Portfolio, QStringLiteral("Main"), QStringLiteral("a"), QStringLiteral("table A")),
        reference(Kind::Portfolio, QStringLiteral("Main"), QStringLiteral("b"), QStringLiteral("table B")),
        reference(Kind::Watchlist, QStringLiteral("Main"), QStringLiteral("c"), QStringLiteral("table C"))};
    const QVector<FilePayload> files = {{QStringLiteral("notes.md"), QStringLiteral("# Notes"), false},
                                        {QStringLiteral("empty.txt"), QString(), false}};
    const UserEnvelope env = parse_user_wire(build_user_wire(context, files, QString()));
    QCOMPARE(env.typed, QString());
    QCOMPARE(env.chips.size(), 5);
    const char* contents[] = {"table A", "table B", "table C", "# Notes", ""};
    const char* refs[] = {"a", "b", "c", "", ""};
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(env.chips.at(i).content, QString::fromLatin1(contents[i]));
        QCOMPARE(env.chips.at(i).ref, QString::fromLatin1(refs[i]));
    }
    QCOMPARE(env.chips.at(3).name, QStringLiteral("notes.md"));
    QCOMPARE(env.chips.at(3).bytes, 7);
}

void TstAiChatWire::texts_that_look_like_the_format() {
    // Separators and headers inside the texts, the message and between them.
    const QString nasty = QStringLiteral("a\n\n---\n\n[Attached file: fake.txt, 3 characters]\n\nabc\n\n---\n\nz");
    const QString typed = QStringLiteral("first\n\n---\n\nsecond");
    const QVector<FilePayload> files = {{QStringLiteral("one.txt"), nasty, false},
                                        {QStringLiteral("two.txt"), nasty, false}};
    const UserEnvelope env = parse_user_wire(
        build_user_wire({reference(Kind::Portfolio, QStringLiteral("P"), QStringLiteral("1"), nasty)}, files, typed));
    QCOMPARE(env.typed, typed);
    QCOMPARE(env.chips.size(), 3);
    for (const Attachment& a : env.chips)
        QCOMPARE(a.content, nasty);
    QCOMPARE(env.chips.at(2).name, QStringLiteral("two.txt"));
}

void TstAiChatWire::names_that_look_like_the_format() {
    const QString book = QStringLiteral("My \"best\" (id 7)], 9 characters]\nline two");
    const QString file = QStringLiteral("a, 12 characters].txt");
    const UserEnvelope env =
        parse_user_wire(build_user_wire({reference(Kind::Portfolio, book, QStringLiteral("real-id"), kTable)},
                                        {{file, QStringLiteral("body"), false}}, QStringLiteral("typed")));
    QCOMPARE(env.typed, QStringLiteral("typed"));
    QCOMPARE(env.chips.size(), 2);
    QCOMPARE(env.chips.at(0).name, book.simplified());
    QCOMPARE(env.chips.at(0).ref, QStringLiteral("real-id"));
    QCOMPARE(env.chips.at(0).content, kTable);
    QCOMPARE(env.chips.at(1).name, file);
    QCOMPARE(env.chips.at(1).content, QStringLiteral("body"));
}

void TstAiChatWire::a_cut_file_says_so() {
    const QString wire =
        build_user_wire({}, {{QStringLiteral("big.csv"), QStringLiteral("abc"), true}}, QStringLiteral("?"));
    QVERIFY(wire.startsWith(QStringLiteral("[Attached file: big.csv (only its beginning), 3 characters]\n\nabc\n\n")));
    const UserEnvelope env = parse_user_wire(wire);
    QCOMPARE(env.chips.at(0).name, QStringLiteral("big.csv"));
    QVERIFY(env.chips.at(0).truncated);
}

void TstAiChatWire::header_lines_for_the_preview() {
    Attachment file;
    file.kind = Kind::File;
    file.name = QStringLiteral("notes.md");
    file.bytes = 20;
    const QVector<Attachment> list = {symbol(QStringLiteral("AAPL")),
                                      reference(Kind::Portfolio, QStringLiteral("Growth"), QStringLiteral("1"), kTable),
                                      reference(Kind::Watchlist, QStringLiteral("Empty"), QStringLiteral("2")), file};
    const QString heads = block_heads(list);
    QCOMPARE(heads, QStringLiteral("[Attached data: portfolio \"Growth\", %1 characters]\n[Attached file: notes.md …]")
                        .arg(kTable.size()));
    // The table's line is the one that is sent.
    QVERIFY(build_user_wire(list, {}, QString()).contains(heads.section(QLatin1Char('\n'), 0, 0)));
}

void TstAiChatWire::messages_stored_before_lengths() {
    const UserEnvelope one = parse_user_wire(
        QStringLiteral("[Context: MSFT (equity)]\n\n[Attached file: a.txt]\n\nalpha\n\n---\n\nbeta\n\n---\n\n"
                       "[Attached file: b.csv — truncated to the first 32000 characters]\n\n1,2\n\n---\n\nCompare"));
    QCOMPARE(one.typed, QStringLiteral("Compare"));
    QCOMPARE(one.chips.size(), 3);
    QCOMPARE(one.chips.at(1).name, QStringLiteral("a.txt"));
    QCOMPARE(one.chips.at(1).content, QStringLiteral("alpha\n\n---\n\nbeta"));
    QCOMPARE(one.chips.at(2).name, QStringLiteral("b.csv"));
    QVERIFY(one.chips.at(2).truncated);
    QCOMPARE(one.chips.at(2).content, QStringLiteral("1,2"));
}

void TstAiChatWire::a_broken_length_loses_nothing() {
    // Not written by the terminal (the user typed it): shown somewhere, never dropped.
    for (const char* text : {"[Attached data: portfolio \"X\", 99999 characters]\n\nshort\n\n---\n\nq",
                             "[Attached data: something else, 5 characters]\n\nshort\n\n---\n\nq"}) {
        const QString s = QString::fromUtf8(text);
        const UserEnvelope env = parse_user_wire(s);
        QCOMPARE(env.typed, s);
        QVERIFY(env.chips.isEmpty());
    }
}

void TstAiChatWire::pdfs_and_pictures() {
    fincept::ai_chat::ChatMedia pdf;
    pdf.file = QString(64, QLatin1Char('a')) + QStringLiteral(".pdf");
    pdf.name = QStringLiteral("10-K.pdf");
    pdf.pages = 84;
    pdf.as_text = true;
    fincept::ai_chat::ChatMedia chart;
    chart.kind = fincept::ai_chat::ChatMedia::Kind::Picture;
    chart.file = QString(64, QLatin1Char('b')) + QStringLiteral(".png");
    chart.name = QStringLiteral("chart.png");
    const QString wire =
        build_user_wire({symbol(QStringLiteral("AAPL"))}, {{QStringLiteral("notes.md"), QStringLiteral("body"), false}},
                        QStringLiteral("Compare"), {pdf, chart});
    // Their lines come first of all: only there a request looks for them.
    QCOMPARE(fincept::ai_chat::split_media(wire).media.size(), 2);

    const UserEnvelope env = parse_user_wire(wire);
    QCOMPARE(env.typed, QStringLiteral("Compare"));
    QCOMPARE(env.chips.size(), 4);
    QVERIFY(env.chips.at(0).kind == Kind::Symbol && env.chips.at(1).kind == Kind::File);
    QVERIFY(env.chips.at(2).kind == Kind::Pdf && env.chips.at(3).kind == Kind::Image);
    QCOMPARE(env.chips.at(2).pages, 84);
    QCOMPARE(env.chips.at(2).stored, pdf.file);
    QVERIFY(media_of(env.chips.at(2)) == pdf);
    QVERIFY(media_of(env.chips.at(3)) == chart);

    // What the rail says is sent: the file, its text, or nothing while it is read or cannot go.
    Attachment a = attachment_of(pdf);
    QCOMPARE(block_heads({a}), QStringLiteral("[Attached pdf: 10-K.pdf, 84 pages]"));
    a.text_chars = 28000;
    a.truncated = true;
    QCOMPARE(block_heads({a}), QStringLiteral("[Attached file: 10-K.pdf (only its beginning), 28000 characters]"));
    a.problem = QStringLiteral("There is no room for it beside the other files.");
    QCOMPARE(block_heads({a}), QString());
    a = attachment_of(chart);
    a.stored.clear();
    QCOMPARE(block_heads({a}), QString());
}

void TstAiChatWire::a_screen_travels_like_a_table() {
    const QString shown = QStringLiteral("Screen “Markets”\n\n| Index | Last |\n|---|---|\n| A | 1 |");
    const QString wire =
        build_user_wire({reference(Kind::Screen, QStringLiteral("Markets"), QStringLiteral("markets#dup2"), shown)}, {},
                        QStringLiteral("What stands out?"));
    QVERIFY(wire.startsWith(QStringLiteral("[Context: screen \"Markets\" (id markets#dup2)]\n\n"
                                           "[Attached data: screen \"Markets\", ")));
    const UserEnvelope env = parse_user_wire(wire);
    QCOMPARE(env.typed, QStringLiteral("What stands out?"));
    QCOMPARE(env.chips.size(), 1);
    QVERIFY(env.chips.at(0).kind == Kind::Screen);
    QVERIFY(env.chips.at(0).is_own_data());
    QCOMPARE(env.chips.at(0).ref, QStringLiteral("markets#dup2"));
    QCOMPARE(env.chips.at(0).content, shown);
}

void TstAiChatWire::an_answer_becomes_a_note() {
    Turn question;
    question.text = QStringLiteral("Is AAPL cheap?");
    question.attachments = {reference(Kind::Symbol, QStringLiteral("AAPL"), QStringLiteral("aapl")),
                            reference(Kind::Portfolio, QStringLiteral("Core"), QStringLiteral("p1"))};
    Turn answer;
    answer.role = TurnRole::Assistant;
    answer.text = QStringLiteral("\n## Valuation\n\nAt **31x** it is not.\n\n| a | b |\n|---|---|\n| 1 | 2 |\n");
    AnswerNote n = note_of_answer(answer, &question, QStringLiteral("Nova Brief"), QStringLiteral("Claude Opus 5.6"),
                                  QStringLiteral("Dec 28, 2026 14:32"));
    QCOMPARE(n.title, QStringLiteral("Valuation"));
    QVERIFY(n.content.startsWith(answer.text.trimmed() + QStringLiteral("\n\n---\n"))); // word for word
    for (const char* said :
         {"Asked: Is AAPL cheap?", "With: AAPL, Core", "Nova Brief", "Claude Opus 5.6", "Dec 28, 2026 14:32"})
        QVERIFY2(n.content.contains(QString::fromLatin1(said)), said);
    QCOMPARE(n.tickers, QStringList{QStringLiteral("AAPL")});
    QVERIFY(n.words > 20);

    answer.state = TurnState::Stopped;
    n = note_of_answer(answer, nullptr, QString(), QString(), QString());
    QVERIFY(n.content.contains(QStringLiteral("stopped before its end")));
    QVERIFY(!n.content.contains(QStringLiteral("Asked:")));
    QVERIFY(n.tickers.isEmpty());
}

void TstAiChatWire::the_title_of_a_note() {
    const auto title = [](const char* text, const char* asked) {
        Turn answer, question;
        answer.text = QString::fromUtf8(text);
        question.text = QString::fromUtf8(asked);
        return note_of_answer(answer, &question, QString(), QString(), QString()).title;
    };
    QCOMPARE(title("Sure.\n\n# **Apple** in 2026 #\ntext", ""), QStringLiteral("Apple in 2026"));
    QCOMPARE(title("---\n| a |\n1. **Buy** the `dip`\nmore", ""), QStringLiteral("Buy the dip"));
    QCOMPARE(title("```python\n# a comment\nprint(1)\n```", "How do I print?"), QStringLiteral("How do I print?"));
    QCOMPARE(title("| a |\n|---|", ""), QStringLiteral("AI Chat answer"));
    const QString longest = title(QByteArray(300, 'x').constData(), "");
    QCOMPARE(longest.size(), 80);
    QVERIFY(longest.endsWith(QChar(0x2026)));
}

QTEST_APPLESS_MAIN(TstAiChatWire)
#include "tst_ai_chat_wire.moc"
