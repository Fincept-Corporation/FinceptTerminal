// tst_report_docx.cpp — the Word export of the Report Builder (services/report_builder/
// ReportDocxWriter): every part is well-formed, elements stand in the order Word's schema demands,
// every relationship and content type leads somewhere, and the report's marks, headings, lists, tables
// and pictures arrive.
//
// Set FINCEPT_EXPORT_SAMPLE_DIR to also write the sample .docx there.

#include "core/report/ReportDocument.h"
#include "core/report/ReportExportAssets.h"
#include "services/report_builder/ReportDocxWriter.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QXmlStreamReader>
#include <QtTest>

using namespace fincept;
using report::ReportComponent;
using report::ReportDocument;
namespace ef = report::exportfmt;
namespace docx = services::report_docx;

namespace {

ReportComponent tsd_block(int id, const char* type, const QString& content = {},
                          const QMap<QString, QString>& config = {}) {
    ReportComponent c;
    c.id = id;
    c.type = QLatin1String(type);
    c.content = content;
    c.config = config;
    return c;
}

QByteArray tsd_png() {
    QImage image(40, 20, QImage::Format_RGB32);
    image.fill(Qt::darkCyan);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

/// Every kind of block once, with the marks of a confidential draft.
ReportDocument tsd_report() {
    ReportDocument d;
    d.metadata.title = QStringLiteral("Results of {{ticker}} & peers <2026>");
    d.metadata.author = QStringLiteral("A. Analyst");
    d.metadata.company = QStringLiteral("Example & Co.");
    d.metadata.date = QStringLiteral("28 Dec 2026");
    d.metadata.header_left = QStringLiteral("{title}");
    d.metadata.header_right = QStringLiteral("{company} · {date}");
    d.metadata.footer_center = QStringLiteral("Page {page} of {total}");
    d.metadata.watermark = QStringLiteral("DRAFT \"{{ticker}}\"");
    d.metadata.confidentiality = QStringLiteral("Confidential — for {company} only")
                                     .replace(QStringLiteral("{company}"), QStringLiteral("clients"));
    d.metadata.number_headings = true;
    d.metadata.variables.insert(QStringLiteral("ticker"), QStringLiteral("ACME"));
    const QMap<QString, QString> source{{QStringLiteral("source_label"), QStringLiteral("Yahoo Finance")},
                                        {QStringLiteral("as_of"), QStringLiteral("2026-12-28T09:30:00Z")}};
    const auto with = [&source](QMap<QString, QString> config) {
        config.insert(source);
        return config;
    };
    d.components = {
        tsd_block(1, "cover", {},
                  {{QStringLiteral("subtitle"), QStringLiteral("Third quarter")},
                   {QStringLiteral("disclaimer"), QStringLiteral("Not advice")}}),
        tsd_block(2, "toc"),
        tsd_block(3, "heading", QStringLiteral("Overview of {{ticker}}"),
                  {{QStringLiteral("level"), QStringLiteral("1")}}),
        tsd_block(
            4, "text",
            QStringLiteral(
                "Plain **bold**, *italic*, `code` and [a link](https://example.com/a?b=1&c=2).  \nA second line.\n\n"
                "- one\n- two\n  - nested\n\n3. three\n4. four\n\n1. again one\n\n"
                "| A | B |\n|---|---|\n| 1 | 2 |\n\n> quoted\n\n```\nint x;\n```\n\n---\n\n[not a "
                "link](javascript:alert(1))")),
        tsd_block(5, "heading", QStringLiteral("Figures"), {{QStringLiteral("level"), QStringLiteral("2")}}),
        tsd_block(6, "table", {},
                  with({{QStringLiteral("title"), QStringLiteral("Income")},
                        {QStringLiteral("csv"), QStringLiteral("Line,2025,2026\nRevenue,100,110\nCost,-60,-70")},
                        {QStringLiteral("table_style"), QStringLiteral("{\"totals\":\"last\"}")},
                        {QStringLiteral("note"), QStringLiteral("USD millions")}})),
        tsd_block(7, "stats_block", {},
                  {{QStringLiteral("title"), QStringLiteral("Key figures")},
                   {QStringLiteral("data"), QStringLiteral("Price: 12.40\nChange: -2.1%\nYield: 3.0%")},
                   {QStringLiteral("tones"), QStringLiteral(",negative,positive")}}),
        tsd_block(8, "chart", {},
                  with({{QStringLiteral("title"), QStringLiteral("Price")},
                        {QStringLiteral("data"), QStringLiteral("1,2,3")},
                        {QStringLiteral("caption"), QStringLiteral("Closing prices")}})),
        tsd_block(9, "sparkline", {},
                  {{QStringLiteral("title"), QStringLiteral("ACME")},
                   {QStringLiteral("data"), QStringLiteral("1,2,3")},
                   {QStringLiteral("change_pct"), QStringLiteral("1.2")}}),
        tsd_block(10, "image", {},
                  {{QStringLiteral("align"), QStringLiteral("center")},
                   {QStringLiteral("caption"), QStringLiteral("The plant")}}),
        tsd_block(11, "market_data", {},
                  {{QStringLiteral("symbol"), QStringLiteral("ACME")},
                   {QStringLiteral("price"), QStringLiteral("12.40")},
                   {QStringLiteral("change_pct"), QStringLiteral("-2.1")},
                   {QStringLiteral("volume"), QStringLiteral("1,234,567")}}),
        tsd_block(12, "callout", QStringLiteral("Mind the **debt**\n- and the cash"),
                  {{QStringLiteral("style"), QStringLiteral("warning")},
                   {QStringLiteral("heading"), QStringLiteral("Careful")}}),
        tsd_block(13, "callout", QStringLiteral("No heading")),
        tsd_block(14, "quote", QStringLiteral("Said the **chair**")),
        tsd_block(15, "code", QStringLiteral("a\tb\nc")),
        tsd_block(16, "list", QStringLiteral("first\nsecond **thing**")),
        tsd_block(17, "divider"),
        tsd_block(18, "page_break"),
        tsd_block(19, "text", QStringLiteral("Last\u0001 words with control characters")),
        tsd_block(20, "text", QString()), // empty: left out
        tsd_block(21, "table", {}, {{QStringLiteral("csv"), QStringLiteral("A,B\n1,2")}}),
    };
    return d;
}

ef::ExportAssets tsd_assets() {
    ef::ExportAssets a;
    ef::ImageAsset picture;
    picture.bytes = tsd_png();
    picture.pixels = QSize(40, 20);
    a.charts.insert(8, picture);
    a.charts.insert(9, picture);
    a.images.insert(10, picture);
    return a;
}

QHash<QString, QByteArray> tsd_parts(const ReportDocument& d, const ef::ExportAssets& a = tsd_assets()) {
    docx::Options o;
    o.created = QDateTime(QDate(2026, 12, 28), QTime(10, 0), QTimeZone::UTC);
    QString error;
    QHash<QString, QByteArray> out;
    for (const auto& [path, bytes] : docx::parts(d, a, o, {}, &error))
        out.insert(path, bytes);
    if (!error.isEmpty())
        qWarning("%s", qPrintable(error));
    return out;
}

/// The children Word's schema (wml.xsd) allows under a property element, in its order: only what the
/// writer uses. A child that is not listed, or comes too early, is what Word calls "unreadable content".
const QHash<QString, QStringList>& tsd_order() {
    static const QHash<QString, QStringList> order{
        {"w:pPr",
         {"w:pStyle", "w:keepNext", "w:pageBreakBefore", "w:numPr", "w:pBdr", "w:shd", "w:tabs", "w:spacing", "w:ind",
          "w:jc", "w:outlineLvl"}},
        {"w:rPr",
         {"w:rStyle", "w:rFonts", "w:b", "w:bCs", "w:i", "w:iCs", "w:strike", "w:color", "w:sz", "w:szCs", "w:u"}},
        {"w:numPr", {"w:ilvl", "w:numId"}},
        {"w:pBdr", {"w:top", "w:left", "w:bottom", "w:right"}},
        {"w:tbl", {"w:tblPr", "w:tblGrid", "w:tr"}},
        {"w:tblPr", {"w:tblW", "w:tblInd", "w:tblBorders", "w:tblLayout", "w:tblCellMar", "w:tblCaption"}},
        {"w:tblBorders", {"w:top", "w:left", "w:bottom", "w:right", "w:insideH", "w:insideV"}},
        {"w:tblCellMar", {"w:top", "w:left", "w:bottom", "w:right"}},
        {"w:tcPr", {"w:tcW", "w:tcBorders", "w:shd"}},
        {"w:sectPr", {"w:headerReference", "w:footerReference", "w:pgSz", "w:pgMar", "w:titlePg"}},
        {"w:style", {"w:name", "w:basedOn", "w:next", "w:qFormat", "w:pPr", "w:rPr"}},
        {"w:lvl", {"w:start", "w:numFmt", "w:lvlText", "w:lvlJc", "w:pPr"}},
        {"w:numbering", {"w:abstractNum", "w:num"}},
        {"w:settings", {"w:displayBackgroundShape", "w:defaultTabStop", "w:compat"}},
        {"w:document", {"w:background", "w:body"}},
        {"wp:inline", {"wp:extent", "wp:docPr", "wp:cNvGraphicFramePr", "a:graphic"}},
    };
    return order;
}

/// Well-formed, elements in order, a paragraph at the end of every cell and of the text: "" or what is wrong.
QString tsd_check(const QByteArray& xml) {
    QXmlStreamReader r(xml);
    struct Open {
        QString name;
        int at = 0;
        QString last;
    };
    QVector<Open> open;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement()) {
            const QString name = r.qualifiedName().toString();
            if (!open.isEmpty()) {
                Open& parent = open.last();
                if (const auto rule = tsd_order().constFind(parent.name); rule != tsd_order().cend()) {
                    const int at = static_cast<int>(rule->indexOf(name));
                    if (at < parent.at)
                        return QStringLiteral("%1 in %2 (line %3)").arg(name, parent.name).arg(r.lineNumber());
                    parent.at = at;
                }
                parent.last = name;
            }
            open.append({name, 0, {}});
        } else if (r.isEndElement()) {
            const Open closed = open.takeLast();
            if (closed.name == QLatin1String("w:tc") && closed.last != QLatin1String("w:p"))
                return QStringLiteral("a cell ends with %1").arg(closed.last);
            if (closed.name == QLatin1String("w:body") && closed.last != QLatin1String("w:sectPr"))
                return QStringLiteral("the text ends with %1").arg(closed.last);
        }
    }
    return r.hasError() ? r.errorString() : QString();
}

