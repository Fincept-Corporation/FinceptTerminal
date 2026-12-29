// tst_chat_media.cpp
//
// PDFs and pictures in a chat (services/llm/ChatMedia.h): the line a message holds for them,
// which of them a model gets and how, and the parts of a request in each provider's own form.

#include "services/llm/ChatMedia.h"
#include "services/llm/PdfText.h"

#include <QJsonDocument>
#include <QObject>
#include <QTest>

using namespace fincept::ai_chat;
using Kind = ChatMedia::Kind;
using As = MediaPlan::As;
using Why = MediaPlan::Why;

class TstChatMedia : public QObject {
    Q_OBJECT

  private slots:
    void a_line_is_read_back();
    void only_lines_at_the_front_count();
    void only_the_stores_own_names_are_files();
    void what_the_models_take();
    void a_pdf_goes_as_it_is_or_as_text();
    void pictures_only_to_models_that_look();
    void the_newest_files_get_the_room();
    void a_conversation_for_a_model_that_reads_pdfs();
    void the_same_conversation_for_a_text_model();
    void a_long_text_is_cut_and_says_so();
    void what_did_not_go_out_is_told();
    void parts_for_every_provider();
    void a_file_that_vanished_is_not_pretended();
    void two_messages_become_one();
    void a_message_for_reading();
    void what_the_pdf_reader_answers();
};

static QString file_name(char digit, const char* suffix) {
    return QString(64, QLatin1Char(digit)) + QLatin1String(suffix);
}

static ChatMedia pdf(const QString& name, int pages, char digit = 'a') {
    ChatMedia m;
    m.kind = Kind::Pdf;
    m.file = file_name(digit, ".pdf");
    m.name = name;
    m.pages = pages;
    return m;
}

static ChatMedia picture(const QString& name, char digit = 'b') {
    ChatMedia m;
    m.kind = Kind::Picture;
    m.file = file_name(digit, ".png");
    m.name = name;
    return m;
}

static MediaFacts facts(qint64 bytes, int pages, qsizetype text, bool locked = false) {
    MediaFacts f;
    f.bytes = bytes;
    f.pages = pages;
    f.text = text;
    f.locked = locked;
    f.pixels = 1200 * 800;
    return f;
}

static MediaRules reader() { // a model that reads PDFs and pictures
    return media_rules(QStringLiteral("anthropic"), QStringLiteral("claude-haiku-4-5"));
}

static MediaRules text_only() {
    return media_rules(QStringLiteral("fincept"), QStringLiteral("MiniMax-M2.7"));
}

void TstChatMedia::a_line_is_read_back() {
    ChatMedia noted = pdf(QStringLiteral("Q3 | results\n2026.pdf"), 84);
    noted.as_text = true;
    const QString message = media_line(noted) + media_line(picture(QStringLiteral("chart [1].png"))) +
                            media_line(pdf(QString(), 0, 'c')) + QStringLiteral("What changed?");
    const SplitMessage m = split_media(message);
    QCOMPARE(m.text, QStringLiteral("What changed?"));
    QCOMPARE(m.media.size(), 3);
    noted.name = QStringLiteral("Q3 / results 2026.pdf"); // one line, no field separator
    QVERIFY(m.media.at(0) == noted);
    QVERIFY(m.media.at(1) == picture(QStringLiteral("chart [1].png")));
    QCOMPARE(m.media.at(2).pages, 0);
    QCOMPARE(m.media.at(2).name, QString());
    // A name that looks like a field of the line stays a name.
    const ChatMedia odd = pdf(QStringLiteral("text only 12 pages.pdf"), 0);
    QVERIFY(split_media(media_line(odd)).media.at(0) == odd);
}

void TstChatMedia::only_lines_at_the_front_count() {
    const QString line = media_line(pdf(QStringLiteral("a.pdf"), 1));
    for (const QString& message : {QStringLiteral("See ") + line, QStringLiteral("\n") + line, QString(),
                                   QStringLiteral("[Attached pdf: a.pdf | short.pdf]\n"), line.chopped(1)}) {
        const SplitMessage m = split_media(message);
        QVERIFY(m.media.isEmpty());
        QCOMPARE(m.text, message);
    }
}

void TstChatMedia::only_the_stores_own_names_are_files() {
    QVERIFY(is_media_file_name(file_name('0', ".jpg")));
    for (const QString& bad :
         {QString(), QStringLiteral("../secret.pdf"), file_name('g', ".pdf"), file_name('a', ".exe"),
          QStringLiteral("C:/") + file_name('a', ".pdf"), file_name('a', ".pdf\n")})
        QVERIFY2(!is_media_file_name(bad), qPrintable(bad));
}

