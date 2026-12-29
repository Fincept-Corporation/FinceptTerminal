// src/screens/excel/XlsxReader.h
// Reads an .xlsx/.xlsm workbook into grid text. Nothing is written here and no
// widget is touched, so it can run on a worker thread.
#pragma once

#include "screens/excel/SheetImportNotes.h"
#include "screens/excel/XlsxFormat.h"
#include "screens/excel/XlsxZip.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>

namespace fincept::screens::xlsx {

enum class ReadError {
    None,
    NotWorkbook,      ///< not an Excel file at all
    LegacyOrPassword, ///< .xls, or a workbook protected with a password
    BinaryWorkbook,   ///< .xlsb
    OpenDocument,     ///< .ods
    Damaged,
    TooLarge,
    NoSheets, ///< only chart sheets, or none
};

/// What a workbook holds besides the values and formulas of its cells. A plain
/// export carries none of it.
struct WorkbookContents {
    int charts = 0;
    int images = 0;
    int comments = 0; ///< sheets that have any
    int pivots = 0;
    int tables = 0;
    bool formatting = false; ///< fonts, colours, number formats, column widths
    bool merged = false;
    bool conditional = false;
    bool validation = false; ///< drop-down lists and input rules
    bool frozen = false;
    bool filters = false;
    bool protection = false;
    bool hidden = false; ///< rows, columns or sheets
    bool names = false;
    bool links = false;
    bool arrays = false;   ///< array formulas and data tables
    bool shapes = false;   ///< text boxes and drawings
    bool objects = false;  ///< embedded files, buttons and other form controls
    bool printing = false; ///< page setup, headers and footers, print areas
    bool external = false; ///< links to other workbooks, data connections
    bool macros = false;
    bool signature = false;
    bool other = false; ///< anything else a plain workbook does not have
    bool any() const {
        return charts || images || comments || pivots || tables || formatting || merged || conditional || validation ||
               frozen || filters || protection || hidden || names || links || arrays || shapes || objects || printing ||
               external || macros || signature || other;
    }
};

struct ReadSheet {
    QString name;
    QVector<QVector<QString>> cells; ///< rows end at their last filled cell
    SheetImportNotes notes;
    bool truncated = false; ///< the file has filled cells past the limits
};

struct ReadLimits {
    int rows = 20000;
    int cols = 64;
};

struct ReadBook {
    ReadError error = ReadError::None;
    QString detail; ///< for the log
    QVector<ReadSheet> sheets;
    WorkbookContents contents;
    bool date1904 = false;
};

ReadBook read_workbook(const QByteArray& bytes, const ReadLimits& limits);

// ── Shared with the writer ───────────────────────────────────────────────────

/// Fonts, fills and borders of the workbooks this program creates. Any program that
/// restyles such a file writes this part anew, so finding it unchanged means there is
/// no formatting in it that creating the workbook again would lose.
extern const char* const kOwnLook;

struct Relationship {
    QString id;
    QString type;   ///< last word of the type's address: "worksheet", "styles", …
    QString target; ///< part name, or an address when external
    bool external = false;
};

/// "xl/workbook.xml" → "xl/_rels/workbook.xml.rels".
QString rels_part_of(const QString& part);
QVector<Relationship> read_relationships(const ZipPackage& zip, const QString& part);

struct WorkbookMap {
    struct Sheet {
        QString name;
        QString part;
        bool worksheet = true; ///< false: a chart or dialog sheet
        bool hidden = false;
    };
    QString workbook_part;
    QString styles_part;
    QString strings_part;
    QString calc_chain_part;
    QVector<Sheet> sheets; ///< in tab order, every kind
    bool date1904 = false;
};

/// Where everything is. ReadError::None when the package is a workbook.
ReadError map_workbook(const ZipPackage& zip, WorkbookMap* map, QString* detail);

/// Number formats of the cell styles, by style index.
struct StyleFormats {
    QVector<NumberFormatInfo> formats;
    QVector<bool> quote_prefix;
    NumberFormatInfo of(int style) const { return formats.value(style); }
};
StyleFormats read_style_formats(const QByteArray& styles_xml);

} // namespace fincept::screens::xlsx
