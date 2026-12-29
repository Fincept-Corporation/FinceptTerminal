// src/services/report_builder/ReportDocxWriter.cpp — see ReportDocxWriter.h.
//
// Literal colours in this file are DOCUMENT ink (the printed page), the same values as
// screens/report_builder/ReportRenderer.cpp and core/report/ReportOdtWriter.cpp. Lengths the renderer
// gives in px (96 dpi) become twips (1/20 pt); point sizes are the renderer's x font_size / 12.
//
// Word refuses a file whose elements stand in another order than its schema says, so the property
// writers below write them in that order; tests/tst_report_docx.cpp checks it.
#include "services/report_builder/ReportDocxWriter.h"

#include "core/report/ReportBinding.h"
#include "core/report/ReportTableFormat.h"
#include "core/report/ReportVariables.h"
#include "core/report/ReportZipWriter.h"

#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QRegularExpression>
#include <QSizeF>
#include <QStringList>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>
#include <QTextTable>
#include <QUrl>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace fincept::services::report_docx {

namespace {

namespace ef = ::fincept::report::exportfmt;
namespace tf = ::fincept::report::tablefmt;
namespace vars = ::fincept::report::vars;
namespace outline = ::fincept::report::outline;
using ::fincept::report::ReportComponent;
using ::fincept::report::ReportDocument;
using ::fincept::report::ReportMetadata;

const char* const kDxRed = "#dc2626";
const char* const kDxGreen = "#16a34a";
const char* const kDxAmber = "#d97706";
const char* const kDxBlue = "#3b82f6";
const char* const kDxMono = "Consolas";
constexpr double kDxMm = 1440.0 / 25.4; ///< twips in a millimetre
constexpr double kDxPx = 15.0;          ///< twips in a pixel at 96 dpi
constexpr double kDxBandMm = 8.0;       ///< height of the running header / footer band
constexpr int kDxBulletList = 1;        ///< w:numId of every bullet list

using DxAttrs = std::initializer_list<std::pair<const char*, QString>>;

// ── Text and colours ────────────────────────────────────────────────────────

/// Without the characters XML 1.0 cannot carry (controls, unpaired surrogates, U+FFFE/F).
QString dx_clean(const QString& s) {
    QString out;
    out.reserve(s.size());
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if (ch.isHighSurrogate()) {
            if (i + 1 < s.size() && s.at(i + 1).isLowSurrogate()) {
                out += ch;
                out += s.at(++i);
            }
            continue;
        }
        const char16_t u = ch.unicode();
        if (ch.isLowSurrogate() || u >= 0xFFFE || (u < 0x20 && u != u'\t' && u != u'\n'))
            continue;
        out += ch;
    }
    return out;
}

QString dx_chop_newlines(QString s) {
    while (s.endsWith(QLatin1Char('\n')) || s.endsWith(QLatin1Char('\r')))
        s.chop(1);
    return s;
}

QString dx_int(double v) {
    return QString::number(std::isfinite(v) ? std::lround(v) : 0);
}

QColor dx_color(const QString& hex, const char* fallback) {
    const QColor c(hex.trimmed());
    return c.isValid() ? c : QColor(QLatin1String(fallback));
}

/// "RRGGBB", as Word writes colours.
QString dx_hex(const QColor& c) {
    return c.name(QColor::HexRgb).mid(1).toUpper();
}

QString dx_hex(const char* hex) {
    return dx_hex(QColor(QLatin1String(hex)));
}

/// `a` with `t` (0..1) of `b` mixed in.
QColor dx_blend(const QColor& a, const QColor& b, double t) {
    const auto mix = [t](int p, int q) {
        return std::clamp(static_cast<int>(std::lround(p * (1.0 - t) + q * t)), 0, 255);
    };
    return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue()));
}

// ── State ───────────────────────────────────────────────────────────────────

/// How a run of text looks; what is not set comes from the paragraph's style.
struct DxFont {
    double pt = 0;
    QString color{};
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool mono = false;
};

struct DxPara {
    QString style = QStringLiteral("Normal");
    DxFont font;   ///< what every run of it starts from
    QString align; ///< "" (the style's) | left | center | right
    int list = 0;  ///< w:numId, 0 = not a list item
    int level = 0;
    double before = -1; ///< px, -1 = the style's
    double after = -1;
    double left = -1;
    double right = -1;
    QString shade; ///< "RRGGBB"
};

struct DxPicture {
    QString path; ///< "media/chart_3.png"
    QString rel;
    QByteArray bytes;
};

struct DxLink {
    QString rel;
    QString url;
};

/// A numbered list: Word restarts the count only for a numbering instance of its own.
struct DxNumbering {
    int level = 0;
    int start = 1;
};

struct DxCtx {
    const ReportDocument* doc = nullptr;
    const ef::ExportAssets* assets = nullptr;
    QXmlStreamWriter* w = nullptr;
    QMap<QString, QString> vars;
    QVector<outline::Heading> headings;
    QHash<int, int> heading_index; ///< heading id -> index in `headings`
    QVector<DxPicture> pictures;
    QVector<DxLink> links;
    QVector<DxNumbering> numbered;
    double scale = 1.0;
    double content = 180 * kDxMm; ///< twips
    QString font;
    DxFont base;                            ///< of the open paragraph
    QVector<QPair<QString, DxFont>> prefix; ///< runs at the start of the next paragraph
    bool pending_break = false;             ///< the next paragraph starts a new page
    bool pending_soft = false;              ///< ...because of a cover page (a page_break after it adds nothing)
    bool after_table = false;               ///< nothing was written since the last table
    bool block_bold = false;                ///< the block's own B / I over everything it prints
    bool block_italic = false;
    int ids = 0; ///< bookmarks and drawings

    double pt(double v) const { return v * scale; }
    QColor paper() const { return dx_color(doc->theme.page_bg, "#ffffff"); }
    QColor ink() const { return dx_color(doc->theme.text_color, "#333333"); }
    QString meta_ink() const { return dx_hex(dx_color(doc->theme.meta_color, "#666666")); }
    QString heading_ink() const { return dx_hex(dx_color(doc->theme.heading_color, "#1a1a1a")); }
    QString accent() const { return dx_hex(dx_color(doc->theme.accent_color, "#d97706")); }
    QString divider() const { return dx_hex(dx_color(doc->theme.divider_color, "#cccccc")); }
};

// ── Elements ────────────────────────────────────────────────────────────────

void dx_empty(QXmlStreamWriter& w, const char* name, DxAttrs attrs = {}) {
    w.writeEmptyElement(QLatin1String(name));
    for (const auto& [key, value] : attrs)
        w.writeAttribute(QLatin1String(key), dx_clean(value));
}

void dx_val(QXmlStreamWriter& w, const char* name, const QString& value) {
    dx_empty(w, name, {{"w:val", value}});
}

void dx_fonts(QXmlStreamWriter& w, const QString& family) {
    dx_empty(w, "w:rFonts", {{"w:ascii", family}, {"w:hAnsi", family}, {"w:eastAsia", family}, {"w:cs", family}});
}

void dx_shade(QXmlStreamWriter& w, const QString& fill) {
    dx_empty(w, "w:shd", {{"w:val", QStringLiteral("clear")}, {"w:color", QStringLiteral("auto")}, {"w:fill", fill}});
}

/// Children of w:rPr, in the schema's order.
void dx_font_props(QXmlStreamWriter& w, const DxFont& f, const char* char_style = nullptr) {
    if (char_style)
        dx_val(w, "w:rStyle", QLatin1String(char_style));
    if (f.mono)
        dx_fonts(w, QLatin1String(kDxMono));
    if (f.bold) {
        dx_empty(w, "w:b");
        dx_empty(w, "w:bCs");
    }
    if (f.italic) {
        dx_empty(w, "w:i");
        dx_empty(w, "w:iCs");
    }
    if (f.strike)
        dx_empty(w, "w:strike");
    if (!f.color.isEmpty())
        dx_val(w, "w:color", f.color);
    if (f.pt > 0) {
        const QString half_points = dx_int(std::max(2.0, f.pt * 2.0));
        dx_val(w, "w:sz", half_points);
        dx_val(w, "w:szCs", half_points);
    }
}

/// Text with its tabs and line breaks (U+2028 is the break of a Markdown line).
void dx_chars(QXmlStreamWriter& w, const QString& raw) {
    const QString s = dx_clean(raw);
    QString part;
    const auto flush = [&] {
        if (part.isEmpty())
            return;
        w.writeStartElement("w:t");
        w.writeAttribute("xml:space", "preserve");
        w.writeCharacters(part);
        w.writeEndElement();
        part.clear();
    };
    for (const QChar ch : s) {
        if (ch == QLatin1Char('\t') || ch == QLatin1Char('\n') || ch == QChar::LineSeparator) {
            flush();
            dx_empty(w, ch == QLatin1Char('\t') ? "w:tab" : "w:br");
        } else {
            part += ch;
        }
    }
    flush();
}

/// A run of the open paragraph; `f` over the paragraph's own look.
void dx_run(DxCtx& x, const QString& text, DxFont f = {}, bool link = false) {
    if (text.isEmpty())
        return;
    f.pt = f.pt > 0 ? f.pt : x.base.pt;
    f.color = f.color.isEmpty() && !link ? x.base.color : f.color;
    f.bold = f.bold || x.base.bold || x.block_bold;
    f.italic = f.italic || x.base.italic || x.block_italic;
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:r");
    if (link || f.pt > 0 || !f.color.isEmpty() || f.bold || f.italic || f.strike || f.mono) {
        w.writeStartElement("w:rPr");
        dx_font_props(w, f, link ? "Hyperlink" : nullptr);
        w.writeEndElement();
    }
    dx_chars(w, text);
    w.writeEndElement();
}