QString tsd_plain(const QByteArray& xml) {
    QString out;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        r.readNext();
        if (r.isCharacters())
            out += r.text();
        else if (r.isStartElement() && r.name() == QLatin1String("br"))
            out += QLatin1Char('\v');
        else if (r.isEndElement() && r.name() == QLatin1String("p"))
            out += QLatin1Char('\n');
    }
    return out;
}

} // namespace

class TstReportDocx : public QObject {
    Q_OBJECT
  private slots:
    void every_part_is_in_order() {
        const auto p = tsd_parts(tsd_report());
        QVERIFY(p.size() >= 13);
        for (auto it = p.cbegin(); it != p.cend(); ++it)
            if (it.key().endsWith(QLatin1String(".xml")) || it.key().endsWith(QLatin1String(".rels")))
                QVERIFY2(tsd_check(it.value()).isEmpty(),
                         qPrintable(it.key() + QStringLiteral(": ") + tsd_check(it.value())));
        const QString body = QString::fromUtf8(p.value(QStringLiteral("word/document.xml")));
        QVERIFY(!body.contains(QStringLiteral("</w:tbl><w:tbl>"))); // Word would join them
        QVERIFY(!body.contains(QStringLiteral("</w:tbl><w:sectPr>")));

        // Every file has a content type, every relationship a target, every use a relationship.
        const QString types = QString::fromUtf8(p.value(QStringLiteral("[Content_Types].xml")));
        const QString rels = QString::fromUtf8(p.value(QStringLiteral("word/_rels/document.xml.rels")));
        for (auto it = p.cbegin(); it != p.cend(); ++it)
            if (it.key().startsWith(QLatin1String("word/")) && it.key().endsWith(QLatin1String(".xml")))
                QVERIFY2(types.contains(QStringLiteral("PartName=\"/%1\"").arg(it.key())), qPrintable(it.key()));
        static const QRegularExpression target_re(
            QStringLiteral("Id=\"([^\"]+)\" Type=\"[^\"]+\" Target=\"([^\"]+)\"( TargetMode)?"));
        QSet<QString> ids;
        for (auto it = target_re.globalMatch(rels); it.hasNext();) {
            const auto m = it.next();
            QVERIFY2(!ids.contains(m.captured(1)), qPrintable(m.captured(1)));
            ids.insert(m.captured(1));
            QVERIFY2(!m.captured(3).isEmpty() || p.contains(QStringLiteral("word/") + m.captured(2)),
                     qPrintable(m.captured(2)));
        }
        static const QRegularExpression use_re(QStringLiteral("r:(?:id|embed)=\"([^\"]+)\""));
        int uses = 0;
        for (auto it = use_re.globalMatch(body); it.hasNext(); ++uses)
            QVERIFY(ids.contains(it.next().captured(1)));
        QCOMPARE(uses, 1 + 3 + 4); // a link, three pictures, two headers and two footers
    }