void TstChatMedia::what_the_models_take() {
    QVERIFY(reader().pdfs && reader().pictures);
    QCOMPARE(reader().pdf_pages, 100);
    QCOMPARE(static_cast<int>(reader().tokens), 100000);
    const MediaRules million = media_rules(QStringLiteral("anthropic"), QStringLiteral("claude-opus-5-6"));
    QCOMPARE(million.pdf_pages, 600);
    QCOMPARE(static_cast<int>(million.tokens), 500000);
    QVERIFY(!text_only().pdfs && !text_only().pictures);
    // Not known: pictures are tried (the user asked for it), a PDF goes as its text.
    const MediaRules unknown = media_rules(QStringLiteral("custom"), QStringLiteral("something"));
    QVERIFY(unknown.pictures && !unknown.pdfs);
    QCOMPARE(static_cast<int>(unknown.tokens), 64000);
}

void TstChatMedia::a_pdf_goes_as_it_is_or_as_text() {
    const auto plan = [](const MediaFacts& f, const MediaRules& rules, bool as_text = false) {
        ChatMedia m = pdf(QStringLiteral("a.pdf"), f.pages);
        m.as_text = as_text;
        return plan_media({{m, f}}, rules).at(0);
    };
    const MediaPlan whole = plan(facts(500000, 20, 60000), reader());
    QVERIFY(whole.as == As::File);
    QCOMPARE(static_cast<int>(whole.tokens), 20 * 1568 + 60000 * 2 / 7);
    // As text: asked for, encrypted, too many pages, too large, too long for the model, or a model
    // that does not take PDFs.
    QVERIFY(plan(facts(500000, 20, 60000), reader(), true).as == As::Text);
    QVERIFY(plan(facts(500000, 20, 60000, true), reader()).as == As::Text);
    QVERIFY(plan(facts(500000, 101, 60000), reader()).as == As::Text);
    QVERIFY(plan(facts(kMediaRequestBytes + 1, 20, 60000), reader()).as == As::Text);
    QVERIFY(plan(facts(500000, 60, 60000), reader()).as == As::Text); // 94,000 + 17,000 tokens
    QVERIFY(plan(facts(500000, 20, 60000), text_only()).as == As::Text);
    QCOMPARE(static_cast<int>(plan(facts(500000, 20, 60000), text_only()).text), 28000);
    // Scanned pages have no text.
    QVERIFY(plan(facts(500000, 20, 0), reader()).as == As::File);
    QVERIFY(plan(facts(500000, 20, 0), text_only()).why == Why::NoText);
    QVERIFY(plan(facts(500000, 20, 0, true), reader()).why == Why::NoText);
    QVERIFY(plan(facts(500000, 101, 0), reader()).why == Why::NoRoom);
    // The file is gone, its text is still there.
    QVERIFY(plan(facts(0, 20, 5000), reader()).as == As::Text);
    QVERIFY(plan(facts(0, 0, 0), reader()).why == Why::Gone);
}

void TstChatMedia::pictures_only_to_models_that_look() {
    const auto plan = [](qint64 bytes, const MediaRules& rules) {
        return plan_media({{picture(QStringLiteral("p.png")), facts(bytes, 0, 0)}}, rules).at(0);
    };
    QVERIFY(plan(200000, reader()).as == As::File);
    QCOMPARE(static_cast<int>(plan(200000, reader()).tokens), 1200 * 800 / 750);
    QVERIFY(plan(200000, text_only()).why == Why::CannotLook);
    QVERIFY(plan(0, reader()).why == Why::Gone);
    QVERIFY(plan(kMediaRequestBytes + 1, reader()).why == Why::NoRoom);
}

void TstChatMedia::the_newest_files_get_the_room() {
    // 40 pages at about 80,000 tokens each: one fits as it is, one as its text, one as the
    // beginning of its text, and then there is no room.
    const MediaFacts f = facts(1000000, 40, 60000);
    const QVector<MediaPlan> plans = plan_media({{pdf(QStringLiteral("new"), 40, '1'), f},
                                                 {pdf(QStringLiteral("older"), 40, '2'), f},
                                                 {pdf(QStringLiteral("old"), 40, '3'), f},
                                                 {pdf(QStringLiteral("oldest"), 40, '4'), f}},
                                                reader());
    QVERIFY(plans.at(0).as == As::File);
    QVERIFY(plans.at(1).as == As::Text);
    QCOMPARE(static_cast<int>(plans.at(1).text), 60000);
    QVERIFY(plans.at(2).as == As::Text);
    QVERIFY(plans.at(2).text >= 1000 && plans.at(2).text < 60000);
    QVERIFY(plans.at(3).as == As::Nothing);
    QVERIFY(plans.at(3).why == Why::NoRoom);
    qsizetype all = 0;
    for (const MediaPlan& p : plans)
        all += p.tokens;
    QVERIFY(all <= reader().tokens);
}