/// A run that links to `href`. Word calls a file damaged when a target is not a proper address, so
/// anything else than a web or mail address stays text.
void dx_link(DxCtx& x, const QString& text, const QString& href, const DxFont& f) {
    const QUrl url(href.trimmed(), QUrl::StrictMode);
    static const QStringList kSchemes = {"http", "https", "mailto"};
    if (!url.isValid() || !kSchemes.contains(url.scheme().toLower())) {
        dx_run(x, text, f);
        return;
    }
    const QString target = QString::fromLatin1(url.toEncoded());
    QString rel;
    for (const DxLink& l : std::as_const(x.links))
        if (l.url == target)
            rel = l.rel;
    if (rel.isEmpty()) {
        rel = QStringLiteral("rIdLink%1").arg(x.links.size() + 1);
        x.links.append({rel, target});
    }
    x.w->writeStartElement("w:hyperlink");
    x.w->writeAttribute("r:id", rel);
    x.w->writeAttribute("w:history", "1");
    dx_run(x, text, f, true);
    x.w->writeEndElement();
}

void dx_start_p(DxCtx& x, const DxPara& p) {
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:p");
    w.writeStartElement("w:pPr"); // children in the schema's order
    dx_val(w, "w:pStyle", p.style);
    if (x.pending_break)
        dx_empty(w, "w:pageBreakBefore");
    if (p.list > 0) {
        w.writeStartElement("w:numPr");
        dx_val(w, "w:ilvl", QString::number(p.level));
        dx_val(w, "w:numId", QString::number(p.list));
        w.writeEndElement();
    }
    if (!p.shade.isEmpty())
        dx_shade(w, p.shade);
    if (p.before >= 0 || p.after >= 0) {
        w.writeEmptyElement("w:spacing");
        if (p.before >= 0)
            w.writeAttribute("w:before", dx_int(p.before * kDxPx));
        if (p.after >= 0)
            w.writeAttribute("w:after", dx_int(p.after * kDxPx));
    }
    if (p.left >= 0 || p.right >= 0) {
        w.writeEmptyElement("w:ind");
        if (p.left >= 0)
            w.writeAttribute("w:left", dx_int(p.left * kDxPx));
        if (p.right >= 0)
            w.writeAttribute("w:right", dx_int(p.right * kDxPx));
    }
    if (!p.align.isEmpty())
        dx_val(w, "w:jc", p.align);
    w.writeEndElement();
    x.pending_break = false;
    x.pending_soft = false;
    x.after_table = false;
    x.base = p.font;
    for (const auto& run : std::exchange(x.prefix, {}))
        dx_run(x, run.first, run.second);
}

void dx_end_p(DxCtx& x) {
    x.w->writeEndElement();
    x.base = {};
}

void dx_para(DxCtx& x, const DxPara& p, const QString& text) {
    dx_start_p(x, p);
    dx_run(x, text);
    dx_end_p(x);
}

DxPara dx_styled(const char* style, const QString& align = {}) {
    DxPara p;
    p.style = QLatin1String(style);
    p.align = align;
    return p;
}

/// A paragraph 4 pt high: Word joins two tables that touch, a table takes no page break, and the text
/// of a document must not end with a table.
void dx_spacer(DxCtx& x) {
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:p");
    w.writeStartElement("w:pPr");
    if (x.pending_break)
        dx_empty(w, "w:pageBreakBefore");
    dx_empty(w, "w:spacing",
             {{"w:before", QStringLiteral("0")},
              {"w:after", QStringLiteral("0")},
              {"w:line", QStringLiteral("80")},
              {"w:lineRule", QStringLiteral("exact")}});
    w.writeEndElement();
    w.writeEndElement();
    x.pending_break = false;
    x.pending_soft = false;
    x.after_table = false;
}

// ── Pictures ────────────────────────────────────────────────────────────────

/// The bytes with the extension of what they are; other formats than Word reads become PNG.
bool dx_picture_bytes(const ef::ImageAsset& a, QByteArray* bytes, QString* ext) {
    *bytes = a.bytes;
    if (a.bytes.startsWith("\x89PNG"))
        *ext = QStringLiteral("png");
    else if (a.bytes.startsWith("\xFF\xD8"))
        *ext = QStringLiteral("jpg");
    else if (a.bytes.startsWith("GIF8"))
        *ext = QStringLiteral("gif");
    else {
        const QImage image = QImage::fromData(a.bytes);
        QBuffer png(bytes);
        bytes->clear();
        if (image.isNull() || !png.open(QIODevice::WriteOnly) || !image.save(&png, "PNG"))
            return false;
        *ext = QStringLiteral("png");
    }
    return true;
}

/// Size on the page (px at 96 dpi): the asset's display size, else the block's width (clamped like the
/// renderer) with the picture's aspect.
QSizeF dx_display_px(const ReportComponent& c, const ef::ImageAsset& a, double default_w, double min_w,
                     double content_px, double default_aspect) {
    if (a.display_px.width() > 0 && a.display_px.height() > 0)
        return a.display_px;
    bool ok = false;
    double w = c.config.value(QStringLiteral("width")).toDouble(&ok);
    if (!ok || w <= 0)
        w = default_w;
    w = std::clamp(w, min_w, std::max(min_w, content_px));
    const double aspect = a.pixels.width() > 0 && a.pixels.height() > 0
                              ? static_cast<double>(a.pixels.height()) / a.pixels.width()
                              : default_aspect;
    return {w, w * aspect};
}

/// The picture in the open paragraph, at most `max_twips` wide.
void dx_picture(DxCtx& x, const QString& name, int id, const ef::ImageAsset& a, QSizeF px, double max_twips,
                const QString& described) {
    QByteArray bytes;
    QString ext;
    if (!dx_picture_bytes(a, &bytes, &ext)) {
        dx_run(x, QStringLiteral("[%1]").arg(described.isEmpty() ? name : described));
        return;
    }
    const QString path = QStringLiteral("media/%1_%2.%3").arg(name.toLower()).arg(id).arg(ext);
    QString rel;
    for (const DxPicture& p : std::as_const(x.pictures))
        if (p.path == path)
            rel = p.rel;
    if (rel.isEmpty()) {
        rel = QStringLiteral("rIdPicture%1").arg(x.pictures.size() + 1);
        x.pictures.append({path, rel, bytes});
    }
    const double cap = std::min(max_twips, x.content) / kDxPx;
    if (px.width() > cap)
        px *= cap / px.width();
    const QString cx = dx_int(std::max(1.0, px.width()) * 9525.0), cy = dx_int(std::max(1.0, px.height()) * 9525.0);
    const QString number = QString::number(++x.ids);
    const QString title = QStringLiteral("%1 %2").arg(name).arg(id);

    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:r");
    w.writeStartElement("w:drawing");
    w.writeStartElement("wp:inline");
    for (const char* side : {"distT", "distB", "distL", "distR"})
        w.writeAttribute(QLatin1String(side), "0");
    dx_empty(w, "wp:extent", {{"cx", cx}, {"cy", cy}});
    dx_empty(w, "wp:docPr", {{"id", number}, {"name", title}, {"descr", described.trimmed()}});
    w.writeStartElement("wp:cNvGraphicFramePr");
    dx_empty(w, "a:graphicFrameLocks", {{"noChangeAspect", QStringLiteral("1")}});
    w.writeEndElement();
    w.writeStartElement("a:graphic");
    w.writeStartElement("a:graphicData");
    w.writeAttribute("uri", "http://schemas.openxmlformats.org/drawingml/2006/picture");
    w.writeStartElement("pic:pic");
    w.writeStartElement("pic:nvPicPr");
    dx_empty(w, "pic:cNvPr", {{"id", number}, {"name", title}});
    dx_empty(w, "pic:cNvPicPr");
    w.writeEndElement();
    w.writeStartElement("pic:blipFill");
    dx_empty(w, "a:blip", {{"r:embed", rel}});
    w.writeStartElement("a:stretch");
    dx_empty(w, "a:fillRect");
    w.writeEndElement();
    w.writeEndElement(); // blipFill
    w.writeStartElement("pic:spPr");
    w.writeStartElement("a:xfrm");
    dx_empty(w, "a:off", {{"x", QStringLiteral("0")}, {"y", QStringLiteral("0")}});
    dx_empty(w, "a:ext", {{"cx", cx}, {"cy", cy}});
    w.writeEndElement();
    w.writeStartElement("a:prstGeom");
    w.writeAttribute("prst", "rect");
    dx_empty(w, "a:avLst");
    w.writeEndElement();
    w.writeEndElement(); // spPr
    w.writeEndElement(); // pic
    w.writeEndElement(); // graphicData
    w.writeEndElement(); // graphic
    w.writeEndElement(); // inline
    w.writeEndElement(); // drawing
    w.writeEndElement(); // run
}

// ── Tables ──────────────────────────────────────────────────────────────────

void dx_border(QXmlStreamWriter& w, const char* side, const QString& color, int eighths) {
    dx_empty(w, side,
             {{"w:val", QStringLiteral("single")},
              {"w:sz", QString::number(eighths)},
              {"w:space", QStringLiteral("0")},
              {"w:color", color}});
}

/// Starts a table and answers its column widths in twips. `border` empty = no lines.
QVector<double> dx_start_table(DxCtx& x, const QVector<double>& percent, double width, double indent,
                               const QString& border, double cell_margin_pt, const QString& caption) {
    if (x.after_table || x.pending_break)
        dx_spacer(x);
    double sum = 0;
    for (const double v : percent)
        sum += std::max(0.0, v);
    QVector<double> widths;
    for (const double v : percent)
        widths << std::max(1.0, width * (sum > 0 ? std::max(0.0, v) / sum : 1.0 / static_cast<double>(percent.size())));

    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:tbl");
    w.writeStartElement("w:tblPr"); // children in the schema's order
    dx_empty(w, "w:tblW", {{"w:w", dx_int(width)}, {"w:type", QStringLiteral("dxa")}});
    if (indent > 0)
        dx_empty(w, "w:tblInd", {{"w:w", dx_int(indent)}, {"w:type", QStringLiteral("dxa")}});
    if (!border.isEmpty()) {
        w.writeStartElement("w:tblBorders");
        for (const char* side : {"w:top", "w:left", "w:bottom", "w:right", "w:insideH", "w:insideV"})
            dx_border(w, side, border, 4);
        w.writeEndElement();
    }
    dx_empty(w, "w:tblLayout", {{"w:type", QStringLiteral("fixed")}});
    w.writeStartElement("w:tblCellMar");
    for (const char* side : {"w:top", "w:left", "w:bottom", "w:right"})
        dx_empty(w, side, {{"w:w", dx_int(cell_margin_pt * 20.0)}, {"w:type", QStringLiteral("dxa")}});
    w.writeEndElement();
    if (!caption.trimmed().isEmpty())
        dx_val(w, "w:tblCaption", caption.trimmed());
    w.writeEndElement();
    w.writeStartElement("w:tblGrid");
    for (const double v : std::as_const(widths))
        dx_empty(w, "w:gridCol", {{"w:w", dx_int(v)}});
    w.writeEndElement();
    return widths;
}