    void the_words_arrive() {
        const auto p = tsd_parts(tsd_report());
        const QString text = tsd_plain(p.value(QStringLiteral("word/document.xml")));
        for (const char* s : {"Results of ACME & peers <2026>",
                              "Third quarter",
                              "Table of Contents",
                              "1  Overview of ACME",
                              "Plain bold, italic, code and a link.\nA second line.",
                              "nested",
                              "not a link",
                              "1.1  Figures",
                              "Income",
                              "USD millions",
                              "Source: Yahoo Finance · as of",
                              "Key figures",
                              "Closing prices",
                              "The plant",
                              "Vol: 1.23M",
                              "⚠  Careful",
                              "Mind the debt",
                              "ℹ  No heading",
                              "Said the chair",
                              "second thing",
                              "Last words with control characters"})
            QVERIFY2(text.contains(QString::fromUtf8(s)), s);
        QVERIFY(!text.contains(QStringLiteral("{{")) && !text.contains(QStringLiteral("**")));
        const QString body = QString::fromUtf8(p.value(QStringLiteral("word/document.xml")));
        QVERIFY(body.contains(QStringLiteral("<w:pStyle w:val=\"Heading1\"/>")));
        QVERIFY(body.contains(QStringLiteral(" TOC \\o &quot;1-3&quot; \\h \\z \\u ")) ||
                body.contains(QStringLiteral(" TOC \\o \"1-3\" \\h \\z \\u ")));
        QVERIFY(body.contains(QStringLiteral("w:anchor=\"_Toc3\"")) &&
                body.contains(QStringLiteral("w:name=\"_Toc3\"")));
        QVERIFY(body.contains(QStringLiteral("<w:tblHeader/>")));
        const QString rels = QString::fromUtf8(p.value(QStringLiteral("word/_rels/document.xml.rels")));
        QVERIFY(rels.contains(QStringLiteral("https://example.com/a?b=1&amp;c=2")));
        QVERIFY(!rels.contains(QStringLiteral("javascript")));
    }

