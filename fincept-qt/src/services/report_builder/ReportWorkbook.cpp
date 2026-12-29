// src/services/report_builder/ReportWorkbook.cpp — sheets(): the report as cells.
#include "services/report_builder/ReportWorkbook.h"

#include "core/report/ReportChartSpec.h"
#include "core/report/ReportTableCodec.h"
#include "core/report/ReportTableFormat.h"
#include "core/report/ReportVariables.h"
#include "services/report_builder/SheetNames.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QLocale>
#include <QMap>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextList>

#include <algorithm>
#include <cmath>

namespace fincept::services::report_workbook {

namespace {

namespace ef = ::fincept::report::exportfmt;
namespace tf = ::fincept::report::tablefmt;
namespace vars = ::fincept::report::vars;
namespace outline = ::fincept::report::outline;
namespace chart = ::fincept::report::chart;
using ::fincept::report::ReportComponent;
using ::fincept::report::ReportDocument;
using ::fincept::report::ReportMetadata;

constexpr int kWbMaxRows = 100000;
constexpr int kWbMaxColumns = 500;

QString wb_tr(const char* text) {
    return QCoreApplication::translate("ReportWorkbook", text);
}

/// Excel counts days from 30 December 1899.
double wb_day(const QDate& d) {
    return static_cast<double>(QDate(1899, 12, 30).daysTo(d));
}

Cell wb_text(const QString& text, Look look = Look::Plain) {
    Cell c;
    c.text = text;
    c.look = look;
    return c;
}

/// A text that has to stand between quotes in a number format.
QString wb_quoted(QString s) {
    s.remove(QLatin1Char('"'));
    return s.isEmpty() ? QString() : QLatin1Char('"') + s + QLatin1Char('"');
}

/// A date a table prints ("17 Nov 2026", "2026-11-17") as one Excel can count with.
bool wb_date_cell(const QString& text, Cell* out) {
    const QString t = text.trimmed();
    QDate d = QDate::fromString(t, Qt::ISODate);
    if (!d.isValid() || t.size() != 10)
        d = QLocale::c().toDate(t, QStringLiteral("d MMM yyyy"));
    if (!d.isValid() || d.year() < 1901)
        return false;
    out->number = wb_day(d);
    out->format = QStringLiteral("d mmm yyyy");
    return true;
}

/// The paragraphs of a Markdown text without its marks; list items with their bullet or number.
QStringList wb_paragraphs(const QString& markdown) {
    QTextDocument md;
    md.setMarkdown(markdown);
    QStringList out;
    for (QTextBlock b = md.begin(); b.isValid(); b = b.next()) {
        const QString text = b.text().trimmed();
        if (text.isEmpty())
            continue;
        const QTextList* list = b.textList();
        const bool bullet = list && list->format().style() > QTextListFormat::ListDecimal; // disc, circle, square
        out << (bullet ? QStringLiteral("• ")
                : list ? list->itemText(b).trimmed() + QLatin1Char(' ')
                       : QString()) +
                   text;
    }
    return out;
}

class WbBuilder {
  public:
    WbBuilder(const ReportDocument& doc, const ef::ExportAssets& assets)
        : doc_(doc), assets_(assets), vars_(vars::context(doc.metadata)) {
        const ReportMetadata& m = doc.metadata;
        for (const QString& mark :
             {vars::expand(m.watermark, vars_).trimmed(), vars::expand(m.confidentiality, vars_).trimmed()})
            if (!mark.isEmpty())
                marks_ << mark;
        ReportDocument printed = doc;
        printed.components.clear();
        for (const ReportComponent& c : doc.components)
            if (prints(c))
                printed.components.append(c);
        components_ = printed.components;
        for (const auto& h : outline::headings(printed))
            headings_.insert(h.id, outline::heading_label(h));

        Sheet first;
        first.name = sheet_name(wb_tr("Report"), {}, QStringLiteral("Report"));
        first.widths = {70, 20, 20, 20};
        sheets_.append(first);
        say(vars::expand(m.title, vars_), Look::Title);
        QStringList by;
        for (const QString& s : {m.author, m.company, m.date})
            if (!s.trimmed().isEmpty())
                by << vars::expand(s, vars_);
        if (!by.isEmpty())
            say(by.join(QStringLiteral("  ·  ")), Look::Note);
        for (const QString& mark : std::as_const(marks_))
            say(mark, Look::Mark);
    }

