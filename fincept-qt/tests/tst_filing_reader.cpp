// EquityFilingReader against a scripted source: the list of items, the search over the whole
// filing, and the comparison with the report of a year before.

#include "screens/equity_research/EquityFilingReader.h"
#include "services/equity/SecFilingsService.h"

#include <QCheckBox>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTextBrowser>

using fincept::screens::EquityFilingReader;
using fincept::services::equity::SecFilingsService;

namespace {

const QString kNew = QStringLiteral("https://www.sec.gov/Archives/edgar/data/1/2/new.htm");
const QString kOld = QStringLiteral("https://www.sec.gov/Archives/edgar/data/1/2/old.htm");

QJsonObject tfr_json(const char* text) {
    QJsonParseError error{};
    const QJsonObject o = QJsonDocument::fromJson(QByteArray(text), &error).object();
    if (error.error != QJsonParseError::NoError)
        qFatal("bad test JSON: %s", qPrintable(error.errorString()));
    return o;
}

QJsonObject tfr_filing(const QString& url, const char* period, const char* filed) {
    return {{QStringLiteral("form"), QStringLiteral("10-K")},
            {QStringLiteral("period"), QString::fromLatin1(period)},
            {QStringLiteral("filed"), QString::fromLatin1(filed)},
            {QStringLiteral("url"), url}};
}

const char* const kDocument = R"({"sections": [
    {"id": "cover", "item": "", "title": "", "part": 1, "parts": 1, "blocks": [["p", "ACME CORP"]]},
    {"id": "1A", "item": "Item 1A", "title": "Risk Factors", "part": 1, "parts": 1, "blocks": [
        ["h", "Our suppliers"], ["p", "We depend on one supplier & its plant <unit 7>."], ["p", "The supplier may fail."]]},
    {"id": "4", "item": "Item 4", "title": "", "part": 1, "parts": 1, "blocks": []},
    {"id": "8", "item": "Item 8", "title": "Financial Statements", "part": 1, "parts": 2, "blocks": [
        ["t", [["2025", "2024"], ["Net sales", "$100", "$90"], ["Supplier advances", "7", "8"]]]]},
    {"id": "8", "item": "Item 8", "title": "Financial Statements", "part": 2, "parts": 2, "heading": "Note 5",
     "blocks": [["h", "Note 5"], ["p", "Nothing about that."]]}]})";

const char* const kChanges = R"({"sections": [
    {"id": "1A", "item": "Item 1A", "title": "Risk Factors", "state": "both", "added": 1, "removed": 1, "changed": 1,
     "figures": 1, "same": 3, "ops": [["=", 2], ["+", "A new tariff was announced."], ["-", "The pandemic may last."],
      ["~", [["=", "We depend on "], ["-", "one supplier"], ["+", "two suppliers"], ["=", "."]]],
      ["#", [["=", "Sales were "], ["-", "$90"], ["+", "$100"]]], ["=", 1]]},
    {"id": "2", "item": "Item 2", "title": "Properties", "state": "both", "added": 0, "removed": 0, "changed": 0,
     "figures": 0, "same": 1, "ops": [["=", 1]]},
    {"id": "1C", "item": "Item 1C", "title": "Cybersecurity", "state": "new", "added": 1, "removed": 0, "changed": 0,
     "figures": 0, "same": 0, "ops": [["+", "We have a team."]]}]})";

} // namespace

class TstFilingReader : public QObject {
    Q_OBJECT

    SecFilingsService& source() { return SecFilingsService::instance(); }
    void answer(const char* json) { emit source().document_ready(source().asked.last(), tfr_json(json)); }

    struct Parts {
        QListWidget* list;
        QTextBrowser* text;
        QLineEdit* find;
        explicit Parts(EquityFilingReader& r)
            : list(r.findChild<QListWidget*>(QStringLiteral("filingItems"))),
              text(r.findChild<QTextBrowser*>(QStringLiteral("filingText"))),
              find(r.findChild<QLineEdit*>(QStringLiteral("filingFind"))) {}
    };

    static QPushButton* button(EquityFilingReader& r, const QString& text) {
        for (auto* b : r.findChildren<QPushButton*>())
            if (b->text() == text)
                return b;
        return nullptr;
    }

  private slots:
    void what_can_be_read() {
        QVERIFY(EquityFilingReader::can_read(kNew));
        QVERIFY(EquityFilingReader::can_read(QStringLiteral("https://www.sec.gov/Archives/edgar/data/1/2/0001.txt")));
        QVERIFY(!EquityFilingReader::can_read(QStringLiteral("https://www.sec.gov/Archives/edgar/data/1/2/form4.xml")));
        QVERIFY(!EquityFilingReader::can_read(
            QStringLiteral("https://www.sec.gov/Archives/edgar/data/1/2/0001-index.htm")));
        QVERIFY(!EquityFilingReader::can_read(QStringLiteral("https://example.com/a.htm")));
        QVERIFY(!EquityFilingReader::can_read(QString()));
    }