static MediaSource source_of(const QHash<QString, QString>& texts) {
    MediaSource s;
    s.facts = [texts](const QString& file) {
        if (file.endsWith(QLatin1String(".png")))
            return facts(1000, 0, 0);
        return texts.contains(file) ? facts(1000, 3, texts.value(file).size()) : MediaFacts{};
    };
    s.text = [texts](const QString& file) { return texts.value(file); };
    return s;
}

static std::vector<OutgoingText> conversation() {
    return {{media_line(pdf(QStringLiteral("10-K.pdf"), 3)) + media_line(picture(QStringLiteral("chart.png"))) +
             QStringLiteral("Summarise")},
            {QStringLiteral("It says…")},
            {QStringLiteral("And the debt?")}};
}

void TstChatMedia::a_conversation_for_a_model_that_reads_pdfs() {
    std::vector<OutgoingText> messages = conversation();
    const QString told =
        resolve_media(messages, reader(), source_of({{file_name('a', ".pdf"), QStringLiteral("the text")}}),
                      QStringLiteral("Claude"));
    QCOMPARE(told, QString());
    QCOMPARE(messages.at(0).text, conversation().at(0).text); // both lines stay: sent as files
    QCOMPARE(static_cast<int>(messages.at(0).attached), 0);
    QCOMPARE(messages.at(2).text, QStringLiteral("And the debt?"));
}

void TstChatMedia::the_same_conversation_for_a_text_model() {
    std::vector<OutgoingText> messages = conversation();
    const QString told =
        resolve_media(messages, text_only(), source_of({{file_name('a', ".pdf"), QStringLiteral("the text")}}),
                      QStringLiteral("Fincept LLM"));
    QCOMPARE(messages.at(0).text, QStringLiteral("[Attached file: 10-K.pdf, 8 characters]\n\nthe text\n\n---\n\n"
                                                 "[Attached picture: chart.png. You do not have it: it could not be "
                                                 "sent to you.]\n\nSummarise"));
    QCOMPARE(static_cast<int>(messages.at(0).attached),
             static_cast<int>(messages.at(0).text.size() - QStringLiteral("Summarise").size()));
    QCOMPARE(told, QStringLiteral("“chart.png” was not sent. Fincept LLM cannot look at pictures."));
}

void TstChatMedia::a_long_text_is_cut_and_says_so() {
    std::vector<OutgoingText> messages = {{media_line(pdf(QStringLiteral("long.pdf"), 3)) + QStringLiteral("?")}};
    const QString told =
        resolve_media(messages, text_only(), source_of({{file_name('a', ".pdf"), QString(90000, QLatin1Char('x'))}}),
                      QStringLiteral("Fincept LLM"));
    QCOMPARE(told, QString()); // the composer said it before
    QVERIFY(messages.at(0).text.startsWith(
        QStringLiteral("[Attached file: long.pdf (only its beginning), 28000 characters]\n\nxxx")));
    QVERIFY(messages.at(0).text.size() < 28200);
}

void TstChatMedia::what_did_not_go_out_is_told() {
    // The file and its text are gone (the data folder was cleaned), and in two messages.
    const QString line = media_line(pdf(QStringLiteral("old.pdf"), 3));
    std::vector<OutgoingText> messages = {
        {line + QStringLiteral("one")}, {QStringLiteral("a")}, {line + QStringLiteral("two")}};
    const QString told = resolve_media(messages, reader(), source_of({}), QStringLiteral("Claude"));
    QCOMPARE(told, QStringLiteral("“old.pdf” was not sent. The file is no longer there."));
    for (const std::size_t i : {std::size_t(0), std::size_t(2)})
        QVERIFY(messages.at(i).text.contains(QStringLiteral("You do not have it")));
    // Nothing to do for a chat without files.
    std::vector<OutgoingText> plain = {{QStringLiteral("hi")}};
    QCOMPARE(resolve_media(plain, reader(), source_of({}), QString()), QString());
}