    const QVector<ReportComponent>& components() const { return components_; }
    QVector<Sheet> take() { return std::move(sheets_); }

    void add(const ReportComponent& raw) {
        const ReportComponent c = vars::expanded_component(raw, vars_);
        const QString& t = c.type;
        if (t == QLatin1String("page_break") || t == QLatin1String("toc"))
            return; // a workbook has neither pages nor page numbers
        gap();
        if (t == QLatin1String("heading"))
            say(headings_.value(c.id, c.content), Look::Heading);
        else if (t == QLatin1String("text"))
            texts(c.content, ef::text_is_markdown(c));
        else if (t == QLatin1String("list"))
            texts(QStringLiteral("- ") +
                      c.content.split(QLatin1Char('\n'), Qt::SkipEmptyParts).join(QStringLiteral("\n- ")),
                  true);
        else if (t == QLatin1String("quote") || t == QLatin1String("callout"))
            boxed(c);
        else if (t == QLatin1String("code"))
            texts(c.content, false);
        else if (t == QLatin1String("stats_block"))
            figures(cfg(c, "title", wb_tr("Key Statistics")), c.config.value(QStringLiteral("data")));
        else if (t == QLatin1String("market_data"))
            market(c);
        else if (t == QLatin1String("table"))
            table(c);
        else if (t == QLatin1String("chart"))
            chart_numbers(c);
        else if (t == QLatin1String("sparkline"))
            sparkline(c);
        else if (t == QLatin1String("image"))
            say(wb_tr("Picture: %1 (in the PDF and Word exports)").arg(cfg(c, "caption", wb_tr("without a caption"))),
                Look::Note);
        else if (t == QLatin1String("cover"))
            cover(c);
        if (ef::has_provenance(t))
            say(ef::provenance_text(c), Look::Note);
    }

  private:
    static QString cfg(const ReportComponent& c, const char* key, const QString& fallback = {}) {
        const QString v = c.config.value(QLatin1String(key)).trimmed();
        return v.isEmpty() ? fallback : v;
    }

    /// As on the page, but a chart prints whenever it has numbers, with or without its picture.
    bool prints(const ReportComponent& c) const {
        return c.type == QLatin1String("chart") ? !chart::from_config(c.config).empty() : !ef::is_unfilled(c, assets_);
    }

    /// One line on the first sheet; an empty text adds none.
    void say(const QString& text, Look look = Look::Plain) {
        if (!text.trimmed().isEmpty())
            sheets_.first().rows.append(QVector<Cell>{wb_text(text, look)});
    }
    void gap() {
        auto& rows = sheets_.first().rows;
        if (!rows.isEmpty() && !rows.last().isEmpty())
            rows.append(QVector<Cell>());
    }
    void cover(const ReportComponent& c) {
        if (const QString title = cfg(c, "title"); title != vars::expand(doc_.metadata.title, vars_))
            say(title, Look::Heading);
        for (const char* key : {"subtitle", "byline", "date", "disclaimer"})
            say(cfg(c, key), Look::Note);
    }
    void texts(const QString& body, bool markdown) {
        const QStringList lines = markdown ? wb_paragraphs(body) : body.split(QLatin1Char('\n'));
        for (const QString& line : lines)
            say(line);
    }
    void boxed(const ReportComponent& c) {
        if (const QString heading = cfg(c, "heading"); !heading.isEmpty())
            sheets_.first().rows.append(QVector<Cell>{strong(heading)});
        texts(c.content, true);
    }
    static Cell strong(const QString& text) {
        Cell c = wb_text(text);
        c.strong = true;
        return c;
    }