void dx_end_table(DxCtx& x) {
    x.w->writeEndElement();
    x.after_table = true;
}

/// Starts a row; it is never torn apart between two pages.
void dx_start_row(DxCtx& x, bool repeated_header) {
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:tr");
    w.writeStartElement("w:trPr");
    dx_empty(w, "w:cantSplit");
    if (repeated_header)
        dx_empty(w, "w:tblHeader");
    w.writeEndElement();
}

void dx_start_cell(DxCtx& x, double width, const QString& fill = {}, const QString& top_rule = {}) {
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:tc");
    w.writeStartElement("w:tcPr");
    dx_empty(w, "w:tcW", {{"w:w", dx_int(width)}, {"w:type", QStringLiteral("dxa")}});
    if (!top_rule.isEmpty()) {
        w.writeStartElement("w:tcBorders");
        dx_border(w, "w:top", top_rule, 8);
        w.writeEndElement();
    }
    if (!fill.isEmpty())
        dx_shade(w, fill);
    w.writeEndElement();
}

void dx_end_cell(DxCtx& x) {
    // A cell must end with a paragraph (a list or table of its own Markdown may have come last).
    if (x.after_table)
        dx_spacer(x);
    x.w->writeEndElement();
}

/// The formatted table as printed: widths, header rows (repeated on every page), alignment, header /
/// zebra / colour-scale backgrounds, totals row.
void dx_grid(DxCtx& x, const tf::FormattedTable& t, const QString& caption) {
    const int cols = std::max(1, t.columns);
    const int rows = static_cast<int>(t.rows.size());
    const double cell_pt = x.pt(rows > 30 || cols > 7 ? 9 : 10);
    const QString ink = dx_hex(x.ink());
    const QString header_bg = dx_hex(dx_color(x.doc->theme.table_header_bg, "#f0f0f0"));
    const QString header_fg = dx_hex(dx_color(x.doc->theme.table_header_fg, "#1a1a1a"));
    const QString zebra = dx_hex(dx_blend(x.paper(), x.ink(), 0.035));
    const auto widths = dx_start_table(x, t.widths.size() == cols ? t.widths : tf::default_widths(cols), x.content, 0,
                                       x.divider(), 3, caption);
    for (int r = 0; r < rows; ++r) {
        const bool header = r < t.header_rows;
        const bool total_row = r == t.totals_row;
        dx_start_row(x, header && t.header_repeat);
        for (int c = 0; c < cols; ++c) {
            const tf::Cell cell = t.rows[r].value(c);
            const bool total = total_row || cell.total;
            QString fill;
            if (header)
                fill = header_bg;
            else if (!cell.background.isEmpty())
                fill = dx_hex(dx_color(cell.background, "#ffffff"));
            else if (t.zebra && !total_row && (r - t.header_rows) % 2 == 1)
                fill = zebra;
            dx_start_cell(x, widths.at(c), fill, total ? ink : QString());
            DxPara p = dx_styled(header ? "TableHeading" : "TableText", cell.align);
            p.font.pt = cell_pt;
            p.font.color = header ? header_fg : ink;
            p.font.bold = header || total;
            dx_para(x, p, cell.text);
            dx_end_cell(x);
        }
        x.w->writeEndElement();
    }
    dx_end_table(x);
}

// ── Markdown ────────────────────────────────────────────────────────────────

/// The words of one block, with their looks and links.
void dx_fragments(DxCtx& x, const QTextBlock& block) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        const QTextCharFormat cf = f.charFormat();
        DxFont font;
        font.bold = cf.fontWeight() >= QFont::Bold;
        font.italic = cf.fontItalic();
        font.strike = cf.fontStrikeOut();
        font.mono = cf.fontFixedPitch();
        if (cf.isImageFormat()) { // a picture inside a text: its description
            const QString alt = cf.property(QTextFormat::ImageAltText).toString();
            dx_run(x, QStringLiteral("[%1]").arg(alt.isEmpty() ? cf.toImageFormat().name() : alt), font);
        } else if (cf.isAnchor() && !cf.anchorHref().isEmpty()) {
            dx_link(x, f.text(), cf.anchorHref(), font);
        } else {
            dx_run(x, f.text(), font);
        }
    }
}

/// Text that may hold **bold** and the like, in the open paragraph.
void dx_inline(DxCtx& x, const QString& text) {
    if (!text.contains(QLatin1String("**")) && !text.contains(QLatin1String("__"))) {
        dx_run(x, text);
        return;
    }
    QTextDocument md;
    md.setMarkdown(text);
    for (QTextBlock b = md.begin(); b.isValid(); b = b.next()) {
        if (b != md.begin())
            dx_run(x, QStringLiteral("\n"));
        dx_fragments(x, b);
    }
}

void dx_markdown_table(DxCtx& x, const QTextTable& t) {
    const auto widths = dx_start_table(x, QVector<double>(t.columns(), 1.0), x.content, 0, x.divider(), 3, {});
    for (int r = 0; r < t.rows(); ++r) {
        dx_start_row(x, r == 0);
        for (int c = 0; c < t.columns(); ++c) {
            dx_start_cell(x, widths.at(c));
            DxPara p = dx_styled("TableText");
            p.font.bold = r == 0;
            dx_start_p(x, p);
            dx_fragments(x, t.cellAt(r, c).firstCursorPosition().block());
            dx_end_p(x);
            dx_end_cell(x);
        }
        x.w->writeEndElement();
    }
    dx_end_table(x);
}

/// A Markdown body, read the way the page reads it (ReportRenderer: insertMarkdown).
void dx_markdown(DxCtx& x, const QString& body, const DxPara& base) {
    QTextDocument md;
    md.setMarkdown(body);
    QHash<const QTextList*, int> numbered;
    for (QTextBlock b = md.begin(); b.isValid();) {
        if (const QTextTable* table = QTextCursor(b).currentTable()) {
            dx_markdown_table(x, *table);
            b = md.findBlock(table->lastPosition() + 1);
            continue;
        }
        const QTextBlockFormat bf = b.blockFormat();
        const QTextList* list = b.textList();
        if (bf.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) {
            dx_para(x, dx_styled("ReportDivider"), {});
        } else if (!b.text().trimmed().isEmpty() || list) {
            DxPara p = base;
            if (list) {
                p.level = std::clamp(list->format().indent() - 1, 0, 8);
                p.style = QStringLiteral("ListParagraph");
                if (list->format().style() > QTextListFormat::ListDecimal) { // disc, circle, square
                    p.list = kDxBulletList;
                } else {
                    if (!numbered.contains(list)) {
                        x.numbered.append({p.level, std::max(0, list->format().start())});
                        numbered.insert(list, kDxBulletList + static_cast<int>(x.numbered.size()));
                    }
                    p.list = numbered.value(list);
                }
            } else if (bf.hasProperty(QTextFormat::BlockCodeFence) || bf.hasProperty(QTextFormat::BlockCodeLanguage)) {
                p.style = QStringLiteral("Code");
            } else if (const int quoted = bf.intProperty(QTextFormat::BlockQuoteLevel); quoted > 0) {
                p.left = 24.0 * quoted;
            } else if (bf.indent() > 0) { // a further paragraph of a list item
                p.left = 6.0 * kDxMm / kDxPx * bf.indent();
            }
            p.font.bold = p.font.bold || bf.headingLevel() > 0;
            dx_start_p(x, p);
            if (bf.marker() != QTextBlockFormat::MarkerType::NoMarker)
                dx_run(x, bf.marker() == QTextBlockFormat::MarkerType::Checked ? QStringLiteral("☑ ")
                                                                               : QStringLiteral("☐ "));
            dx_fragments(x, b);
            dx_end_p(x);
        }
        b = b.next();
    }
}

// ── Blocks ──────────────────────────────────────────────────────────────────

QString dx_cfg(const ReportComponent& c, const char* key) {
    return c.config.value(QLatin1String(key)).trimmed();
}

void dx_doc_header(DxCtx& x) {
    const ReportMetadata& m = x.doc->metadata;
    dx_para(x, dx_styled("Title"), vars::expand(m.title, x.vars));
    QStringList parts;
    for (const QString& s : {m.author, m.company, m.date})
        if (!s.trimmed().isEmpty())
            parts << vars::expand(s, x.vars);
    dx_para(x, dx_styled("Subtitle"), parts.join(QStringLiteral("  ·  ")));
}

void dx_heading(DxCtx& x, const ReportComponent& c) {
    outline::Heading h;
    h.level = std::clamp(c.config.value(QStringLiteral("level"), QStringLiteral("1")).toInt(), 1, 3);
    h.text = c.content;
    h = x.headings.value(x.heading_index.value(c.id, -1), h);
    dx_start_p(x, dx_styled(qPrintable(QStringLiteral("Heading%1").arg(h.level))));
    const QString mark = QString::number(++x.ids); // the table of contents leads here
    dx_empty(*x.w, "w:bookmarkStart", {{"w:id", mark}, {"w:name", QStringLiteral("_Toc%1").arg(c.id)}});
    dx_run(x, outline::heading_label(h));
    dx_empty(*x.w, "w:bookmarkEnd", {{"w:id", mark}});
    dx_end_p(x);
}

void dx_text(DxCtx& x, const ReportComponent& c) {
    if (c.config.value(QStringLiteral("style")) == QLatin1String("caption")) {
        dx_para(x, dx_styled("Caption"), dx_chop_newlines(c.content));
        return;
    }
    if (ef::text_is_markdown(c)) {
        dx_markdown(x, c.content, dx_styled("BodyText"));
        return;
    }
    for (const QString& line :
         dx_chop_newlines(c.content).split(QLatin1Char('\n'))) // one paragraph per line, as on the page
        dx_para(x, dx_styled("BodyText"), line);
}

