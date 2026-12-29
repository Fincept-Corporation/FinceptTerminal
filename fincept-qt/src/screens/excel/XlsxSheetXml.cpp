// src/screens/excel/XlsxSheetXml.cpp
#include "screens/excel/XlsxSheetXml.h"

#include <algorithm>

namespace fincept::screens::xlsx {

namespace {

constexpr int kMaxRows = 1048576;
constexpr int kMaxCols = 16384;

} // namespace

bool parse_cell_ref(QByteArrayView ref, int* row, int* col) {
    qsizetype i = 0;
    int c = 0;
    while (i < ref.size()) {
        const char ch = ref[i];
        const int digit = ch >= 'A' && ch <= 'Z' ? ch - 'A' + 1 : ch >= 'a' && ch <= 'z' ? ch - 'a' + 1 : 0;
        if (digit == 0)
            break;
        c = c * 26 + digit;
        if (c > kMaxCols)
            return false;
        ++i;
    }
    if (i == 0 || i == ref.size())
        return false;
    int r = 0;
    for (; i < ref.size(); ++i) {
        if (ref[i] < '0' || ref[i] > '9')
            return false;
        r = r * 10 + (ref[i] - '0');
        if (r > kMaxRows)
            return false;
    }
    if (r < 1)
        return false;
    *row = r - 1;
    *col = c - 1;
    return true;
}

bool parse_area_ref(QByteArrayView ref, int* row1, int* col1, int* row2, int* col2) {
    const qsizetype colon = ref.indexOf(':');
    if (colon < 0) {
        if (!parse_cell_ref(ref, row1, col1))
            return false;
        *row2 = *row1;
        *col2 = *col1;
        return true;
    }
    int r1 = 0, c1 = 0, r2 = 0, c2 = 0;
    if (!parse_cell_ref(ref.first(colon), &r1, &c1) || !parse_cell_ref(ref.sliced(colon + 1), &r2, &c2))
        return false;
    *row1 = std::min(r1, r2);
    *row2 = std::max(r1, r2);
    *col1 = std::min(c1, c2);
    *col2 = std::max(c1, c2);
    return true;
}

WalkResult walk_sheet(const QByteArray& xml, SheetHandler& handler) {
    WalkResult result;
    XmlScan scan(xml);
    XmlTag t;
    while (scan.next(&t)) {
        if (t.closing || !scan.is(t, "sheetData")) {
            handler.outside(scan, t);
            continue;
        }
        result.has_data = true;
        handler.data_begin(scan, t);
        if (t.empty) {
            handler.data_end(scan, {t.end, t.end});
            continue;
        }
        int next_row = 0;
        for (;;) {
            if (!scan.next(&t))
                return result; // <sheetData> is never closed
            if (t.closing) {
                handler.data_end(scan, {t.begin, t.end});
                break;
            }
            if (!scan.is(t, "row")) {
                if (scan.skip(t) < 0)
                    return result;
                continue;
            }

            RowPart row;
            row.open = t;
            const QByteArrayView number = scan.attr(t, "r");
            row.has_ref = !number.isNull();
            if (row.has_ref) {
                bool ok = false;
                const int r = number.toInt(&ok);
                if (!ok || r < 1 || r > kMaxRows)
                    return result;
                row.row = r - 1;
            } else {
                row.row = next_row;
            }
            if (row.row < next_row)
                result.irregular = true;
            next_row = row.row + 1;
            handler.row_begin(scan, row);
            if (t.empty) {
                handler.row_end(scan, row, {t.end, t.end});
                continue;
            }

            int next_col = 0;
            for (;;) {
                if (!scan.next(&t))
                    return result;
                if (t.closing) {
                    handler.row_end(scan, row, {t.begin, t.end});
                    break;
                }
                if (!scan.is(t, "c")) {
                    if (scan.skip(t) < 0)
                        return result;
                    continue;
                }

                CellPart cell;
                cell.open = t;
                cell.row = row.row;
                const QByteArrayView ref = scan.attr(t, "r");
                cell.has_ref = !ref.isNull();
                if (cell.has_ref) {
                    if (!parse_cell_ref(ref, &cell.row, &cell.col))
                        return result;
                    if (cell.row != row.row)
                        result.irregular = true;
                } else {
                    cell.col = next_col;
                }
                if (cell.col < next_col)
                    result.irregular = true;
                next_col = cell.col + 1;

                cell.end = t.end;
                if (!t.empty) {
                    for (;;) {
                        if (!scan.next(&t))
                            return result;
                        if (t.closing) {
                            cell.end = t.end;
                            break;
                        }
                        const XmlTag child = t;
                        const qsizetype close = scan.skip(child);
                        if (close < 0)
                            return result;
                        const ByteSpan inner{child.end, close};
                        if (scan.is(child, "f")) {
                            cell.has_f = true;
                            cell.f = child;
                            cell.f_text = inner;
                            cell.f_all = {child.begin, scan.position()};
                        } else if (scan.is(child, "v")) {
                            cell.v_text = inner;
                        } else if (scan.is(child, "is")) {
                            cell.is_text = inner;
                        }
                    }
                }
                handler.cell(scan, cell);
            }
        }
    }
    result.ok = !scan.failed();
    return result;
}

} // namespace fincept::screens::xlsx
