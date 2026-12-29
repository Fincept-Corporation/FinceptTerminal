// Unit tests for src/services/report_builder/ReportExportMarks.h: the confidentiality line, the
// watermark and the running header / footer in the exports without pages (web page, Markdown).

#include "services/report_builder/ReportExportMarks.h"

#include <QTest>

using namespace fincept;
using namespace fincept::services;

namespace {

report::ReportMetadata xm_meta() {
    report::ReportMetadata m;
    m.title = QStringLiteral("{{symbol}} — Earnings preview");
    m.author = QStringLiteral("R. Desk");
    m.company = QStringLiteral("Ash & Birch");
    m.date = QStringLiteral("2026-12-28");
    m.variables.insert(QStringLiteral("symbol"), QStringLiteral("AAPL"));
    m.variables.insert(QStringLiteral("client"), QStringLiteral("Fund <A>"));
    return m;
}

QString xm_text(const char* s) {
    const auto m = xm_meta();
    return report_marks::resolved(QString::fromUtf8(s), m, report::vars::context(m));
}

} // namespace

class TestReportExportMarks : public QObject {
    Q_OBJECT
  private slots:
    void tokens();
    void page_numbers_go();
    void names_without_a_value();
    void web_page_keeps_marks();
    void web_page_without_marks();
    void markdown_keeps_marks();
    void markdown_without_front_matter();
};

void TestReportExportMarks::tokens() {
    QCOMPARE(xm_text("{title}"), QStringLiteral("AAPL — Earnings preview"));
    QCOMPARE(xm_text("{company} · {author} · {date}"), QStringLiteral("Ash & Birch · R. Desk · 2026-12-28"));
    QCOMPARE(xm_text("{{Symbol}} for {{client}}"), QStringLiteral("AAPL for Fund <A>"));
    QCOMPARE(xm_text("{{title}}"), QStringLiteral("AAPL — Earnings preview"));
    QCOMPARE(xm_text("— Draft —"), QStringLiteral("— Draft —")); // no page number taken out: untouched
    QCOMPARE(xm_text(""), QString());
    // No value: it stays visible as typed (and the export asks first, see below).
    QCOMPARE(xm_text("For {{desk}}"), QStringLiteral("For {{desk}}"));
}

void TestReportExportMarks::page_numbers_go() {
    QCOMPARE(xm_text("Page {page} of {total}"), QString());
    QCOMPARE(xm_text("{page} / {total}"), QString());
    QCOMPARE(xm_text("{page}"), QString());
    QCOMPARE(xm_text("Seite {page} von {total}"), QString());
    QCOMPARE(xm_text("{title} | Page {page}"), QStringLiteral("AAPL — Earnings preview"));
    QCOMPARE(xm_text("p. {page} – {company}"), QStringLiteral("Ash & Birch"));
    QCOMPARE(xm_text("Research note {page}"), QStringLiteral("Research note"));
}

void TestReportExportMarks::names_without_a_value() {
    report::ReportDocument d;
    d.metadata = xm_meta();
    QVERIFY(report_marks::unresolved_names(d).isEmpty());
    d.metadata.variables.remove(QStringLiteral("symbol")); // used by the title only
    QCOMPARE(report_marks::unresolved_names(d), QStringList{QStringLiteral("symbol")});
    d.metadata.confidentiality = QStringLiteral("For {{desk}}, {{symbol}}");
    QCOMPARE(report_marks::unresolved_names(d), (QStringList{QStringLiteral("desk"), QStringLiteral("symbol")}));
}