    void figure(const QString& label, const QString& value) {
        Cell v = number_cell(value, tf::parse_number(value));
        v.align = QStringLiteral("right");
        sheets_.first().rows.append(QVector<Cell>{wb_text(label), v});
    }
    void figures(const QString& title, const QString& lines) {
        sheets_.first().rows.append(QVector<Cell>{strong(title)});
        for (const QString& line : lines.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const int colon = static_cast<int>(line.indexOf(QLatin1Char(':')));
            if (colon < 0)
                say(line);
            else
                figure(line.left(colon).trimmed(), line.mid(colon + 1).trimmed());
        }
    }
    void market(const ReportComponent& c) {
        const QString symbol = cfg(c, "symbol"), name = cfg(c, "name"), currency = cfg(c, "currency");
        sheets_.first().rows.append(QVector<Cell>{
            strong(name.isEmpty() || name == symbol ? symbol : QStringLiteral("%1 (%2)").arg(name, symbol))});
        figure(currency.isEmpty() ? wb_tr("Price") : wb_tr("Price in %1").arg(currency), cfg(c, "price"));
        QString change = cfg(c, "change_pct");
        if (!change.isEmpty())
            figure(wb_tr("Change"), change.endsWith(QLatin1Char('%')) ? change : change + QLatin1Char('%'));
        const QPair<const char*, QString> rest[] = {
            {"high", wb_tr("High")}, {"low", wb_tr("Low")}, {"volume", wb_tr("Volume")}};
        for (const auto& [key, label] : rest)
            if (const QString v = cfg(c, key); !v.isEmpty())
                figure(label, v);
    }

    /// A sheet of its own with its title, notes and the marks on top.
    Sheet start_sheet(const QString& title, const QStringList& notes) const {
        QStringList taken;
        for (const Sheet& s : sheets_)
            taken << s.name;
        Sheet s;
        s.name = sheet_name(title, taken, QStringLiteral("Sheet"));
        s.rows.append(QVector<Cell>{wb_text(title, Look::Title)});
        for (const QString& n : notes)
            if (!n.isEmpty())
                s.rows.append(QVector<Cell>{wb_text(n, Look::Note)});
        for (const QString& mark : marks_)
            s.rows.append(QVector<Cell>{wb_text(mark, Look::Mark)});
        s.rows.append(QVector<Cell>());
        return s;
    }

    void table(const ReportComponent& c) {
        const QString title = cfg(c, "title", wb_tr("Table"));
        const auto grid = report::table::parse(c.config.value(QStringLiteral("csv")));
        // Printed with '.' and ',' whatever the terminal shows: only the numbers and their formats are taken.
        const tf::FormattedTable t =
            grid.isEmpty()
                ? ef::printed_table(c, assets_, QStringLiteral("#ffffff")).table
                : tf::format_table(grid, tf::style_from_text(c.config.value(QLatin1String(tf::kStyleKey))),
                                   tf::columns_from_text(c.config.value(QLatin1String(tf::kColFmtKey))),
                                   tf::default_style(), QStringLiteral("#ffffff"), kWbMaxRows, kWbMaxColumns);
        Sheet s = start_sheet(title, {cfg(c, "note"), ef::provenance_text(c)});
        QVector<double> widths(t.columns, 8.0);
        for (int r = 0; r < t.rows.size(); ++r) {
            QVector<Cell> row;
            for (int col = 0; col < t.rows[r].size(); ++col) {
                const tf::Cell& from = t.rows[r][col];
                Cell cell = r < t.header_rows ? wb_text(from.text, Look::Header) : number_cell(from.text, from.value);
                if (r >= t.header_rows && !std::isfinite(cell.number))
                    wb_date_cell(from.text, &cell);
                cell.align = from.align;
                cell.fill = from.background;
                cell.strong = from.total || r == t.totals_row;
                row.append(cell);
                if (col < widths.size())
                    widths[col] = std::clamp(static_cast<double>(from.text.size()) + 2.0, widths[col], 60.0);
            }
            s.rows.append(row);
        }
        s.widths = widths;
        say(wb_tr("Table: %1 (sheet \"%2\")").arg(title, s.name), Look::Note);
        sheets_.append(s);
    }