    void lists_count_as_in_the_text() {
        const QString numbering =
            QString::fromUtf8(tsd_parts(tsd_report()).value(QStringLiteral("word/numbering.xml")));
        const QString body = QString::fromUtf8(tsd_parts(tsd_report()).value(QStringLiteral("word/document.xml")));
        QVERIFY(numbering.contains(QStringLiteral("<w:startOverride w:val=\"3\"/>")));         // "3. three"
        QVERIFY(body.contains(QStringLiteral("<w:ilvl w:val=\"1\"/><w:numId w:val=\"1\"/>"))); // the nested bullet
        static const QRegularExpression num_re(QStringLiteral("<w:num w:numId=\"(\\d+)\">"));
        QSet<QString> known;
        for (auto it = num_re.globalMatch(numbering); it.hasNext();)
            known.insert(it.next().captured(1));
        static const QRegularExpression use_re(QStringLiteral("<w:numId w:val=\"(\\d+)\"/>"));
        for (auto it = use_re.globalMatch(body); it.hasNext();)
            QVERIFY(known.contains(it.next().captured(1)));
    }

    void marks_on_every_page() {
        const auto p = tsd_parts(tsd_report());
        const QString header = QString::fromUtf8(p.value(QStringLiteral("word/header.xml")));
        const QString cover = QString::fromUtf8(p.value(QStringLiteral("word/header_first.xml")));
        QVERIFY(tsd_plain(header.toUtf8()).contains(QStringLiteral("Results of ACME & peers <2026>")));
        QVERIFY(tsd_plain(header.toUtf8()).contains(QStringLiteral("Example & Co. · 28 Dec 2026")));
        QVERIFY(tsd_plain(cover.toUtf8()).trimmed().isEmpty()); // a cover has no running text …
        for (const QString& h : {header, cover})                // … but the marks
            QVERIFY(h.contains(QStringLiteral("string=\"DRAFT &quot;ACME&quot;\"")));
        const QString footer = QString::fromUtf8(p.value(QStringLiteral("word/footer.xml")));
        QVERIFY(footer.contains(QStringLiteral("w:instr=\" PAGE \"")) &&
                footer.contains(QStringLiteral("w:instr=\" NUMPAGES \"")));
        QVERIFY(tsd_plain(footer.toUtf8()).contains(QStringLiteral("Page 1 of 1")));
        QVERIFY(tsd_plain(footer.toUtf8()).contains(QStringLiteral("Confidential — for clients only")));
        QCOMPARE(tsd_plain(p.value(QStringLiteral("word/footer_first.xml"))).trimmed(),
                 QStringLiteral("Confidential — for clients only"));
        QVERIFY(p.value(QStringLiteral("word/document.xml")).contains("<w:titlePg/>"));
    }

