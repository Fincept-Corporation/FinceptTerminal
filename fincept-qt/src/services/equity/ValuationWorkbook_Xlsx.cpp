// src/services/equity/ValuationWorkbook_Xlsx.cpp — write_xlsx(): the cells into an Excel file.
#include "services/equity/ValuationWorkbook.h"

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QSaveFile>

#ifdef FINCEPT_HAS_QXLSX
#    include <xlsxcellformula.h>
#    include <xlsxdocument.h>
#    include <xlsxformat.h>
#    include <xlsxworksheet.h>
#endif

#include <cmath>

namespace fincept::services::equity::valuation {

namespace {

QString val_xlsx_tr(const char* text) {
    return QCoreApplication::translate("ValuationWorkbook", text);
}

#ifdef FINCEPT_HAS_QXLSX
QXlsx::Format val_xlsx_format(const WorkbookCell& c) {
    QXlsx::Format f;
    f.setFontSize(11); // QXlsx writes no size by itself, and programs then differ in what they show
    // In the projection a zero is a dash (the years after its last one); an assumption of zero is a zero.
    const auto numbers = [&c, &f](const QString& pattern) {
        f.setNumberFormat(c.input ? pattern : QStringLiteral("%1;-%1;\"-\"").arg(pattern));
    };
    switch (c.style) {
        case CellStyle::Title:
            f.setFontBold(true);
            f.setFontSize(14);
            break;
        case CellStyle::Note:
            f.setFontItalic(true);
            f.setFontColor(QColor(QStringLiteral("#595959")));
            break;
        case CellStyle::Heading:
            f.setFontBold(true);
            f.setBottomBorderStyle(QXlsx::Format::BorderThin);
            break;
        case CellStyle::Amount:
            numbers(QStringLiteral("#,##0.0"));
            break;
        case CellStyle::PerShare:
            numbers(QStringLiteral("#,##0.00"));
            break;
        case CellStyle::Percent:
            numbers(QStringLiteral("0.00%"));
            break;
        case CellStyle::Number:
            f.setNumberFormat(QStringLiteral("0.00"));
            break;
        case CellStyle::Factor:
            numbers(QStringLiteral("0.0000"));
            break;
        case CellStyle::Whole:
            f.setNumberFormat(QStringLiteral("0"));
            break;
        case CellStyle::Text:
            break;
    }
    if (c.strong)
        f.setFontBold(true);
    if (c.input) {
        f.setPatternBackgroundColor(QColor(QStringLiteral("#FFF2CC")));
        f.setFontColor(QColor(QStringLiteral("#1F3864"))); // the modelling convention: inputs are blue
    }
    return f;
}
#endif

} // namespace

Result<void> write_xlsx(const QString& path, const QVector<WorkbookSheet>& sheets) {
#ifdef FINCEPT_HAS_QXLSX
    QXlsx::Document book;
    for (const WorkbookSheet& sheet : sheets) {
        if (!book.addSheet(sheet.name) || !book.selectSheet(sheet.name))
            return Result<void>::err(val_xlsx_tr("The sheet \"%1\" could not be added.").arg(sheet.name).toStdString());
        auto* page = book.currentWorksheet();
        for (const WorkbookCell& c : sheet.cells) {
            const QXlsx::Format f = val_xlsx_format(c);
            // writeString, not write(): a note that begins with "=" stays a note.
            if (!c.formula.isEmpty())
                page->writeFormula(c.row, c.column, QXlsx::CellFormula(c.formula.mid(1)), f,
                                   std::isfinite(c.number) ? c.number : 0.0);
            else if (!c.text.isEmpty())
                page->writeString(c.row, c.column, c.text, f);
            else if (std::isfinite(c.number))
                page->writeNumeric(c.row, c.column, c.number, f);
        }
        for (int i = 0; i < sheet.widths.size(); ++i)
            page->setColumnWidth(i + 1, i + 1, sheet.widths.at(i));
    }
    if (!sheets.isEmpty())
        book.selectSheet(sheets.first().name);
    // Into memory first: an existing file is replaced as a whole or not at all.
    QBuffer bytes;
    QSaveFile file(path);
    if (!bytes.open(QIODevice::WriteOnly) || !book.saveAs(&bytes))
        return Result<void>::err(val_xlsx_tr("The workbook could not be created.").toStdString());
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes.data()) != bytes.data().size() || !file.commit())
        return Result<void>::err(val_xlsx_tr("%1 could not be written: %2. Is it open in another program?")
                                     .arg(QDir::toNativeSeparators(path), file.errorString())
                                     .toStdString());
    return Result<void>::ok();
#else
    Q_UNUSED(path)
    Q_UNUSED(sheets)
    return Result<void>::err(val_xlsx_tr("This build of the terminal cannot write Excel files.").toStdString());
#endif
}

} // namespace fincept::services::equity::valuation