void dx_table(DxCtx& x, const ReportComponent& c) {
    const QString title = dx_cfg(c, "title");
    if (!title.isEmpty())
        dx_para(x, dx_styled("ReportTableTitle"), title);
    const ef::PrintedTable printed = ef::printed_table(c, *x.assets, x.paper().name());
    dx_grid(x, printed.table, title);
    QStringList notes{dx_cfg(c, "note"), printed.truncated};
    notes.removeAll(QString());
    if (!notes.isEmpty())
        dx_para(x, dx_styled("ReportNote"), notes.join(QLatin1Char(' ')));
}

void dx_chart(DxCtx& x, const ReportComponent& c) {
    const auto it = x.assets->charts.constFind(c.id);
    if (it == x.assets->charts.cend())
        return;
    const QString title = c.config.value(QStringLiteral("title"), QStringLiteral("Chart"));
    dx_start_p(x, dx_styled("ReportFigure"));
    dx_picture(x, QStringLiteral("Chart"), c.id, *it, dx_display_px(c, *it, 640, 160, x.content / kDxPx, 0.5),
               x.content, title);
    dx_end_p(x);
    if (const QString caption = dx_cfg(c, "caption"); !caption.isEmpty())
        dx_para(x, dx_styled("Caption", QStringLiteral("center")), caption);
    if (c.config.value(QStringLiteral("sample")) == QLatin1String("1")) {
        // Template placeholder numbers must never pass for real data.
        DxPara p = dx_styled("Normal", QStringLiteral("center"));
        p.font.pt = x.pt(9);
        p.font.color = dx_hex(kDxRed);
        p.font.bold = true;
        dx_para(x, p, QStringLiteral("SAMPLE DATA — placeholder values from the template, replace before publishing"));
    }
}

void dx_sparkline(DxCtx& x, const ReportComponent& c) {
    const QString title = c.config.value(QStringLiteral("title"));
    const QString change = dx_cfg(c, "change_pct");
    DxPara p;
    p.before = 3;
    p.after = 2;
    p.font.pt = x.pt(11);
    dx_start_p(x, p);
    if (!title.isEmpty())
        dx_run(x, title + QStringLiteral("  "), {0, {}, true});
    if (const QString now = dx_cfg(c, "current"); !now.isEmpty())
        dx_run(x, now + QStringLiteral("  "), {0, x.accent()});
    if (!change.isEmpty())
        dx_run(x, change + (change.endsWith(QLatin1Char('%')) ? QString() : QStringLiteral("%")) + QStringLiteral("  "),
               {x.pt(10), dx_hex(change.startsWith(QLatin1Char('-')) ? kDxRed : kDxGreen)});
    const auto it = x.assets->charts.constFind(c.id);
    if (it != x.assets->charts.cend() && !it->bytes.isEmpty())
        dx_picture(x, QStringLiteral("Sparkline"), c.id, *it,
                   it->display_px.width() > 0 && it->display_px.height() > 0 ? it->display_px : QSizeF(160, 40),
                   x.content, title);
    dx_end_p(x);
}

void dx_image(DxCtx& x, const ReportComponent& c) {
    const auto it = x.assets->images.constFind(c.id);
    if (it == x.assets->images.cend())
        return;
    const QString wanted = c.config.value(QStringLiteral("align"));
    const QString align =
        wanted == QLatin1String("center") || wanted == QLatin1String("right") ? wanted : QStringLiteral("left");
    const QString caption = dx_cfg(c, "caption");
    DxPara p = dx_styled("ReportFigure", align);
    p.before = 4;
    p.after = 2;
    dx_start_p(x, p);
    dx_picture(x, QStringLiteral("Image"), c.id, *it, dx_display_px(c, *it, 400, 40, x.content / kDxPx, 0.75),
               x.content, caption);
    dx_end_p(x);
    if (!caption.isEmpty())
        dx_para(x, dx_styled("Caption", align), caption);
}

void dx_stats(DxCtx& x, const ReportComponent& c) {
    const QString title = c.config.value(QStringLiteral("title"), QStringLiteral("Key Statistics"));
    dx_para(x, dx_styled("ReportBlockTitle"), title);
    const QStringList lines = c.config.value(QStringLiteral("data")).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QStringList tones = c.config.value(QStringLiteral("tones")).split(QLatin1Char(','));
    const auto widths = dx_start_table(x, {25, 25, 25, 25}, x.content, 0, x.divider(), 3, title);
    for (int row = 0; 2LL * row < lines.size(); ++row) {
        dx_start_row(x, false);
        for (int k = 0; k < 2; ++k) {
            const int i = row * 2 + k;
            const QString line = lines.value(i);
            const int colon = static_cast<int>(line.indexOf(QLatin1Char(':')));
            const QString tone = tones.value(i).trimmed();
            DxPara label = dx_styled("TableText");
            label.font.pt = x.pt(9.5);
            label.font.color = x.meta_ink();
            DxPara value = dx_styled("TableText", QStringLiteral("right"));
            value.font.pt = x.pt(10.5);
            value.font.bold = true;
            value.font.color = tone == QLatin1String("positive")   ? dx_hex(kDxGreen)
                               : tone == QLatin1String("negative") ? dx_hex(kDxRed)
                               : tone == QLatin1String("warning")  ? dx_hex(kDxAmber)
                                                                   : dx_hex(x.ink());
            dx_start_cell(x, widths.at(2LL * k));
            dx_para(x, label, (colon >= 0 ? line.left(colon) : line).trimmed());
            dx_end_cell(x);
            dx_start_cell(x, widths.at(2 * k + 1));
            dx_para(x, value, colon >= 0 ? line.mid(colon + 1).trimmed() : QString());
            dx_end_cell(x);
        }
        x.w->writeEndElement();
    }
    dx_end_table(x);
}

void dx_market(DxCtx& x, const ReportComponent& c) {
    const QString symbol = dx_cfg(c, "symbol"), currency = dx_cfg(c, "currency"), change = dx_cfg(c, "change_pct");
    const QString name = c.config.value(QStringLiteral("name"), symbol);
    const QString high = dx_cfg(c, "high"), low = dx_cfg(c, "low"), volume = dx_cfg(c, "volume");
    DxPara p;
    p.shade = dx_hex(dx_color(x.doc->theme.quote_bg, "#f9f9f9"));
    p.left = 10;
    p.before = 4;
    p.after = 2;
    dx_start_p(x, p);
    dx_run(x, symbol + QStringLiteral("  "), {x.pt(13), x.accent(), true});
    if (!name.isEmpty() && name != symbol)
        dx_run(x, name + QStringLiteral("  "), {x.pt(11), x.meta_ink()});
    dx_run(x,
           dx_cfg(c, "price") + (currency.isEmpty() ? QString() : QLatin1Char(' ') + currency) + QStringLiteral("  "),
           {x.pt(13), {}, true});
    if (!change.isEmpty()) {
        const bool fell = change.startsWith(QLatin1Char('-'));
        dx_run(x,
               (fell || change.startsWith(QLatin1Char('+')) ? QString() : QStringLiteral("+")) + change +
                   QLatin1Char('%'),
               {x.pt(12), dx_hex(fell ? kDxRed : kDxGreen), true});
    }
    dx_end_p(x);
    QString detail;
    if (!high.isEmpty() && !low.isEmpty())
        detail = QStringLiteral("H: %1  L: %2  ").arg(high, low);
    if (!volume.isEmpty()) {
        bool ok = false;
        const double v = QString(volume).remove(QLatin1Char(',')).toDouble(&ok);
        detail += QStringLiteral("Vol: ") + (!ok        ? volume
                                             : v >= 1e9 ? QString::number(v / 1e9, 'f', 2) + QLatin1Char('B')
                                             : v >= 1e6 ? QString::number(v / 1e6, 'f', 2) + QLatin1Char('M')
                                             : v >= 1e3 ? QString::number(v / 1e3, 'f', 1) + QLatin1Char('K')
                                                        : volume);
    }
    if (!detail.isEmpty()) {
        p.font.pt = x.pt(10);
        p.font.color = x.meta_ink();
        dx_para(x, p, detail);
    }
}

/// A boxed note: one shaded cell, which holds several paragraphs.
void dx_callout(DxCtx& x, const ReportComponent& c) {
    struct Look {
        const char* style;
        const char* light;
        const char* dark;
        const char* ink;
        const char* icon;
    };
    static const Look kLooks[] = {{"info", "#eff6ff", "#0c1a33", kDxBlue, "ℹ"},
                                  {"success", "#f0fdf4", "#052e16", kDxGreen, "✓"},
                                  {"warning", "#fffbeb", "#1c1506", kDxAmber, "⚠"},
                                  {"danger", "#fef2f2", "#1f0505", kDxRed, "✗"}};
    const QString style = c.config.value(QStringLiteral("style"));
    const Look* look = &kLooks[0];
    for (const Look& l : kLooks)
        if (style == QLatin1String(l.style))
            look = &l;
    const QString heading = c.config.value(QStringLiteral("heading"));
    const QString icon = QString::fromUtf8(look->icon) + QStringLiteral("  ");
    const double width = std::max(20.0 * kDxMm, x.content - 22 * kDxPx);
    dx_start_table(x, {100}, width, 14 * kDxPx, {}, 4, heading);
    dx_start_row(x, false);
    dx_start_cell(x, width, dx_hex(x.paper().lightness() < 100 ? look->dark : look->light));
    DxPara body_p;
    body_p.font.pt = x.pt(11);
    if (!heading.isEmpty()) {
        DxPara p;
        p.font = {x.pt(12), dx_hex(look->ink), true};
        dx_para(x, p, icon + heading);
    } else {
        x.prefix.append({icon, {x.pt(12), dx_hex(look->ink)}});
    }
    const QString body = dx_chop_newlines(c.content);
    if (!body.trimmed().isEmpty()) {
        if (body.contains(QLatin1String("**")) || body.contains(QLatin1String("__")) ||
            body.contains(QLatin1String("\n- "))) {
            dx_markdown(x, body, body_p);
        } else {
            for (const QString& line : body.split(QLatin1Char('\n')))
                dx_para(x, body_p, line);
        }
    }
    if (!x.prefix.isEmpty()) // nothing took the icon
        dx_para(x, body_p, {});
    dx_end_cell(x);
    x.w->writeEndElement();
    dx_end_table(x);
}