    void chart_numbers(const ReportComponent& c) {
        const chart::ChartSpec spec = chart::from_config(c.config);
        const QString title = cfg(c, "title", wb_tr("Chart"));
        const bool sample = c.config.value(QStringLiteral("sample")) == QLatin1String("1");
        QString how;
        if (spec.transform == QLatin1String("rebased"))
            how = wb_tr("The first value of every series is 100.");
        else if (spec.transform == QLatin1String("pct"))
            how = wb_tr("Change in percent from the first value of every series.");
        Sheet s = start_sheet(title, {cfg(c, "caption"), how, ef::provenance_text(c)});
        if (sample) // template placeholder numbers must never pass for real data
            s.rows.insert(
                1, QVector<Cell>{wb_text(wb_tr("SAMPLE DATA: placeholder values from the template"), Look::Mark)});

        const auto header = [](const QString& text, bool first) {
            Cell h = wb_text(text, Look::Header);
            h.align = first ? QStringLiteral("left") : QStringLiteral("right");
            return h;
        };
        const auto value = [](double v) {
            Cell cell;
            cell.number = v; // NaN = an empty cell: a gap
            return cell;
        };
        const int points = spec.point_count();
        const bool dated = spec.dates_ms.size() == points && points > 0;
        bool with_time = false;
        for (const qint64 ms : spec.dates_ms)
            with_time = with_time || QDateTime::fromMSecsSinceEpoch(ms).time() != QTime(0, 0);

        QVector<Cell> heads;
        const bool scatter = spec.kind == chart::Kind::Scatter;
        if (!scatter)
            heads << header(dated ? wb_tr("Date") : spec.labels.isEmpty() ? wb_tr("No.") : wb_tr("Label"), true);
        if (spec.kind == chart::Kind::Candle) {
            heads << header(wb_tr("Open"), false) << header(wb_tr("High"), false) << header(wb_tr("Low"), false)
                  << header(wb_tr("Close"), false);
            if (!spec.volume.isEmpty())
                heads << header(wb_tr("Volume"), false);
        } else {
            for (int i = 0; i < spec.series.size(); ++i) {
                const QString name = spec.series[i].name.isEmpty()
                                         ? (spec.series.size() == 1 ? title : wb_tr("Series %1").arg(i + 1))
                                         : spec.series[i].name;
                if (scatter)
                    heads << header(wb_tr("x of %1").arg(name), false);
                heads << header(name, false);
            }
        }
        s.rows.append(heads);
        for (int p = 0; p < points; ++p) {
            QVector<Cell> row;
            if (!scatter) {
                Cell x;
                if (dated) {
                    const QDateTime when = QDateTime::fromMSecsSinceEpoch(spec.dates_ms[p]);
                    x.number = wb_day(when.date()) + when.time().msecsSinceStartOfDay() / 86400000.0;
                    x.format = with_time ? QStringLiteral("yyyy-mm-dd hh:mm") : QStringLiteral("yyyy-mm-dd");
                    x.align = QStringLiteral("left");
                } else if (spec.labels.isEmpty()) {
                    x.number = p + 1;
                    x.align = QStringLiteral("left");
                } else {
                    x.text = spec.labels.value(p);
                }
                row << x;
            }
            if (spec.kind == chart::Kind::Candle) {
                const auto& k = spec.ohlc[p];
                row << value(k.open) << value(k.high) << value(k.low) << value(k.close);
                if (!spec.volume.isEmpty())
                    row << value(spec.volume.value(p));
            } else {
                for (const auto& series : spec.series) {
                    if (scatter)
                        row << value(series.x.isEmpty() ? p : series.x.value(p, tf::nan_value()));
                    row << value(series.values.value(p, tf::nan_value()));
                }
            }
            s.rows.append(row);
        }
        s.widths = QVector<double>(heads.size(), 16.0);
        if (const auto picture = assets_.charts.constFind(c.id); picture != assets_.charts.cend()) {
            s.picture = picture->bytes;
            s.picture_px = picture->display_px;
        }
        say(wb_tr("Chart: %1 (sheet \"%2\")").arg(title, s.name), Look::Note);
        if (sample)
            say(wb_tr("SAMPLE DATA: placeholder values from the template"), Look::Mark);
        sheets_.append(s);
    }

