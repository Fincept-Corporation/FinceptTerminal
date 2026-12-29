// src/screens/excel/XlsxSheetXml.h
// Walks a worksheet part cell by cell, reporting the byte range of every row,
// cell, formula and value. Reading a workbook and changing one use the same walk,
// so both always agree on which cell is which.
#pragma once

#include "screens/excel/XlsxXml.h"

namespace fincept::screens::xlsx {

struct ByteSpan {
    qsizetype begin = -1;
    qsizetype end = -1;
    bool valid() const { return begin >= 0; }
};

struct RowPart {
    int row = 0;          ///< 0-based
    bool has_ref = false; ///< the row says its own number (it may be implied)
    XmlTag open;
};

struct CellPart {
    int row = 0; ///< 0-based
    int col = 0;
    bool has_ref = false;
    XmlTag open;
    qsizetype end = 0; ///< one past </c> (or past the empty tag)
    bool has_f = false;
    XmlTag f;
    ByteSpan f_text;
    ByteSpan f_all; ///< from <f to one past </f>
    ByteSpan v_text;
    ByteSpan is_text; ///< inside <is>…</is>
};

class SheetHandler {
  public:
    virtual ~SheetHandler() = default;
    /// Every tag outside <sheetData>, closing tags included.
    virtual void outside(const XmlScan& /*scan*/, const XmlTag& /*tag*/) {}
    virtual void data_begin(const XmlScan& /*scan*/, const XmlTag& /*open*/) {}
    virtual void row_begin(const XmlScan& /*scan*/, const RowPart& /*row*/) {}
    virtual void cell(const XmlScan& /*scan*/, const CellPart& /*cell*/) {}
    /// `close` covers </row>; an empty row has begin == end == one past its tag.
    virtual void row_end(const XmlScan& /*scan*/, const RowPart& /*row*/, const ByteSpan& /*close*/) {}
    virtual void data_end(const XmlScan& /*scan*/, const ByteSpan& /*close*/) {}
};

struct WalkResult {
    bool ok = false;
    /// Rows or cells out of order, or a cell naming another row than the one it
    /// is in: readable, but not a sheet cells can be inserted into safely.
    bool irregular = false;
    bool has_data = false; ///< a <sheetData> element was found
};

WalkResult walk_sheet(const QByteArray& xml, SheetHandler& handler);

/// "AB12" → 0-based row and column. False for anything else.
bool parse_cell_ref(QByteArrayView ref, int* row, int* col);
/// "B2:D9" or "B2" → 0-based inclusive corners.
bool parse_area_ref(QByteArrayView ref, int* row1, int* col1, int* row2, int* col2);

} // namespace fincept::screens::xlsx