void dx_list(DxCtx& x, const ReportComponent& c) {
    for (const QString& item : c.content.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        DxPara p = dx_styled("ListParagraph");
        p.list = kDxBulletList;
        dx_start_p(x, p);
        dx_inline(x, item);
        dx_end_p(x);
    }
}

void dx_field_char(QXmlStreamWriter& w, const char* type) {
    w.writeStartElement("w:r");
    dx_empty(w, "w:fldChar", {{"w:fldCharType", QLatin1String(type)}});
    w.writeEndElement();
}

/// A table of contents Word can update; the entries written here have no page numbers.
void dx_toc(DxCtx& x) {
    dx_para(x, dx_styled("TOCHeading"), QStringLiteral("Table of Contents"));
    if (x.headings.isEmpty()) {
        DxPara p;
        p.font = {x.pt(11), x.meta_ink(), false, true};
        dx_para(x, p, QStringLiteral("  (No headings found in document)"));
        return;
    }
    QXmlStreamWriter& w = *x.w;
    for (int i = 0; i < x.headings.size(); ++i) {
        const outline::Heading& h = x.headings[i];
        dx_start_p(x, dx_styled(qPrintable(QStringLiteral("TOC%1").arg(h.level))));
        if (i == 0) {
            dx_field_char(w, "begin");
            w.writeStartElement("w:r");
            w.writeStartElement("w:instrText");
            w.writeAttribute("xml:space", "preserve");
            w.writeCharacters(QStringLiteral(" TOC \\o \"1-3\" \\h \\z \\u "));
            w.writeEndElement();
            w.writeEndElement();
            dx_field_char(w, "separate");
        }
        w.writeStartElement("w:hyperlink");
        w.writeAttribute("w:anchor", QStringLiteral("_Toc%1").arg(h.id));
        w.writeAttribute("w:history", "1");
        dx_run(x, (h.number.isEmpty() ? QStringLiteral("%1.").arg(i + 1) : h.number) + QStringLiteral("  "),
               {0, x.accent(), true});
        dx_run(x, h.text);
        w.writeEndElement();
        if (i + 1 == x.headings.size())
            dx_field_char(w, "end");
        dx_end_p(x);
    }
}

void dx_cover(DxCtx& x, const ReportComponent& c) {
    const ReportMetadata& m = x.doc->metadata;
    const auto logo = x.assets->images.constFind(c.id);
    const bool has_logo = logo != x.assets->images.cend() && !logo->bytes.isEmpty();
    if (has_logo) {
        QSizeF px = logo->display_px;
        if (px.width() <= 0 || px.height() <= 0)
            px = logo->pixels.width() > 0 && logo->pixels.height() > 0 ? QSizeF(logo->pixels) : QSizeF(227, 76);
        dx_start_p(x, dx_styled("ReportCoverLogo"));
        dx_picture(x, QStringLiteral("Logo"), c.id, *logo, px, 60.0 * kDxMm, QStringLiteral("Logo"));
        dx_end_p(x);
    }
    DxPara title = dx_styled("ReportCoverTitle");
    if (has_logo)
        title.before = 10.0 * kDxMm / kDxPx;
    dx_para(x, title, dx_cfg(c, "title").isEmpty() ? vars::expand(m.title, x.vars) : dx_cfg(c, "title"));
    if (const QString s = dx_cfg(c, "subtitle"); !s.isEmpty())
        dx_para(x, dx_styled("ReportCoverSubtitle"), s);
    QString byline = dx_cfg(c, "byline");
    if (byline.isEmpty()) {
        QStringList parts;
        for (const QString& s : {m.author, m.company})
            if (!s.trimmed().isEmpty())
                parts << vars::expand(s.trimmed(), x.vars);
        byline = parts.join(QStringLiteral(" · "));
    }
    const QString date = dx_cfg(c, "date").isEmpty() ? m.date.trimmed() : dx_cfg(c, "date");
    for (const QString& s : {byline, date})
        if (!s.isEmpty())
            dx_para(x, dx_styled("ReportCoverByline"), s);
    if (const QString s = dx_cfg(c, "disclaimer"); !s.isEmpty())
        dx_para(x, dx_styled("ReportCoverDisclaimer"), s);
    x.pending_break = true; // the report starts on the next page
    x.pending_soft = true;
}

void dx_block(DxCtx& x, const ReportComponent& c) {
    const QString& t = c.type;
    if (t == QLatin1String("page_break")) {
        if (x.pending_break && !x.pending_soft) // two breaks in a row: an empty page between
            dx_para(x, {}, {});
        x.pending_break = true;
        x.pending_soft = false;
        return;
    }
    x.block_bold = c.config.value(QStringLiteral("bold")) == QLatin1String("1");
    x.block_italic = c.config.value(QStringLiteral("italic")) == QLatin1String("1");
    if (t == QLatin1String("heading")) {
        dx_heading(x, c);
    } else if (t == QLatin1String("text")) {
        dx_text(x, c);
    } else if (t == QLatin1String("table")) {
        dx_table(x, c);
    } else if (t == QLatin1String("chart")) {
        dx_chart(x, c);
    } else if (t == QLatin1String("sparkline")) {
        dx_sparkline(x, c);
    } else if (t == QLatin1String("image")) {
        dx_image(x, c);
    } else if (t == QLatin1String("stats_block")) {
        dx_stats(x, c);
    } else if (t == QLatin1String("market_data")) {
        dx_market(x, c);
    } else if (t == QLatin1String("callout")) {
        dx_callout(x, c);
    } else if (t == QLatin1String("quote")) {
        dx_start_p(x, dx_styled("Quote"));
        dx_inline(x, dx_chop_newlines(c.content));
        dx_end_p(x);
    } else if (t == QLatin1String("code")) {
        dx_para(x, dx_styled("Code"), dx_chop_newlines(c.content));
    } else if (t == QLatin1String("list")) {
        dx_list(x, c);
    } else if (t == QLatin1String("divider")) {
        dx_para(x, dx_styled("ReportDivider"), {});
    } else if (t == QLatin1String("toc")) {
        dx_toc(x);
    } else if (t == QLatin1String("cover")) {
        dx_cover(x, c);
    }
    if (const QString source = ef::has_provenance(t) ? ef::provenance_text(c) : QString(); !source.isEmpty())
        dx_para(x,
                dx_styled("ReportSource", t == QLatin1String("chart") || t == QLatin1String("image")
                                              ? QStringLiteral("center")
                                              : QString()),
                source);
    x.block_bold = false;
    x.block_italic = false;
}

// ── The other files ─────────────────────────────────────────────────────────

void dx_namespaces(QXmlStreamWriter& w) {
    static const char* const kNs[][2] = {
        {"xmlns:w", "http://schemas.openxmlformats.org/wordprocessingml/2006/main"},
        {"xmlns:r", "http://schemas.openxmlformats.org/officeDocument/2006/relationships"},
        {"xmlns:wp", "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"},
        {"xmlns:a", "http://schemas.openxmlformats.org/drawingml/2006/main"},
        {"xmlns:pic", "http://schemas.openxmlformats.org/drawingml/2006/picture"},
        {"xmlns:v", "urn:schemas-microsoft-com:vml"},
        {"xmlns:o", "urn:schemas-microsoft-com:office:office"},
    };
    for (const auto& ns : kNs)
        w.writeAttribute(QLatin1String(ns[0]), QLatin1String(ns[1]));
}

struct DxStyle {
    const char* id;
    const char* name; ///< Word's own names in lower case, so its built-in styles are the ones changed
    const char* based_on = "Normal";
    DxFont font{};
    double before = 0; ///< px
    double after = 0;
    double left = 0;
    double right = 0;
    int line_percent = 100;
    QString align{};
    QString shade{};
    QString rule_below{};  ///< a line under the paragraph
    double rule_space = 0; ///< pt between the text and that line
    bool keep_next = false;
    int outline_level = 0; ///< 1.. for a heading
    const char* next = nullptr;
    bool band = false; ///< header / footer: tab stops in the middle and at the right
    QString rule_above{};
};

void dx_style(QXmlStreamWriter& w, const DxStyle& s, double content) {
    w.writeStartElement("w:style");
    w.writeAttribute("w:type", "paragraph");
    w.writeAttribute("w:styleId", QLatin1String(s.id));
    dx_val(w, "w:name", QLatin1String(s.name));
    dx_val(w, "w:basedOn", QLatin1String(s.based_on));
    if (s.next)
        dx_val(w, "w:next", QLatin1String(s.next));
    dx_empty(w, "w:qFormat");
    w.writeStartElement("w:pPr");
    if (s.keep_next)
        dx_empty(w, "w:keepNext");
    if (!s.rule_below.isEmpty() || !s.rule_above.isEmpty()) {
        const auto rule = [&](const char* side, const QString& color) {
            if (!color.isEmpty())
                dx_empty(w, side,
                         {{"w:val", QStringLiteral("single")},
                          {"w:sz", QStringLiteral("6")},
                          {"w:space", dx_int(s.rule_space)},
                          {"w:color", color}});
        };
        w.writeStartElement("w:pBdr");
        rule("w:top", s.rule_above);
        rule("w:bottom", s.rule_below);
        w.writeEndElement();
    }
    if (!s.shade.isEmpty())
        dx_shade(w, s.shade);
    if (s.band) {
        w.writeStartElement("w:tabs");
        dx_empty(w, "w:tab", {{"w:val", QStringLiteral("center")}, {"w:pos", dx_int(content / 2)}});
        dx_empty(w, "w:tab", {{"w:val", QStringLiteral("right")}, {"w:pos", dx_int(content)}});
        w.writeEndElement();
    }
    dx_empty(w, "w:spacing",
             {{"w:before", dx_int(s.before * kDxPx)},
              {"w:after", dx_int(s.after * kDxPx)},
              {"w:line", QString::number(240 * s.line_percent / 100)},
              {"w:lineRule", QStringLiteral("auto")}});
    if (s.left > 0 || s.right > 0)
        dx_empty(w, "w:ind", {{"w:left", dx_int(s.left * kDxPx)}, {"w:right", dx_int(s.right * kDxPx)}});
    if (!s.align.isEmpty())
        dx_val(w, "w:jc", s.align);
    if (s.outline_level > 0)
        dx_val(w, "w:outlineLvl", QString::number(s.outline_level - 1));
    w.writeEndElement();
    w.writeStartElement("w:rPr");
    dx_font_props(w, s.font);
    w.writeEndElement();
    w.writeEndElement();
}