    void items_and_their_text() {
        EquityFilingReader r;
        const Parts p(r);
        r.open(QStringLiteral("ACME"), tfr_filing(kNew, "2025-09-27", "2025-10-31"), {});
        QCOMPARE(source().asked.last(), kNew);
        QVERIFY(!button(r, QStringLiteral("CHANGES IN A YEAR"))->isEnabled()); // nothing to compare with
        answer(kDocument);
        QCOMPARE(p.list->count(), 5);
        QCOMPARE(p.list->item(0)->text(), QStringLiteral("Cover page"));
        QCOMPARE(p.list->currentRow(), 1); // the first item, not the cover
        QVERIFY(p.list->item(1)->text().startsWith(QStringLiteral("Item 1A. Risk Factors")));
        QVERIFY(p.list->item(4)->text().contains(QStringLiteral("Note 5 (2 of 2)")));
        QVERIFY(
            p.text->toPlainText().contains(QStringLiteral("one supplier & its plant <unit 7>."))); // text, not markup
        p.list->setCurrentRow(2);
        QVERIFY(p.text->toPlainText().contains(QStringLiteral("no text")));
        p.list->setCurrentRow(3);
        QVERIFY(p.text->toPlainText().contains(QStringLiteral("Net sales")));
    }

    void search_goes_through_the_whole_filing() {
        EquityFilingReader r;
        const Parts p(r);
        r.open(QStringLiteral("ACME"), tfr_filing(kNew, "2025-09-27", "2025-10-31"), {});
        answer(kDocument);
        QTest::keyClicks(p.find, QStringLiteral("supplier"));
        QTRY_VERIFY(p.list->item(1)->text().startsWith(QStringLiteral("3  [")));
        QVERIFY(p.list->item(3)->text().startsWith(QStringLiteral("1  ["))); // in a table
        QCOMPARE(p.list->item(4)->text(), QStringLiteral("    Note 5 (2 of 2)"));
        QCOMPARE(p.text->extraSelections().size(), 3);
        QSet<int> positions;
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(p.find, Qt::Key_Return);
            QCOMPARE(p.list->currentRow(), 1);
            QCOMPARE(p.text->textCursor().selectedText().toLower(), QStringLiteral("supplier"));
            positions.insert(p.text->textCursor().selectionStart());
        }
        QCOMPARE(positions.size(), 3);
        QTest::keyClick(p.find, Qt::Key_Return); // on to the statements
        QCOMPARE(p.list->currentRow(), 3);
        QCOMPARE(p.text->textCursor().selectedText(), QStringLiteral("Supplier"));
        QTest::keyClick(p.find, Qt::Key_Return); // and round
        QCOMPARE(p.list->currentRow(), 1);
        p.find->setText(QStringLiteral("zebra"));
        QTRY_VERIFY(p.text->extraSelections().isEmpty());
        QTest::keyClick(p.find, Qt::Key_Return);
        QCOMPARE(p.list->currentRow(), 1);
    }

    void changes_against_the_year_before() {
        EquityFilingReader r;
        const Parts p(r);
        r.open(QStringLiteral("ACME"), tfr_filing(kNew, "2025-09-27", "2025-10-31"),
               tfr_filing(kOld, "2024-09-28", "2024-11-01"));
        answer(kDocument);
        QTest::mouseClick(button(r, QStringLiteral("CHANGES IN A YEAR")), Qt::LeftButton);
        QCOMPARE(source().asked.last(), kNew + QLatin1Char('|') + kOld);
        QCOMPARE(p.list->count(), 0); // not the text under the other heading
        answer(kChanges);
        QCOMPARE(p.list->currentRow(), 0); // the item that was being read
        QVERIFY(p.list->item(0)->text().contains(QStringLiteral("1 new, 1 gone, 1 reworded")));
        QVERIFY(p.list->item(1)->text().contains(QStringLiteral("no change")));
        QVERIFY(p.list->item(2)->text().contains(QStringLiteral("new item")));
        const QString text = p.text->toPlainText();
        QVERIFY(text.contains(QStringLiteral("2 paragraphs as before")));
        QVERIFY(text.contains(QStringLiteral("A new tariff was announced.")));
        QVERIFY(text.contains(QStringLiteral("We depend on one suppliertwo suppliers.")));
        QVERIFY(!text.contains(QStringLiteral("Sales were")));
        QVERIFY(text.contains(QStringLiteral("one paragraph changed in its figures only")));
        QVERIFY(p.text->toHtml().contains(QStringLiteral("line-through")));
        QVERIFY(p.text->toHtml().contains(QStringLiteral("underline")));

        p.find->setText(QStringLiteral("sales were"));
        QTRY_VERIFY(!r.findChild<QLabel*>(QStringLiteral("filingsNote"))->text().isEmpty());
        QVERIFY(p.text->extraSelections().isEmpty()); // hidden, so not found either
        r.findChild<QCheckBox*>()->setChecked(false);
        QVERIFY(p.text->toPlainText().contains(QStringLiteral("Sales were $90$100")));
        QTRY_COMPARE(p.text->extraSelections().size(), 1);
    }

    void failures_and_late_answers() {
        EquityFilingReader r;
        const Parts p(r);
        r.open(QStringLiteral("ACME"), tfr_filing(kNew, "2025-09-27", "2025-10-31"), {});
        emit source().document_ready(kOld, tfr_json(kDocument)); // of a filing left meanwhile
        QCOMPARE(p.list->count(), 0);
        emit source().document_failed(kNew, QStringLiteral("HTTP 503"));
        bool told = false;
        for (const auto* l : r.findChildren<QLabel*>())
            told = told || l->text().contains(QStringLiteral("HTTP 503"));
        QVERIFY(told);
        QSignalSpy closed(&r, &EquityFilingReader::closed);
        QTest::mouseClick(button(r, QStringLiteral("BACK TO THE LIST")), Qt::LeftButton);
        QCOMPARE(closed.count(), 1);
    }
};

QTEST_MAIN(TstFilingReader)
#include "tst_filing_reader.moc"