void TestReportExportMarks::web_page_keeps_marks() {
    auto m = xm_meta();
    m.header_left = QStringLiteral("{title}");
    m.header_right = QStringLiteral("{date}");
    m.footer_center = QStringLiteral("{{symbol}} · Page {page} of {total}");
    m.watermark = QStringLiteral("DRAFT");
    m.confidentiality = QStringLiteral("Confidential — for {{client}} only");
    const QString html = report_marks::web_page(m, {}, QStringLiteral("Georgia"),
                                                {QStringLiteral("<p>one</p>"), QStringLiteral("<p>two</p>")});
    QVERIFY(html.contains(QStringLiteral("<title>AAPL — Earnings preview</title>")));
    QVERIFY(html.contains(QStringLiteral("<div class=\"watermark\">DRAFT</div>")));
    QCOMPARE(html.count(QStringLiteral("Confidential — for Fund &lt;A&gt; only")), 2); // above and below the text
    QVERIFY(html.contains(QStringLiteral("<span>AAPL — Earnings preview</span><span></span><span>2026-12-28</span>")));
    QVERIFY(html.contains(QStringLiteral("<span></span><span>AAPL</span><span></span>")));
    QVERIFY(html.contains(QStringLiteral("<p>one</p><div class=\"page-break\"></div><p>two</p>")));
    // Nothing between braces reaches the reader (the style sheet's own braces aside).
    const QString body = html.mid(html.indexOf(QStringLiteral("<body>")));
    QVERIFY(!body.contains(QLatin1Char('{')));
    QVERIFY(!html.left(html.indexOf(QStringLiteral("<style>"))).contains(QLatin1Char('{')));
    // The mark follows the page while it scrolls and is on every printed sheet.
    QVERIFY(html.contains(QStringLiteral(".watermark{position:fixed;")));
    QVERIFY(html.contains(QStringLiteral("@media print{.confidential.foot{position:fixed;")));
    // The style sheet came through the placeholders in one piece.
    QVERIFY(html.contains(QStringLiteral("translate(-50%,-50%)")) &&
            html.contains(QStringLiteral("img{max-width:100%;")));
    QVERIFY(!html.contains(QRegularExpression(QStringLiteral("%[0-9]"))));
}

void TestReportExportMarks::web_page_without_marks() {
    const auto m = xm_meta();
    const QString html = report_marks::web_page(m, {}, QStringLiteral("Georgia"), {QStringLiteral("<p>x</p>")});
    QVERIFY(!html.contains(QStringLiteral("watermark")));
    QVERIFY(!html.contains(QStringLiteral("confidential")));
    QVERIFY(!html.contains(QStringLiteral("<div class=\"band")));
    // A footer of page numbers alone leaves no empty band behind.
    auto n = m;
    n.footer_center = QStringLiteral("{page} / {total}");
    QVERIFY(
        !report_marks::web_page(n, {}, QStringLiteral("Georgia"), {}).contains(QStringLiteral("<div class=\"band")));
}

void TestReportExportMarks::markdown_keeps_marks() {
    auto m = xm_meta();
    m.watermark = QStringLiteral("DRAFT");
    m.confidentiality = QStringLiteral("Internal *use* \"only\"");
    const QString md = QStringLiteral("---\ntitle: \"T\"\n---\n\n# T\n\ntext\n");
    QCOMPARE(report_marks::markdown_with_marks(md, m),
             QStringLiteral(
                 "---\ntitle: \"T\"\nwatermark: \"DRAFT\"\nconfidentiality: \"Internal *use* \\\"only\\\"\"\n---\n\n"
                 "> **DRAFT** · *Internal \\*use\\* \"only\"*\n\n# T\n\ntext\n\n---\n\n"
                 "**DRAFT** · *Internal \\*use\\* \"only\"*\n"));
    // Nothing to mark: the text as it was written.
    QCOMPARE(report_marks::markdown_with_marks(md, xm_meta()), md);
}

void TestReportExportMarks::markdown_without_front_matter() {
    auto m = xm_meta();
    m.confidentiality = QStringLiteral("For {{client}}");
    QCOMPARE(report_marks::markdown_with_marks(QStringLiteral("# T\n\na\n\n---\n\nb\n"), m),
             QStringLiteral("> *For Fund \\<A\\>*\n\n# T\n\na\n\n---\n\nb\n\n---\n\n*For Fund \\<A\\>*\n"));
}

QTEST_GUILESS_MAIN(TestReportExportMarks)
#include "tst_report_export_marks.moc"