/// Header / footer text: 8 pt (scaled, at most 1.5x), as paint_page_furniture draws it.
double dx_band_pt(const DxCtx& x) {
    return 8.0 * std::min(x.scale, 1.5);
}

QByteArray dx_styles_xml(const DxCtx& x) {
    const auto& th = x.doc->theme;
    const QString head = x.heading_ink(), meta = x.meta_ink(), accent = x.accent();
    const bool dark = x.paper().lightness() < 128;
    const QString band_ink = dx_hex(dark ? "#888888" : "#666666"), band_rule = dx_hex(dark ? "#444444" : "#cccccc");
    const QString center = QStringLiteral("center");
    const auto pt = [&x](double v) { return x.pt(v); };
    const auto mm = [](double v) { return v * kDxMm / kDxPx; }; // as px

    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("w:styles");
    w.writeAttribute("xmlns:w", "http://schemas.openxmlformats.org/wordprocessingml/2006/main");
    w.writeStartElement("w:docDefaults");
    w.writeStartElement("w:rPrDefault");
    w.writeStartElement("w:rPr");
    dx_fonts(w, x.font);
    dx_font_props(w, {pt(12), dx_hex(x.ink())});
    w.writeEndElement();
    w.writeEndElement();
    w.writeStartElement("w:pPrDefault");
    w.writeStartElement("w:pPr");
    dx_empty(
        w, "w:spacing",
        {{"w:after", QStringLiteral("0")}, {"w:line", QStringLiteral("240")}, {"w:lineRule", QStringLiteral("auto")}});
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement(); // docDefaults

    w.writeStartElement("w:style");
    w.writeAttribute("w:type", "paragraph");
    w.writeAttribute("w:default", "1");
    w.writeAttribute("w:styleId", "Normal");
    dx_val(w, "w:name", QStringLiteral("Normal"));
    dx_empty(w, "w:qFormat");
    w.writeEndElement();

    QVector<DxStyle> styles;
    const auto add = [&styles](const DxStyle& s) { styles.append(s); };
    add({.id = "BodyText", .name = "Body Text", .font = {}, .before = 2, .after = 8, .line_percent = 140});
    add({.id = "Heading1",
         .name = "heading 1",
         .font = {pt(18), head, true},
         .before = 18,
         .after = 10,
         .rule_below = accent,
         .rule_space = 2,
         .keep_next = true,
         .outline_level = 1,
         .next = "BodyText"});
    add({.id = "Heading2",
         .name = "heading 2",
         .font = {pt(15), head, true},
         .before = 12,
         .after = 6,
         .keep_next = true,
         .outline_level = 2,
         .next = "BodyText"});
    add({.id = "Heading3",
         .name = "heading 3",
         .font = {pt(13), head, true},
         .before = 8,
         .after = 6,
         .keep_next = true,
         .outline_level = 3,
         .next = "BodyText"});
    add({.id = "Title", .name = "Title", .font = {pt(24), head, true}, .after = 2, .next = "Subtitle"});
    add({.id = "Subtitle",
         .name = "Subtitle",
         .font = {pt(10), meta},
         .before = 2,
         .after = 12,
         .rule_below = accent,
         .rule_space = 4,
         .next = "BodyText"});
    add({.id = "Caption",
         .name = "caption",
         .font = {pt(9), meta, false, true},
         .before = 2,
         .after = 6,
         .line_percent = 120});
    add({.id = "ReportSource", .name = "Report Source", .font = {pt(8), meta}, .before = 1, .after = 6});
    add({.id = "ReportNote", .name = "Report Note", .font = {pt(8), meta, false, true}, .before = 2, .after = 6});
    add({.id = "ReportTableTitle",
         .name = "Report Table Title",
         .font = {pt(11), head, true},
         .before = 4,
         .after = 4,
         .keep_next = true});
    add({.id = "ReportBlockTitle",
         .name = "Report Block Title",
         .font = {pt(12), head, true},
         .before = 4,
         .after = 3,
         .keep_next = true});
    add({.id = "TableText", .name = "Table Text", .font = {pt(10)}});
    add({.id = "TableHeading",
         .name = "Table Heading",
         .based_on = "TableText",
         .font = {pt(10), dx_hex(dx_color(th.table_header_fg, "#1a1a1a")), true}});
    add({.id = "Quote",
         .name = "Quote",
         .font = {pt(12), meta, false, true},
         .before = 6,
         .after = 8,
         .left = 24,
         .right = 8,
         .shade = dx_hex(dx_color(th.quote_bg, "#f9f9f9"))});
    add({.id = "Code",
         .name = "Code",
         .font = {pt(10), {}, false, false, false, true},
         .before = 4,
         .after = 8,
         .left = 12,
         .right = 12,
         .shade = dx_hex(dx_color(th.code_bg, "#f5f5f5"))});
    add({.id = "ListParagraph", .name = "List Paragraph", .font = {pt(11)}, .before = 1, .after = 1});
    add({.id = "ReportFigure",
         .name = "Report Figure",
         .font = {},
         .before = 6,
         .after = 2,
         .align = center,
         .keep_next = true});
    add({.id = "ReportDivider",
         .name = "Report Divider",
         .font = {4},
         .before = 4,
         .after = 6,
         .rule_below = x.divider()});
    add({.id = "TOCHeading",
         .name = "TOC Heading",
         .font = {pt(14), head, true},
         .before = 6,
         .after = 4,
         .keep_next = true});
    add({.id = "TOC1", .name = "toc 1", .font = {pt(11)}, .before = 1, .after = 1, .left = 12});
    add({.id = "TOC2", .name = "toc 2", .font = {pt(11)}, .before = 1, .after = 1, .left = 28});
    add({.id = "TOC3", .name = "toc 3", .font = {pt(11)}, .before = 1, .after = 1, .left = 44});
    add({.id = "ReportCoverLogo", .name = "Report Cover Logo", .font = {}, .before = mm(20), .align = center});
    add({.id = "ReportCoverTitle",
         .name = "Report Cover Title",
         .font = {pt(26), head, true},
         .before = mm(50),
         .after = mm(4),
         .align = center});
    add({.id = "ReportCoverSubtitle",
         .name = "Report Cover Subtitle",
         .font = {pt(14)},
         .after = mm(10),
         .align = center});
    add({.id = "ReportCoverByline",
         .name = "Report Cover Byline",
         .font = {pt(11), meta},
         .after = mm(2),
         .align = center});
    add({.id = "ReportCoverDisclaimer",
         .name = "Report Cover Disclaimer",
         .font = {pt(8), meta, false, true},
         .before = mm(30),
         .align = center});
    add({.id = "Header",
         .name = "header",
         .font = {dx_band_pt(x), band_ink},
         .rule_below = band_rule,
         .rule_space = 2,
         .band = true});
    add({.id = "Footer",
         .name = "footer",
         .font = {dx_band_pt(x), band_ink},
         .rule_space = 2,
         .band = true,
         .rule_above = band_rule});
    add({.id = "ReportConfidentiality",
         .name = "Report Confidentiality",
         .font = {dx_band_pt(x) * 0.9, band_ink, false, true},
         .before = 2,
         .align = center});
    for (const DxStyle& s : std::as_const(styles))
        dx_style(w, s, x.content);

    w.writeStartElement("w:style");
    w.writeAttribute("w:type", "character");
    w.writeAttribute("w:styleId", "Hyperlink");
    dx_val(w, "w:name", QStringLiteral("Hyperlink"));
    w.writeStartElement("w:rPr");
    dx_val(w, "w:color", accent);
    dx_val(w, "w:u", QStringLiteral("single"));
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QByteArray dx_numbering_xml(const DxCtx& x) {
    static const char* const kBullets[] = {"•", "◦", "▪"};
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("w:numbering");
    w.writeAttribute("xmlns:w", "http://schemas.openxmlformats.org/wordprocessingml/2006/main");
    for (int kind = 0; kind < 2; ++kind) { // 0: bullets, 1: numbers
        w.writeStartElement("w:abstractNum");
        w.writeAttribute("w:abstractNumId", QString::number(kind));
        dx_val(w, "w:multiLevelType", QStringLiteral("hybridMultilevel"));
        for (int level = 0; level < 9; ++level) {
            w.writeStartElement("w:lvl");
            w.writeAttribute("w:ilvl", QString::number(level));
            dx_val(w, "w:start", QStringLiteral("1"));
            dx_val(w, "w:numFmt", kind == 0 ? QStringLiteral("bullet") : QStringLiteral("decimal"));
            dx_val(w, "w:lvlText",
                   kind == 0 ? QString::fromUtf8(kBullets[level % 3]) : QStringLiteral("%%1.").arg(level + 1));
            dx_val(w, "w:lvlJc", QStringLiteral("left"));
            w.writeStartElement("w:pPr");
            dx_empty(w, "w:ind", {{"w:left", dx_int(6.0 * kDxMm * (level + 1))}, {"w:hanging", dx_int(4.5 * kDxMm)}});
            w.writeEndElement();
            w.writeEndElement();
        }
        w.writeEndElement();
    }
    w.writeStartElement("w:num");
    w.writeAttribute("w:numId", QString::number(kDxBulletList));
    dx_val(w, "w:abstractNumId", QStringLiteral("0"));
    w.writeEndElement();
    for (int i = 0; i < x.numbered.size(); ++i) {
        w.writeStartElement("w:num");
        w.writeAttribute("w:numId", QString::number(kDxBulletList + 1 + i));
        dx_val(w, "w:abstractNumId", QStringLiteral("1"));
        w.writeStartElement("w:lvlOverride");
        w.writeAttribute("w:ilvl", QString::number(x.numbered.at(i).level));
        dx_val(w, "w:startOverride", QString::number(x.numbered.at(i).start));
        w.writeEndElement();
        w.writeEndElement();
    }
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

/// One header / footer slot: the tokens replaced, {page} and {total} as fields Word counts.
void dx_band_text(DxCtx& x, QString text) {
    const ReportMetadata& m = x.doc->metadata;
    text = vars::expand(text, x.vars); // first: "{{title}}" also contains "{title}"
    text.replace(QStringLiteral("{title}"), x.vars.value(QStringLiteral("title"), m.title));
    text.replace(QStringLiteral("{date}"), m.date);
    text.replace(QStringLiteral("{author}"), x.vars.value(QStringLiteral("author"), m.author));
    text.replace(QStringLiteral("{company}"), x.vars.value(QStringLiteral("company"), m.company));
    static const QRegularExpression field_re(QStringLiteral("\\{(page|total)\\}"));
    qsizetype last = 0;
    auto it = field_re.globalMatch(text);
    while (it.hasNext()) {
        const auto found = it.next();
        dx_run(x, text.mid(last, found.capturedStart() - last));
        x.w->writeStartElement("w:fldSimple");
        x.w->writeAttribute("w:instr", found.captured(1) == QLatin1String("page") ? " PAGE " : " NUMPAGES ");
        dx_run(x, QStringLiteral("1"));
        x.w->writeEndElement();
        last = found.capturedEnd();
    }
    dx_run(x, text.mid(last));
}

/// The diagonal text across the page, drawn the way Word stores its own watermarks (VML word art in
/// the header).
void dx_watermark(DxCtx& x, const QString& text, int number) {
    const QSizeF page = report::page_size_mm(x.doc->metadata);
    // As large as paint_page_furniture makes it: the letters together are about 0.37 of the diagonal
    // (a bold letter is about 0.6 as wide as the size of the type).
    const double diagonal = std::hypot(page.width(), page.height()) / 25.4 * 72.0; // pt
    const double letters = static_cast<double>(std::max<qsizetype>(4, text.size()));
    const double size = std::clamp(diagonal * 0.62 / letters, 18.0, 120.0);
    const double width = size * 0.6 * static_cast<double>(text.size());
    const double angle = std::atan2(page.height(), page.width()) * 180.0 / 3.14159265358979323846;
    const QString color =
        QLatin1Char('#') + dx_hex(dx_blend(x.paper(), x.ink(), x.paper().lightness() < 128 ? 0.10 : 0.08));
    QXmlStreamWriter& w = *x.w;
    w.writeStartElement("w:r");
    w.writeStartElement("w:pict");
    w.writeStartElement("v:shapetype");
    w.writeAttribute("id", "_x0000_t136");
    w.writeAttribute("coordsize", "21600,21600");
    w.writeAttribute("o:spt", "136");
    w.writeAttribute("adj", "10800");
    w.writeAttribute("path", "m@7,l@8,m@5,21600l@6,21600e");
    w.writeStartElement("v:formulas");
    for (const char* f : {"sum #0 0 10800", "prod #0 2 1", "sum 21600 0 @1", "sum 0 0 @2", "sum 21600 0 @3",
                          "if @0 @3 0", "if @0 21600 @1", "if @0 0 @2", "if @0 @4 21600", "mid @5 @6", "mid @8 @5",
                          "mid @7 @8", "mid @6 @7", "sum @6 0 @5"})
        dx_empty(w, "v:f", {{"eqn", QLatin1String(f)}});
    w.writeEndElement();
    dx_empty(w, "v:path",
             {{"textpathok", QStringLiteral("t")},
              {"o:connecttype", QStringLiteral("custom")},
              {"o:connectlocs", QStringLiteral("@9,0;@10,10800;@11,21600;@12,10800")},
              {"o:connectangles", QStringLiteral("270,180,90,0")}});
    dx_empty(w, "v:textpath", {{"on", QStringLiteral("t")}, {"fitshape", QStringLiteral("t")}});
    w.writeEndElement(); // shapetype
    w.writeStartElement("v:shape");
    w.writeAttribute("id",
                     QStringLiteral("PowerPlusWaterMarkObject%1").arg(number)); // the name by which Word can remove it
    w.writeAttribute("type", "#_x0000_t136");
    w.writeAttribute("alt", dx_clean(text));
    w.writeAttribute("style",
                     QStringLiteral("position:absolute;margin-left:0;margin-top:0;width:%1pt;height:%2pt;rotation:%3;"
                                    "z-index:-251658752;mso-position-horizontal:center;"
                                    "mso-position-horizontal-relative:page;mso-position-vertical:center;"
                                    "mso-position-vertical-relative:page")
                         .arg(dx_int(width), dx_int(size), dx_int(360.0 - angle)));
    w.writeAttribute("o:allowincell", "f");
    w.writeAttribute("fillcolor", color);
    w.writeAttribute("stroked", "f");
    dx_empty(w, "v:textpath",
             {{"style", QStringLiteral("font-family:\"%1\";font-size:1pt;font-weight:bold")
                            .arg(QString(x.font).remove(QLatin1Char('"')))},
              {"string", text}});
    w.writeEndElement();
    w.writeEndElement(); // pict
    w.writeEndElement();
}

/// What stands at the top and the foot of the pages.
struct DxBands {
    QString header[3];
    QString footer[3];
    QString watermark;
    QString confidential;
    bool cover = false; ///< the first page is a cover: marks only, no running text

    bool has(const QString (&slots_of)[3]) const {
        return !slots_of[0].isEmpty() || !slots_of[1].isEmpty() || !slots_of[2].isEmpty();
    }
};

DxBands dx_bands(const DxCtx& x, bool cover) {
    const ReportMetadata& m = x.doc->metadata;
    DxBands b{{m.header_left, m.header_center, m.header_right},
              {m.footer_left, m.footer_center, m.footer_right},
              vars::expand(m.watermark, x.vars).trimmed(),
              vars::expand(m.confidentiality, x.vars).trimmed(),
              cover};
    if (m.show_page_numbers && !b.has(b.footer))
        b.footer[1] = QStringLiteral("{page} / {total}");
    return b;
}

QByteArray dx_band_xml(DxCtx x, const DxBands& b, bool header, bool cover_page) {
    QByteArray out;
    QXmlStreamWriter w(&out);
    x.w = &w;
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement(header ? "w:hdr" : "w:ftr");
    dx_namespaces(w);
    const auto& text = header ? b.header : b.footer;
    const bool running = !cover_page && b.has(text);
    if (header || running || b.confidential.isEmpty()) { // a part needs one paragraph at least
        dx_start_p(x, dx_styled(running ? (header ? "Header" : "Footer") : "Normal"));
        if (running) {
            const auto tab = [&w] {
                w.writeStartElement("w:r");
                dx_empty(w, "w:tab");
                w.writeEndElement();
            };
            dx_band_text(x, text[0]);
            if (!text[1].isEmpty() || !text[2].isEmpty())
                tab();
            dx_band_text(x, text[1]);
            if (!text[2].isEmpty())
                tab();
            dx_band_text(x, text[2]);
        }
        if (header && !b.watermark.isEmpty())
            dx_watermark(x, b.watermark, cover_page ? 1 : 2);
        dx_end_p(x);
    }
    if (!header && !b.confidential.isEmpty())
        dx_para(x, dx_styled("ReportConfidentiality"), b.confidential);
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QByteArray dx_settings_xml(const DxCtx& x) {
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("w:settings");
    w.writeAttribute("xmlns:w", "http://schemas.openxmlformats.org/wordprocessingml/2006/main");
    if (x.paper() != QColor(Qt::white))
        dx_empty(w, "w:displayBackgroundShape");
    dx_empty(w, "w:defaultTabStop", {{"w:val", QStringLiteral("720")}});
    w.writeStartElement("w:compat"); // a document of today, not one in "compatibility mode"
    dx_empty(w, "w:compatSetting",
             {{"w:name", QStringLiteral("compatibilityMode")},
              {"w:uri", QStringLiteral("http://schemas.microsoft.com/office/word")},
              {"w:val", QStringLiteral("15")}});
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

struct DxPart {
    QString path; ///< in the package
    QString type; ///< content type
    QString rel;  ///< relationship id in the main document, empty = none
    QString rel_type;
    QByteArray bytes;
};

QByteArray dx_document_xml(const DxCtx& x, const QByteArray& body, const QVector<DxPart>& bands, const DxBands& b) {
    const ReportMetadata& m = x.doc->metadata;
    QByteArray section;
    {
        // The running text stands inside the margins of the report, as on the page: Word measures the
        // body from the paper's edge and the bands from there too.
        const double band = kDxBandMm * kDxMm;
        const double top = m.margin_top_mm * kDxMm, bottom = m.margin_bottom_mm * kDxMm;
        const bool header = b.has(b.header), footer = b.has(b.footer);
        const QSizeF page = report::page_size_mm(m);
        QXmlStreamWriter w(&section);
        w.writeStartElement("w:sectPr"); // children in the schema's order
        for (const DxPart& p : bands)
            dx_empty(w, p.path.contains(QLatin1String("header")) ? "w:headerReference" : "w:footerReference",
                     {{"w:type",
                       p.path.contains(QLatin1String("_first")) ? QStringLiteral("first") : QStringLiteral("default")},
                      {"r:id", p.rel}});
        dx_empty(w, "w:pgSz",
                 {{"w:w", dx_int(page.width() * kDxMm)},
                  {"w:h", dx_int(page.height() * kDxMm)},
                  {"w:orient", m.landscape ? QStringLiteral("landscape") : QStringLiteral("portrait")}});
        dx_empty(w, "w:pgMar",
                 {{"w:top", dx_int(top + (header ? band : 0))},
                  {"w:right", dx_int(m.margin_right_mm * kDxMm)},
                  {"w:bottom", dx_int(bottom + (footer ? band : 0))},
                  {"w:left", dx_int(m.margin_left_mm * kDxMm)},
                  {"w:header", dx_int(header ? top : 0)},
                  {"w:footer", dx_int(b.confidential.isEmpty() ? bottom : std::max(2.0 * kDxMm, bottom - 6.0 * kDxMm))},
                  {"w:gutter", QStringLiteral("0")}});
        if (b.cover)
            dx_empty(w, "w:titlePg");
        w.writeEndElement();
        w.writeEndDocument();
    }
    QByteArray head;
    {
        QXmlStreamWriter w(&head);
        w.writeStartDocument(QStringLiteral("1.0"), true);
        w.writeStartElement("w:document");
        dx_namespaces(w);
        if (x.paper() != QColor(Qt::white))
            dx_empty(w, "w:background", {{"w:color", dx_hex(x.paper())}});
        w.writeStartElement("w:body");
        w.writeCharacters(QString()); // closes the start tag, so that the written body can follow
        w.writeEndElement();
        w.writeEndElement();
        w.writeEndDocument();
    }
    const QByteArray close = "</w:body>";
    head.insert(head.indexOf(close), body + section);
    return head;
}

QByteArray dx_relationships_xml(const QVector<std::pair<QString, QPair<QString, QString>>>& of,
                                const QVector<DxLink>& links) {
    static const QString kBase = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships/");
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("Relationships");
    w.writeAttribute("xmlns", "http://schemas.openxmlformats.org/package/2006/relationships");
    for (const auto& [id, what] : of)
        dx_empty(w, "Relationship",
                 {{"Id", id},
                  {"Type", what.first.startsWith(QLatin1String("http")) ? what.first : kBase + what.first},
                  {"Target", what.second}});
    for (const DxLink& l : links)
        dx_empty(w, "Relationship",
                 {{"Id", l.rel},
                  {"Type", kBase + QStringLiteral("hyperlink")},
                  {"Target", l.url},
                  {"TargetMode", QStringLiteral("External")}});
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QByteArray dx_core_xml(const DxCtx& x, const QDateTime& created) {
    const ReportMetadata& m = x.doc->metadata;
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("cp:coreProperties");
    w.writeAttribute("xmlns:cp", "http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
    w.writeAttribute("xmlns:dc", "http://purl.org/dc/elements/1.1/");
    w.writeAttribute("xmlns:dcterms", "http://purl.org/dc/terms/");
    w.writeAttribute("xmlns:xsi", "http://www.w3.org/2001/XMLSchema-instance");
    w.writeTextElement("dc:title", dx_clean(vars::expand(m.title, x.vars)));
    if (!m.author.trimmed().isEmpty())
        w.writeTextElement("dc:creator", dx_clean(vars::expand(m.author.trimmed(), x.vars)));
    for (const char* when : {"dcterms:created", "dcterms:modified"}) {
        w.writeStartElement(QLatin1String(when));
        w.writeAttribute("xsi:type", "dcterms:W3CDTF");
        w.writeCharacters(created.toUTC().toString(Qt::ISODate));
        w.writeEndElement();
    }
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QByteArray dx_app_xml(const QString& generator) {
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("Properties");
    w.writeAttribute("xmlns", "http://schemas.openxmlformats.org/officeDocument/2006/extended-properties");
    w.writeTextElement("Application", dx_clean(generator));
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QByteArray dx_content_types_xml(const QVector<DxPart>& parts) {
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.writeStartDocument(QStringLiteral("1.0"), true);
    w.writeStartElement("Types");
    w.writeAttribute("xmlns", "http://schemas.openxmlformats.org/package/2006/content-types");
    static const char* const kDefaults[][2] = {{"rels", "application/vnd.openxmlformats-package.relationships+xml"},
                                               {"xml", "application/xml"},
                                               {"png", "image/png"},
                                               {"jpg", "image/jpeg"},
                                               {"gif", "image/gif"}};
    for (const auto& d : kDefaults)
        dx_empty(w, "Default", {{"Extension", QLatin1String(d[0])}, {"ContentType", QLatin1String(d[1])}});
    for (const DxPart& p : parts)
        dx_empty(w, "Override", {{"PartName", QLatin1Char('/') + p.path}, {"ContentType", p.type}});
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

} // namespace

QVector<QPair<QString, QByteArray>> parts(const ReportDocument& doc, const ef::ExportAssets& assets, const Options& opt,
                                          const std::function<bool()>& cancelled, QString* error) {
    const auto fail = [error](const char* why) {
        if (error)
            *error = QLatin1String(why);
        return QVector<QPair<QString, QByteArray>>();
    };
    if (error)
        error->clear();
    const ReportMetadata& m = doc.metadata;

    // What prints: blocks with content (numbers and the table of contents count only those).
    ReportDocument printed = doc;
    printed.components.clear();
    for (const ReportComponent& c : doc.components)
        if (!ef::is_unfilled(c, assets))
            printed.components.append(c);

    DxCtx x;
    x.doc = &doc;
    x.assets = &assets;
    x.vars = vars::context(m);
    x.headings = outline::headings(printed);
    for (int i = 0; i < x.headings.size(); ++i)
        x.heading_index.insert(x.headings[i].id, i);
    x.scale = std::clamp(m.font_size, 6, 72) / 12.0;
    x.content = std::max(20.0, report::page_size_mm(m).width() - m.margin_left_mm - m.margin_right_mm) * kDxMm;
    x.font = m.font_family.trimmed().isEmpty() ? QStringLiteral("Arial") : m.font_family.trimmed();
    const bool cover = !printed.components.isEmpty() && printed.components.first().type == QLatin1String("cover");

    QByteArray body;
    {
        QXmlStreamWriter w(&body);
        x.w = &w;
        if (!cover)
            dx_doc_header(x);
        for (const ReportComponent& raw : std::as_const(printed.components)) {
            if (cancelled && cancelled())
                return fail("cancelled");
            dx_block(x, vars::expanded_component(raw, x.vars));
        }
        x.pending_break = false; // a page break as the last block prints nothing
        if (x.after_table)
            dx_spacer(x);
        w.writeEndDocument();
        if (w.hasError())
            return fail("could not write the document text");
        x.w = nullptr;
    }
    if (cancelled && cancelled())
        return fail("cancelled");

    const QString word = QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.");
    const DxBands b = dx_bands(x, cover);
    QVector<DxPart> files{{QStringLiteral("word/styles.xml"), word + QStringLiteral("styles+xml"),
                           QStringLiteral("rIdStyles"), QStringLiteral("styles"), dx_styles_xml(x)},
                          {QStringLiteral("word/numbering.xml"), word + QStringLiteral("numbering+xml"),
                           QStringLiteral("rIdNumbering"), QStringLiteral("numbering"), dx_numbering_xml(x)},
                          {QStringLiteral("word/settings.xml"), word + QStringLiteral("settings+xml"),
                           QStringLiteral("rIdSettings"), QStringLiteral("settings"), dx_settings_xml(x)}};
    QVector<DxPart> bands;
    for (const bool header : {true, false}) {
        if (header ? !b.has(b.header) && b.watermark.isEmpty() : !b.has(b.footer) && b.confidential.isEmpty())
            continue;
        const QString kind = header ? QStringLiteral("header") : QStringLiteral("footer");
        bands.append({QStringLiteral("word/%1.xml").arg(kind), word + kind + QStringLiteral("+xml"),
                      QStringLiteral("rId_%1").arg(kind), kind, dx_band_xml(x, b, header, false)});
        if (cover)
            bands.append({QStringLiteral("word/%1_first.xml").arg(kind), word + kind + QStringLiteral("+xml"),
                          QStringLiteral("rId_%1_first").arg(kind), kind, dx_band_xml(x, b, header, true)});
    }
    files += bands;

    QVector<std::pair<QString, QPair<QString, QString>>> rels;
    for (const DxPart& p : std::as_const(files))
        rels.append({p.rel, {p.rel_type, p.path.mid(5)}}); // targets are relative to word/
    for (const DxPicture& p : std::as_const(x.pictures))
        rels.append({p.rel, {QStringLiteral("image"), p.path}});
    files.append({QStringLiteral("word/document.xml"),
                  word + QStringLiteral("document.main+xml"),
                  {},
                  {},
                  dx_document_xml(x, body, bands, b)});
    files.append({QStringLiteral("docProps/core.xml"),
                  QStringLiteral("application/vnd.openxmlformats-package.core-properties+xml"),
                  {},
                  {},
                  dx_core_xml(x, opt.created.isValid() ? opt.created : QDateTime::currentDateTime())});
    files.append({QStringLiteral("docProps/app.xml"),
                  QStringLiteral("application/vnd.openxmlformats-officedocument.extended-properties+xml"),
                  {},
                  {},
                  dx_app_xml(opt.generator)});

    QVector<QPair<QString, QByteArray>> out;
    out.append({QStringLiteral("[Content_Types].xml"), dx_content_types_xml(files)});
    out.append(
        {QStringLiteral("_rels/.rels"),
         dx_relationships_xml(
             {{QStringLiteral("rId1"), {QStringLiteral("officeDocument"), QStringLiteral("word/document.xml")}},
              {QStringLiteral("rId2"),
               {QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties"),
                QStringLiteral("docProps/core.xml")}},
              {QStringLiteral("rId3"), {QStringLiteral("extended-properties"), QStringLiteral("docProps/app.xml")}}},
             {})});
    out.append({QStringLiteral("word/_rels/document.xml.rels"), dx_relationships_xml(rels, x.links)});
    for (const DxPart& p : std::as_const(files))
        out.append({p.path, p.bytes});
    for (const DxPicture& p : std::as_const(x.pictures))
        out.append({QStringLiteral("word/") + p.path, p.bytes});
    return out;
}

QByteArray write(const ReportDocument& doc, const ef::ExportAssets& assets, const Options& opt,
                 const std::function<bool()>& cancelled, QString* error) {
    const auto files = parts(doc, assets, opt, cancelled, error);
    if (files.isEmpty())
        return {};
    report::zip::ZipWriter archive;
    for (const auto& [path, bytes] : files) {
        if (path.startsWith(QLatin1String("word/media/")))
            archive.add_stored(path, bytes); // compressed already
        else
            archive.add_deflated(path, bytes);
    }
    const QByteArray out = archive.finish();
    if (out.isEmpty() && error)
        *error = QStringLiteral("the document is too large");
    return out;
}

} // namespace fincept::services::report_docx
