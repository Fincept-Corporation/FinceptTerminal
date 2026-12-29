// src/services/report_builder/ReportWorkbook_Xlsx.cpp — xlsx(): the cells into an Excel file.
#include "core/report/ReportVariables.h"
#include "services/report_builder/ReportWorkbook.h"

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QImage>

#ifdef FINCEPT_HAS_QXLSX
#    include <xlsxdocument.h>
#    include <xlsxformat.h>
#    include <xlsxworksheet.h>
#endif

#include <algorithm>
#include <cmath>

namespace fincept::services::report_workbook {

namespace {

QString wx_tr(const char* text) {
    return QCoreApplication::translate("ReportWorkbook", text);
}

#ifdef FINCEPT_HAS_QXLSX
QXlsx::Format wx_format(const Cell& c) {
    QXlsx::Format f;
    f.setFontSize(11); // QXlsx writes no size by itself, and programs then differ in what they show
    f.setVerticalAlignment(QXlsx::Format::AlignTop);
    switch (c.look) {
        case Look::Title:
            f.setFontBold(true);
            f.setFontSize(16);
            break;
        case Look::Heading:
            f.setFontBold(true);
            f.setFontSize(13);
            break;
        case Look::Note:
            f.setFontItalic(true);
            f.setFontColor(QColor(QStringLiteral("#595959")));
            break;
        case Look::Mark:
            f.setFontBold(true);
            f.setFontColor(QColor(QStringLiteral("#C00000")));
            break;
        case Look::Header:
            f.setFontBold(true);
            f.setPatternBackgroundColor(QColor(QStringLiteral("#F0F0F0")));
            f.setBottomBorderStyle(QXlsx::Format::BorderThin);
            break;
        case Look::Plain:
            break;
    }
    if (c.strong)
        f.setFontBold(true);
    if (!c.fill.isEmpty())
        f.setPatternBackgroundColor(QColor(c.fill));
    if (!c.format.isEmpty())
        f.setNumberFormat(c.format);
    if (c.align == QLatin1String("right"))
        f.setHorizontalAlignment(QXlsx::Format::AlignRight);
    else if (c.align == QLatin1String("center"))
        f.setHorizontalAlignment(QXlsx::Format::AlignHCenter);
    else if (c.align == QLatin1String("left"))
        f.setHorizontalAlignment(QXlsx::Format::AlignLeft);
    return f;
}
#endif

} // namespace

QByteArray xlsx(const QVector<Sheet>& sheets, const report::ReportMetadata& metadata, QString* error) {
#ifdef FINCEPT_HAS_QXLSX
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return QByteArray();
    };
    QXlsx::Document book;
    book.setDocumentProperty(QStringLiteral("title"), report::vars::display_title(metadata));
    book.setDocumentProperty(QStringLiteral("creator"), metadata.author);
    book.setDocumentProperty(QStringLiteral("company"), metadata.company);
    for (int n = 0; n < sheets.size(); ++n) {
        const Sheet& sheet = sheets.at(n);
        if (!book.addSheet(sheet.name) || !book.selectSheet(sheet.name))
            return fail(wx_tr("The sheet \"%1\" could not be added.").arg(sheet.name));
        auto* page = book.currentWorksheet();
        int columns = 0;
        for (int r = 0; r < sheet.rows.size(); ++r) {
            const auto& row = sheet.rows.at(r);
            columns = std::max(columns, static_cast<int>(row.size()));
            for (int c = 0; c < row.size(); ++c) {
                const Cell& cell = row.at(c);
                QXlsx::Format f = wx_format(cell);
                if (n == 0 && c == 0 && cell.look != Look::Title)
                    f.setTextWrap(true); // the report's texts, on the first sheet
                // writeString, not write(): a text that begins with "=" stays a text.
                if (std::isfinite(cell.number))
                    page->writeNumeric(r + 1, c + 1, cell.number, f);
                else if (!cell.text.isEmpty())
                    page->writeString(r + 1, c + 1, cell.text, f);
                else if (cell.look == Look::Header || !cell.fill.isEmpty())
                    page->writeBlank(r + 1, c + 1, f);
            }
        }
        for (int c = 0; c < sheet.widths.size(); ++c)
            page->setColumnWidth(c + 1, c + 1, sheet.widths.at(c));
        QImage picture = QImage::fromData(sheet.picture);
        if (!picture.isNull()) {
            // Drawn at print resolution, shown at the size it has in the report.
            const double shown = sheet.picture_px.width() > 0 ? sheet.picture_px.width() : picture.width();
            const int dots_per_metre = static_cast<int>(std::lround(picture.width() / shown * 96.0 / 0.0254));
            picture.setDotsPerMeterX(dots_per_metre);
            picture.setDotsPerMeterY(dots_per_metre);
            page->insertImage(4, columns + 1, picture); // zero-based: beside the numbers, with a column between
        }
    }
    if (!sheets.isEmpty())
        book.selectSheet(sheets.first().name);
    QBuffer bytes;
    if (!bytes.open(QIODevice::WriteOnly) || !book.saveAs(&bytes))
        return fail(wx_tr("The workbook could not be created."));
    return bytes.data();
#else
    Q_UNUSED(sheets)
    Q_UNUSED(metadata)
    if (error)
        *error = wx_tr("This build of the terminal cannot write Excel files.");
    return {};
#endif
}

} // namespace fincept::services::report_workbook
