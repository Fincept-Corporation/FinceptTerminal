// src/services/report_builder/ReportExportMarks.h
//
// The marks of a report — watermark, confidentiality line, running header and footer — in the
// exports that have no pages: the web page and Markdown. The PDF and the .odt draw them on
// every page (paint_page_furniture, ReportOdtWriter); here they must not get lost either, and
// no {token} may reach the reader. Pure (Qt Core).
#pragma once

#include "core/report/ReportDocument.h"
#include "core/report/ReportVariables.h"

#include <QColor>
#include <QMap>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace fincept::services::report_marks {

using Vars = QMap<QString, QString>;

/// A header, footer or mark as printed: {title} {date} {author} {company} and the report's
/// {{variables}} replaced as on the page. There are no page numbers here, so {page} and {total}
/// go, together with the words that only belong to them ("Page {page} of {total}").
inline QString resolved(QString s, const report::ReportMetadata& m, const Vars& vars) {
    static const QRegularExpression page_re(
        QStringLiteral("(?:\\b(?:page|p\\.|pg\\.?|seite|página|pagina|pág\\.|strona|sayfa|sida|side)\\s*)?\\{page\\}"
                       "(?:\\s*(?:/|of|von|de|di|z|av|af)\\s*\\{total\\})?|\\{total\\}"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression ends_re(QStringLiteral("^[\\s|·•/,;:–—-]+|[\\s|·•/,;:–—-]+$"));
    if (s.contains(page_re)) {
        s.remove(page_re);
        s.remove(ends_re); // the separators that stood between the text and the number
    }
    s = report::vars::expand(s, vars); // first: "{{title}}" also contains "{title}"
    s.replace(QStringLiteral("{title}"), vars.value(QStringLiteral("title"), m.title));
    s.replace(QStringLiteral("{date}"), m.date);
    s.replace(QStringLiteral("{author}"), vars.value(QStringLiteral("author"), m.author));
    s.replace(QStringLiteral("{company}"), vars.value(QStringLiteral("company"), m.company));
    return s.trimmed();
}

/// Variables without a value anywhere in what a report prints, its title included.
inline QStringList unresolved_names(const report::ReportDocument& doc) {
    QStringList out = report::vars::unresolved_in(doc);
    const Vars vars = report::vars::context(doc.metadata);
    for (const QString& n : report::vars::references(doc.metadata.title))
        if (vars.value(n).trimmed().isEmpty() && !out.contains(n))
            out << n;
    return out;
}

/// The whole web page around the report's sections (`bodies`: their inner HTML).
/// `family` is a CSS-safe font family name.
inline QString web_page(const report::ReportMetadata& m, const report::ReportTheme& theme, const QString& family,
                        const QStringList& bodies) {
    const Vars vars = report::vars::context(m);
    auto text = [&](const QString& s) { return resolved(s, m, vars).toHtmlEscaped(); };
    auto band = [&](const QString& l, const QString& c, const QString& r, const char* cls) {
        const QString left = text(l), center = text(c), right = text(r);
        if (left.isEmpty() && center.isEmpty() && right.isEmpty())
            return QString();
        return QStringLiteral("<div class=\"%1\"><span>%2</span><span>%3</span><span>%4</span></div>")
            .arg(QString::fromLatin1(cls), left, center, right);
    };
    const QString watermark = text(m.watermark), confidential = text(m.confidentiality);
    const bool dark = QColor(theme.page_bg).lightness() < 128;

    // Document content: report colours, a print typeface and point sizes of its own.
    QString html = QStringLiteral("<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">");
    html += QStringLiteral("<title>%1</title>").arg(report::vars::display_title(m).toHtmlEscaped());
    html += QStringLiteral("<style>body{background:%1;color:%2;max-width:860px;margin:24px auto;padding:0 24px;"
                           "font-family:'%3',Arial,sans-serif;}"
                           ".band{display:flex;justify-content:space-between;color:#888;font-size:9pt;"
                           "border-bottom:1px solid #ccc;margin:8px 0;}"
                           ".band.footer{border-top:1px solid #ccc;border-bottom:none;}"
                           ".page-break{page-break-before:always;break-before:page;height:0;}"
                           "img{max-width:100%;height:auto;}table{border-collapse:collapse;}")
                .arg(theme.page_bg, theme.text_color, family);
    if (!confidential.isEmpty()) // above and below the text; on every sheet when the page is printed
        html += QStringLiteral(".confidential{color:%1;font-size:8pt;font-style:italic;text-align:center;margin:8px 0;}"
                               "@media print{.confidential.foot{position:fixed;bottom:0;left:0;right:0;margin:0;}}")
                    .arg(dark ? QStringLiteral("#888888") : QStringLiteral("#666666"));
    if (!watermark.isEmpty()) // stays in view while the page scrolls, and on every printed sheet
        html +=
            QStringLiteral(".watermark{position:fixed;top:50%;left:50%;transform:translate(-50%,-50%) rotate(-40deg);"
                           "font-size:min(16vw,140px);font-weight:700;white-space:nowrap;color:%1;opacity:%2;"
                           "pointer-events:none;z-index:1;}")
                .arg(theme.text_color, dark ? QStringLiteral("0.10") : QStringLiteral("0.08"));
    html += QStringLiteral("</style></head><body>");
    if (!watermark.isEmpty())
        html += QStringLiteral("<div class=\"watermark\">") + watermark + QStringLiteral("</div>");
    if (!confidential.isEmpty())
        html += QStringLiteral("<div class=\"confidential\">") + confidential + QStringLiteral("</div>");
    html += band(m.header_left, m.header_center, m.header_right, "band");
    html += bodies.join(QStringLiteral("<div class=\"page-break\"></div>"));
    html += band(m.footer_left, m.footer_center, m.footer_right, "band footer");
    if (!confidential.isEmpty())
        html += QStringLiteral("<div class=\"confidential foot\">") + confidential + QStringLiteral("</div>");
    html += QStringLiteral("</body></html>\n");
    return html;
}

/// `markdown` (report::md::write) with the marks: as front-matter keys when it has a front
/// matter, as a quoted line above the report and as the last line below it.
inline QString markdown_with_marks(QString markdown, const report::ReportMetadata& m) {
    const Vars vars = report::vars::context(m);
    const QString watermark = resolved(m.watermark, m, vars).simplified();
    const QString confidential = resolved(m.confidentiality, m, vars).simplified();
    if (watermark.isEmpty() && confidential.isEmpty())
        return markdown;
    auto escaped = [](const QString& s) {
        static const QString special = QStringLiteral("\\`*_[]<>|#");
        QString out;
        for (QChar ch : s) {
            if (special.contains(ch))
                out += QLatin1Char('\\');
            out += ch;
        }
        return out;
    };
    auto yaml = [](QString s) {
        s.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
        return QLatin1Char('"') + s + QLatin1Char('"');
    };
    const QString mark =
        watermark.isEmpty() ? QString() : QStringLiteral("**") + escaped(watermark) + QStringLiteral("**");
    const QString line =
        confidential.isEmpty() ? QString() : QLatin1Char('*') + escaped(confidential) + QLatin1Char('*');
    const QString both = mark.isEmpty() || line.isEmpty() ? mark + line : mark + QStringLiteral(" · ") + line;

    qsizetype at = 0; // where the report starts
    const qsizetype close =
        markdown.startsWith(QLatin1String("---\n")) ? markdown.indexOf(QLatin1String("\n---\n"), 3) : -1;
    if (close >= 0) {
        QString keys;
        if (!watermark.isEmpty())
            keys += QStringLiteral("watermark: ") + yaml(watermark) + QLatin1Char('\n');
        if (!confidential.isEmpty())
            keys += QStringLiteral("confidentiality: ") + yaml(confidential) + QLatin1Char('\n');
        markdown.insert(close + 1, keys);
        at = close + 1 + keys.size() + 4;
        while (at < markdown.size() && markdown.at(at) == QLatin1Char('\n'))
            ++at;
    }
    markdown.insert(at, QStringLiteral("> ") + both + QStringLiteral("\n\n"));
    while (markdown.endsWith(QLatin1Char('\n')))
        markdown.chop(1);
    return markdown + QStringLiteral("\n\n---\n\n") + both + QLatin1Char('\n');
}

} // namespace fincept::services::report_marks