    void a_plain_report_has_no_marks() {
        ReportDocument d;
        d.metadata.title = QStringLiteral("Note");
        d.metadata.footer_center.clear();
        d.metadata.show_page_numbers = false;
        d.metadata.landscape = true;
        d.components = {tsd_block(1, "text", QStringLiteral("One\nTwo"))};
        const auto p = tsd_parts(d, {});
        QVERIFY(!p.contains(QStringLiteral("word/header.xml")) && !p.contains(QStringLiteral("word/footer.xml")));
        const QString body = QString::fromUtf8(p.value(QStringLiteral("word/document.xml")));
        QVERIFY(body.contains(QStringLiteral("<w:pgSz w:w=\"16838\" w:h=\"11906\" w:orient=\"landscape\"/>")));
        QVERIFY(!body.contains(QStringLiteral("w:titlePg")) && !body.contains(QStringLiteral("w:background")));
        d.metadata.show_page_numbers = true;
        QVERIFY(tsd_plain(tsd_parts(d, {}).value(QStringLiteral("word/footer.xml"))).contains(QStringLiteral("1 / 1")));
        d.theme = report::themes::midnight_blue();
        const auto dark = tsd_parts(d, {});
        QVERIFY(dark.value(QStringLiteral("word/document.xml")).contains("<w:background w:color=\"0F172A\"/>"));
        QVERIFY(dark.value(QStringLiteral("word/settings.xml")).contains("displayBackgroundShape"));
    }

    void a_page_break_at_the_end_prints_nothing() {
        ReportDocument d;
        d.metadata.header_left = QStringLiteral("Head");
        for (const char* last : {"text", "table"}) {
            d.components = {
                tsd_block(1, last, QStringLiteral("One"), {{QStringLiteral("csv"), QStringLiteral("A,B\n1,2")}}),
                tsd_block(2, "page_break")};
            const auto p = tsd_parts(d, {});
            for (const char* part : {"word/document.xml", "word/header.xml", "word/footer.xml"})
                QVERIFY2(!p.value(QLatin1String(part)).contains("pageBreakBefore"), part);
        }
    }

    void cancelled_and_the_same_every_time() {
        docx::Options o;
        o.created = QDateTime(QDate(2026, 12, 28), QTime(10, 0), QTimeZone::UTC);
        QString error;
        QVERIFY(docx::write(tsd_report(), tsd_assets(), o, [] { return true; }, &error).isEmpty());
        QCOMPARE(error, QStringLiteral("cancelled"));
        const QByteArray file = docx::write(tsd_report(), tsd_assets(), o, {}, &error);
        QVERIFY(file.startsWith("PK") && error.isEmpty());
        QCOMPARE(docx::write(tsd_report(), tsd_assets(), o, {}, &error), file);
        const QString dir = qEnvironmentVariable("FINCEPT_EXPORT_SAMPLE_DIR");
        if (!dir.isEmpty()) {
            QFile f(QDir(dir).filePath(QStringLiteral("sample.docx")));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(file) == file.size());
        }
    }
};

QTEST_MAIN(TstReportDocx)
#include "tst_report_docx.moc"