    void sparkline(const ReportComponent& c) {
        figure(cfg(c, "title", wb_tr("Value")), cfg(c, "current"));
        if (const QString change = cfg(c, "change_pct"); !change.isEmpty())
            figure(wb_tr("Change"), change.endsWith(QLatin1Char('%')) ? change : change + QLatin1Char('%'));
        QVector<Cell> row{wb_text(wb_tr("Values, oldest first"), Look::Note)};
        for (const double v : chart::parse_csv_numbers(c.config.value(QStringLiteral("data")))) {
            Cell cell;
            cell.number = v;
            row << cell;
        }
        sheets_.first().rows.append(row);
    }

    const ReportDocument& doc_;
    const ef::ExportAssets& assets_;
    QMap<QString, QString> vars_;
    QStringList marks_;
    QVector<ReportComponent> components_;
    QHash<int, QString> headings_;
    QVector<Sheet> sheets_;
};

} // namespace

Cell number_cell(const QString& printed, double value) {
    Cell out;
    QString t = printed.trimmed();
    const bool brackets = t.startsWith(QLatin1Char('(')) && t.endsWith(QLatin1Char(')'));
    if (brackets)
        t = t.mid(1, t.size() - 2).trimmed();
    qsizetype first = -1, last = -1;
    int digits = 0;
    for (qsizetype i = 0; i < t.size(); ++i)
        if (t.at(i).isDigit()) {
            first = first < 0 ? i : first;
            last = i;
            ++digits;
        }
    // "000001" is a code, not a one, and Excel keeps fifteen digits of a number.
    const bool code = first >= 0 && last > first && t.at(first) == QLatin1Char('0') && t.at(first + 1).isDigit();
    if (!std::isfinite(value) || first < 0 || code || digits > 15) {
        out.text = printed;
        return out;
    }
    const int decimals = std::max(0, tf::typed_decimals(t));
    int separators = 0;
    for (const QChar ch : t.mid(first, last - first + 1))
        separators += ch.isDigit() ? 0 : 1;
    QString before = t.left(first), after = t.mid(last + 1);
    const bool plus = before.contains(QLatin1Char('+'));
    for (const QChar sign : {QChar(u'+'), QChar(u'-'), QChar(0x2212), QChar(u'.')})
        before.remove(sign);

    QString body = separators > (decimals > 0 ? 1 : 0) ? QStringLiteral("#,##0") : QStringLiteral("0");
    if (decimals > 0)
        body += QLatin1Char('.') + QString(decimals, QLatin1Char('0'));
    static const QString kScales = QStringLiteral("KMBT"); // each a thousand times the one before
    if (const qsizetype scale = after.isEmpty() ? -1 : kScales.indexOf(after.at(0).toUpper()); scale >= 0) {
        body += QString(scale + 1, QLatin1Char(',')) + wb_quoted(after.left(1));
        after.remove(0, 1);
    }
    out.number = value;
    if (after.startsWith(QLatin1Char('%'))) {
        out.number = value / 100.0;
        body += QLatin1Char('%');
        after.remove(0, 1);
    }
    out.format = wb_quoted(before) + body + wb_quoted(after);
    if (brackets)
        out.format += QStringLiteral(";(%1)").arg(out.format);
    else if (plus)
        out.format = QStringLiteral("+%1;-%1;%1").arg(out.format);
    return out;
}

QVector<Sheet> sheets(const ReportDocument& doc, const ef::ExportAssets& assets,
                      const std::function<bool()>& cancelled) {
    WbBuilder b(doc, assets);
    for (const ReportComponent& c : b.components()) {
        if (cancelled && cancelled())
            return {};
        b.add(c);
    }
    return b.take();
}

} // namespace fincept::services::report_workbook