void TstChatMedia::parts_for_every_provider() {
    const SplitMessage m = {{pdf(QStringLiteral("10-K.pdf"), 84), picture(QStringLiteral("chart.png"))},
                            QStringLiteral("Summarise")};
    const auto read = [](const QString& file) {
        return file.endsWith(QLatin1String(".pdf")) ? QByteArray("%PDF") : QByteArray("PNG");
    };
    const auto compact = [](const QJsonArray& a) {
        return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
    };
    const QString text =
        QStringLiteral("[Attached pdf: 10-K.pdf, 84 pages]\\n[Attached picture: chart.png]\\n\\nSummarise");
    QCOMPARE(compact(media_parts(MediaDialect::Anthropic, m, read, /*keep_cached=*/true)),
             QStringLiteral(R"([{"source":{"data":"JVBERg==","media_type":"application/pdf","type":"base64"},)"
                            R"("type":"document"},{"cache_control":{"type":"ephemeral"},"source":{"data":"UE5H",)"
                            R"("media_type":"image/png","type":"base64"},"type":"image"},{"text":")") +
                 text + QStringLiteral(R"(","type":"text"}])"));
    QCOMPARE(compact(media_parts(MediaDialect::OpenAi, m, read, /*keep_cached=*/true)),
             QStringLiteral(R"([{"file":{"file_data":"data:application/pdf;base64,JVBERg==","filename":"10-K.pdf"},)"
                            R"("type":"file"},{"image_url":{"url":"data:image/png;base64,UE5H"},"type":"image_url"},)"
                            R"({"text":")") +
                 text + QStringLiteral(R"(","type":"text"}])"));
    QCOMPARE(compact(media_parts(MediaDialect::Gemini, m, read)),
             QStringLiteral(R"([{"inlineData":{"data":"JVBERg==","mimeType":"application/pdf"}},)"
                            R"({"inlineData":{"data":"UE5H","mimeType":"image/png"}},{"text":")") +
                 text + QStringLiteral(R"("}])"));
    QCOMPARE(media_mime(file_name('a', ".jpg")), QStringLiteral("image/jpeg"));
    // A message without files is one text part.
    QCOMPARE(compact(media_parts(MediaDialect::Gemini, {{}, QStringLiteral("hi")}, read)),
             QStringLiteral(R"([{"text":"hi"}])"));
}

void TstChatMedia::a_file_that_vanished_is_not_pretended() {
    const SplitMessage m = {{pdf(QStringLiteral("a.pdf"), 1)}, QStringLiteral("?")};
    const QJsonArray parts =
        media_parts(MediaDialect::Anthropic, m, [](const QString&) { return QByteArray(); }, /*keep_cached=*/true);
    QCOMPARE(parts.size(), 1);
    QCOMPARE(parts.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("[Attached a.pdf. You do not have it.]\n\n?"));
}

void TstChatMedia::two_messages_become_one() {
    const ChatMedia a = pdf(QStringLiteral("a.pdf"), 1, '1');
    const ChatMedia b = pdf(QStringLiteral("b.pdf"), 2, '2');
    const QString joined = join_messages(media_line(a) + QStringLiteral("first"),
                                         media_line(b) + media_line(a) + QStringLiteral("second"));
    const SplitMessage m = split_media(joined);
    QCOMPARE(m.media.size(), 2); // the one both have goes out once
    QVERIFY(m.media.at(0) == a && m.media.at(1) == b);
    QCOMPARE(m.text, QStringLiteral("first\n\nsecond"));
    QCOMPARE(join_messages(QStringLiteral("x"), QStringLiteral("y")), QStringLiteral("x\n\ny"));
}

void TstChatMedia::a_message_for_reading() {
    QCOMPARE(readable_message(media_line(pdf(QStringLiteral("a.pdf"), 3)) + QStringLiteral("Why?")),
             QStringLiteral("[Attached pdf: a.pdf, 3 pages]\n\nWhy?"));
    QCOMPARE(readable_message(QStringLiteral("Why?")), QStringLiteral("Why?"));
}

void TstChatMedia::what_the_pdf_reader_answers() {
    const PdfText read = parse_pdf_text(R"({"pages":["Revenue","","Debt"],"encrypted":true,"truncated":false})");
    QCOMPARE(read.pages, 3);
    QCOMPARE(read.text, QStringLiteral("[Page 1]\nRevenue\n\n[Page 3]\nDebt"));
    QVERIFY(read.locked);
    QCOMPARE(read.error, QString());
    // Scanned: the pages are counted, there is no text.
    const PdfText scanned = parse_pdf_text(R"({"pages":["",""],"encrypted":false,"truncated":false})");
    QCOMPARE(scanned.pages, 2);
    QCOMPARE(scanned.text, QString());
    const PdfText refused = parse_pdf_text(R"({"error":"The PDF is protected.","needs_password":true})");
    QVERIFY(refused.needs_password);
    QCOMPARE(refused.error, QStringLiteral("The PDF is protected."));
    for (const char* broken : {"", "garbage", "[]", "{}", R"({"pages":"x"})"}) {
        const PdfText none = parse_pdf_text(broken);
        QCOMPARE(none.pages, 0);
        QVERIFY(none.text.isEmpty() && none.error.isEmpty());
    }
}

QTEST_APPLESS_MAIN(TstChatMedia)
#include "tst_chat_media.moc"
