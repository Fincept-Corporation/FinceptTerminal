// src/screens/excel/XlsxPatch.cpp
#include "screens/excel/XlsxPatch.h"

#include "screens/excel/XlsxFormula.h"
#include "screens/excel/XlsxSheetXml.h"

#include <QMap>
#include <QSet>

#include <algorithm>
#include <climits>
#include <cmath>

namespace fincept::screens::xlsx {

namespace {

struct Area {
    int row1 = 0; // 0-based, inclusive
    int col1 = 0;
    int row2 = 0;
    int col2 = 0;
    bool contains(int row, int col) const { return row >= row1 && row <= row2 && col >= col1 && col <= col2; }
    bool single() const { return row1 == row2 && col1 == col2; }
};

bool read_area(QByteArrayView ref, Area* a) {
    return parse_area_ref(ref, &a->row1, &a->col1, &a->row2, &a->col2);
}

QByteArray cell_ref(int row, int col) {
    return formula::cell_label(row, col).toLatin1();
}

QByteArray area_ref(const Area& a) {
    return a.single() ? cell_ref(a.row1, a.col1) : cell_ref(a.row1, a.col1) + ':' + cell_ref(a.row2, a.col2);
}

bool is_on(QByteArrayView v) {
    return v == "1" || v == "true" || v == "on";
}

QString text_at(const QVector<QVector<QString>>& cells, int row, int col) {
    return row < cells.size() && col < cells[row].size() ? cells[row][col] : QString();
}

// ── Looking at a worksheet ───────────────────────────────────────────────────

/// Everything about a worksheet that decides whether and how a cell can change.
class SheetSurvey final : public SheetHandler {
  public:
    struct FormulaCell {
        int row = 0;
        int col = 0;
        QString text; ///< as the file writes it, shared formulas written out
        Area fills;   ///< the cells its result fills
        bool data_table = false;
        bool has_result = false; ///< the file stores one; a save drops those it cannot bring up to date
        int group = -1;          ///< the shared formula it belongs to
    };
    struct Master {
        int row = 0;
        int col = 0;
        QString text;
    };
    struct Columns {
        int first = 0;
        int last = 0;
        int style = 0;
    };

    QVector<FormulaCell> formulas;
    QHash<int, Master> masters;
    QVector<Area> merged;
    QVector<Columns> columns;
    WalkResult walk;
    bool utf8 = true;

    bool read(const QByteArray& part) {
        const QByteArray xml = xml_as_utf8(part, &utf8);
        if (xml.isEmpty())
            return false;
        walk = walk_sheet(xml, *this);
        for (FormulaCell& f : formulas) {
            if (f.group < 0 || !f.text.isEmpty())
                continue;
            const auto it = masters.constFind(f.group);
            if (it != masters.constEnd())
                f.text = shift_shared_formula(it->text, f.row - it->row, f.col - it->col);
        }
        return walk.ok;
    }

    void outside(const XmlScan& scan, const XmlTag& t) override {
        if (t.closing)
            return;
        if (scan.is(t, "mergeCell")) {
            Area a;
            if (read_area(scan.attr(t, "ref"), &a))
                merged.append(a);
        } else if (scan.is(t, "col") && !scan.attr(t, "style").isNull()) {
            columns.append(
                {scan.attr(t, "min").toInt() - 1, scan.attr(t, "max").toInt() - 1, scan.attr(t, "style").toInt()});
        }
    }

    void cell(const XmlScan& scan, const CellPart& c) override {
        if (!c.has_f)
            return;
        FormulaCell f;
        f.row = c.row;
        f.col = c.col;
        f.fills = {c.row, c.col, c.row, c.col};
        f.has_result = c.v_text.end > c.v_text.begin || c.is_text.valid() ||
                       (c.v_text.valid() && scan.attr(c.open, "t") == "str"); // an empty text
        f.text = xml_text(scan.xml(), c.f_text.begin, c.f_text.end).trimmed();
        const QByteArrayView type = scan.attr(c.f, "t");
        if (type == "shared") {
            f.group = scan.attr(c.f, "si").toInt();
            if (!f.text.isEmpty() && !masters.contains(f.group))
                masters.insert(f.group, {c.row, c.col, f.text});
        } else if (type == "array" || type == "dataTable") {
            Area a;
            if (read_area(scan.attr(c.f, "ref"), &a) && a.contains(c.row, c.col))
                f.fills = a;
            f.data_table = type == "dataTable";
        } else if (f.text.isEmpty()) {
            return; // <f/>: only the value counts
        }
        formulas.append(f);
    }

    /// Style of a cell the file does not have yet, -1 = none.
    int column_style(int col) const {
        for (const Columns& c : columns)
            if (col >= c.first && col <= c.last)
                return c.style;
        return -1;
    }
};

// ── What depends on what ─────────────────────────────────────────────────────

struct Place {
    int sheet = 0;
    Area area;
};

using CellId = qint64;

CellId cell_id(int sheet, int row, int col) {
    return (static_cast<CellId>(sheet) << 40) | sheet_cell_key(row, col);
}

class Dependents {
  public:
    struct Node {
        int sheet = 0;
        Area fills;
        QVector<Place> reads;
        bool anything = false;
    };
    QVector<Node> nodes;

    void index(int sheet_count) {
        wide_.resize(sheet_count);
        blocks_.resize(sheet_count);
        for (int n = 0; n < nodes.size(); ++n) {
            for (const Place& p : nodes[n].reads) {
                const Range range{p.area, n};
                if (p.area.single())
                    singles_[cell_id(p.sheet, p.area.row1, p.area.col1)].append(n);
                else if (p.area.row2 / kBlock - p.area.row1 / kBlock > 16)
                    wide_[p.sheet].append(range);
                else
                    for (int b = p.area.row1 / kBlock; b <= p.area.row2 / kBlock; ++b)
                        blocks_[p.sheet][b].append(range);
            }
        }
    }

    /// The formulas whose result can change when these cells do.
    QVector<bool> reached(const QSet<CellId>& cells) const {
        QVector<bool> hit(nodes.size(), false);
        if (cells.isEmpty())
            return hit;
        QSet<CellId> seen = cells;
        QVector<CellId> queue(cells.cbegin(), cells.cend());
        qint64 steps = 0;
        auto mark = [&](int n) {
            if (hit[n])
                return;
            hit[n] = true;
            const Node& node = nodes[n];
            for (int r = node.fills.row1; r <= node.fills.row2; ++r) {
                for (int c = node.fills.col1; c <= node.fills.col2; ++c) {
                    const CellId id = cell_id(node.sheet, r, c);
                    if (++steps < kMaxSteps && !seen.contains(id)) {
                        seen.insert(id);
                        queue.append(id);
                    }
                }
            }
        };
        for (int n = 0; n < nodes.size(); ++n)
            if (nodes[n].anything)
                mark(n);
        QVector<QVector<Range>> wide = wide_;
        while (!queue.isEmpty()) {
            const CellId id = queue.takeLast();
            const int sheet = static_cast<int>(id >> 40);
            const int row = sheet_key_row(id & 0xFFFFFFFFFFLL);
            const int col = sheet_key_col(id);
            if (sheet >= wide.size())
                continue;
            for (const int n : singles_.value(id))
                mark(n);
            for (const Range& r : blocks_[sheet].value(row / kBlock)) {
                ++steps;
                if (r.area.contains(row, col))
                    mark(r.node);
            }
            QVector<Range>& list = wide[sheet];
            for (qsizetype i = 0; i < list.size();) {
                ++steps;
                if (!hit[list[i].node] && !list[i].area.contains(row, col)) {
                    ++i;
                    continue;
                }
                mark(list[i].node);
                list[i] = list.last(); // reached once is enough
                list.removeLast();
            }
            // Working it out would take too long: count every formula as affected.
            if (steps >= kMaxSteps) {
                hit.fill(true);
                return hit;
            }
        }
        return hit;
    }

  private:
    static constexpr int kBlock = 256;
    static constexpr qint64 kMaxSteps = 400'000'000;
    struct Range {
        Area area;
        int node = 0;
    };
    QHash<CellId, QVector<int>> singles_;
    QVector<QVector<Range>> wide_;               // by sheet
    QVector<QHash<int, QVector<Range>>> blocks_; // by sheet, then block of rows
};

/// Turns what a formula names into places in the workbook.
class References {
  public:
    QStringList sheets; ///< worksheet names in tab order

    void add_name(const QString& name, const QString& definition) {
        Meaning& m = names_[name.toLower()];
        const FormulaReads reads = formula_reads(definition);
        m.reads.areas += reads.areas;
        m.reads.names += reads.names;
        m.reads.anything = m.reads.anything || reads.anything;
        // A name without '$' means another cell in every formula that uses it.
        for (const FormulaWord& w : formula_words(definition)) {
            const QString word = definition.mid(w.pos, w.len);
            if ((w.kind == FormulaWord::Kind::Cell && word.count(QLatin1Char('$')) < 2) ||
                ((w.kind == FormulaWord::Kind::Column || w.kind == FormulaWord::Kind::Row) &&
                 !word.startsWith(QLatin1Char('$'))))
                m.reads.anything = true;
        }
    }
    void add_table(const QString& name, const Place& where) { tables_.insert(name.toLower(), where); }

    Dependents::Node node(int sheet, const Area& fills, const QString& formula) const {
        Dependents::Node n;
        n.sheet = sheet;
        n.fills = fills;
        n.anything = formula.isEmpty(); // a shared formula whose text is missing
        resolve(formula_reads(formula), sheet, 0, &n);
        return n;
    }

  private:
    struct Meaning {
        FormulaReads reads;
    };

    int sheet_index(const QString& name) const {
        for (int i = 0; i < sheets.size(); ++i)
            if (sheets[i].compare(name, Qt::CaseInsensitive) == 0)
                return i;
        return -1;
    }

    void resolve(const FormulaReads& reads, int home, int depth, Dependents::Node* n) const {
        n->anything = n->anything || reads.anything || depth > 8;
        if (depth > 8)
            return;
        for (const FormulaReads::Area& a : reads.areas) {
            int first = a.sheet.isEmpty() ? home : sheet_index(a.sheet);
            int last = a.last_sheet.isEmpty() ? first : sheet_index(a.last_sheet);
            if (first < 0 || last < 0) {
                n->anything = n->anything || !a.last_sheet.isEmpty(); // a chart sheet can bound a range of sheets
                continue;
            }
            if (first > last)
                std::swap(first, last);
            for (int s = first; s <= last; ++s)
                n->reads.append(Place{s, Area{a.row1, a.col1, a.row2, a.col2}});
        }
        for (const QString& name : reads.names) {
            const QString key = name.toLower();
            if (const auto t = tables_.constFind(key); t != tables_.constEnd())
                n->reads.append(*t);
            else if (const auto d = names_.constFind(key); d != names_.constEnd())
                resolve(d->reads, home, depth + 1, n);
        }
    }

    QHash<QString, Meaning> names_;
    QHash<QString, Place> tables_;
};

// ── Cell styles ──────────────────────────────────────────────────────────────

struct Splice {
    qsizetype begin = 0;
    qsizetype end = 0;
    QByteArray text;
};

QByteArray spliced(const QByteArray& xml, QVector<Splice> edits) {
    std::stable_sort(edits.begin(), edits.end(), [](const Splice& a, const Splice& b) { return a.begin < b.begin; });
    QByteArray out;
    qsizetype cursor = 0;
    for (const Splice& e : edits) {
        out += QByteArrayView(xml).sliced(cursor, e.begin - cursor);
        out += e.text;
        cursor = e.end;
    }
    out += QByteArrayView(xml).sliced(cursor);
    return out;
}

/// <x a="1"/> → <x a="1">
QByteArray opened(QByteArray tag) {
    if (tag.endsWith("/>"))
        tag.replace(tag.size() - 2, 2, ">");
    return tag;
}

/// The styles part. A cell that needs another number format gets a copy of its own
/// style with only that changed, so its font, colours and borders stay.
class StyleTable {
  public:
    explicit StyleTable(const QByteArray& xml) : xml_(xml), formats_(read_style_formats(xml)) {
        XmlScan scan(xml_);
        XmlTag t;
        bool in_xfs = false;
        while (scan.next(&t)) {
            if (scan.is(t, "styleSheet") && !t.closing) {
                root_end_ = t.end;
                prefix_ = scan.prefix(t);
            } else if (scan.is(t, "numFmts") && formats_open_.end == 0) {
                formats_open_ = t;
                formats_close_ = t.empty ? t.end : scan.skip(t);
                XmlScan inner(xml_, t.end);
                XmlTag f;
                while (!t.empty && inner.next(&f) && f.begin < formats_close_) {
                    if (f.closing)
                        continue;
                    const int id = scan.attr(f, "numFmtId").toInt();
                    ids_.insert(scan.attr_text(f, "formatCode"), id);
                    next_id_ = std::max(next_id_, id + 1);
                    ++format_count_;
                }
            } else if (scan.is(t, "cellXfs")) {
                in_xfs = !t.closing && !t.empty;
                if (!t.closing)
                    xfs_open_ = t;
                else
                    xfs_close_ = t.begin;
            } else if (in_xfs && scan.is(t, "xf") && !t.closing) {
                Xf xf{t, t.end};
                if (!t.empty && scan.skip(t) >= 0)
                    xf.end = scan.position();
                xfs_.append(xf);
            }
        }
        usable_ = !scan.failed() && xfs_close_ > 0 && !xfs_.isEmpty() && root_end_ > 0;
    }

    /// The style for a cell that now holds `cell` and used to have style `now`.
    int for_cell(int now, const TypedCell& cell) {
        const NumberFormatInfo format = formats_.of(now);
        QString code; // null = the file's own format stays
        if (cell.kind == TypedCell::Kind::Number ||
            (cell.kind == TypedCell::Kind::Formula && cell.format_kind == NumberKind::DateTime)) {
            const NumberFormatInfo typed = describe_number_format(-1, cell.format);
            switch (cell.format_kind) {
                case NumberKind::DateTime:
                    if (format.kind != NumberKind::DateTime || (typed.has_date && !format.has_date) ||
                        (typed.has_time && !format.has_time))
                        code = cell.format;
                    break;
                case NumberKind::Percent:
                    if (format.kind != NumberKind::Percent)
                        code = cell.format;
                    break;
                case NumberKind::Currency: // "$5" must not turn into 5 euros
                    if (format.kind != NumberKind::Currency || format.symbol != typed.symbol)
                        code = cell.format;
                    break;
                case NumberKind::Number:
                    if ((format.kind != NumberKind::Number && format.kind != NumberKind::Currency) ||
                        (typed.zeros > 0 && format.zeros != typed.zeros)) // "007" is not just 7
                        code = cell.format;
                    break;
                case NumberKind::General:
                case NumberKind::Text:
                    if (format.kind == NumberKind::DateTime) // 5 is not 5 January 1900
                        code = QStringLiteral("General");
                    break;
            }
        }
        const bool quoted = cell.kind != TypedCell::Kind::Text && formats_.quote_prefix.value(now);
        return code.isNull() && !quoted ? now : changed_copy(now, code);
    }

    bool changed() const { return !new_xfs_.isEmpty(); }
    bool failed() const { return failed_; }

    QByteArray xml() const {
        QVector<Splice> edits;
        edits.append({xfs_open_.begin, xfs_open_.end,
                      with_attr(tag_bytes(xfs_open_), "count", QByteArray::number(xfs_.size() + made_.size()))});
        edits.append({xfs_close_, xfs_close_, new_xfs_});
        if (!new_formats_.isEmpty()) {
            if (formats_open_.end == 0) {
                edits.append({root_end_, root_end_,
                              '<' + prefix_ + "numFmts count=\"" + QByteArray::number(new_format_count_) + "\">" +
                                  new_formats_ + "</" + prefix_ + "numFmts>"});
            } else {
                const QByteArray open =
                    with_attr(tag_bytes(formats_open_), "count", QByteArray::number(format_count_ + new_format_count_));
                if (formats_open_.empty) {
                    edits.append({formats_open_.begin, formats_open_.end,
                                  opened(open) + new_formats_ + "</" + prefix_ + "numFmts>"});
                } else {
                    edits.append({formats_open_.begin, formats_open_.end, open});
                    edits.append({formats_close_, formats_close_, new_formats_});
                }
            }
        }
        return spliced(xml_, edits);
    }

  private:
    struct Xf {
        XmlTag open;
        qsizetype end = 0;
    };

    QByteArray tag_bytes(const XmlTag& t) const { return xml_.mid(t.begin, t.end - t.begin); }

    int changed_copy(int now, const QString& code) {
        if (!usable_ || now < 0 || now >= xfs_.size()) {
            failed_ = true;
            return now;
        }
        const QString key = QString::number(now) + QLatin1Char('|') + (code.isNull() ? QStringLiteral("-") : code);
        if (const auto it = made_.constFind(key); it != made_.constEnd())
            return *it;
        const Xf& xf = xfs_[now];
        QByteArray open = without_attr(tag_bytes(xf.open), "quotePrefix");
        if (!code.isNull()) {
            open = with_attr(open, "numFmtId", QByteArray::number(format_id(code)));
            open = with_attr(open, "applyNumberFormat", "1");
        }
        new_xfs_ += open;
        new_xfs_ += QByteArrayView(xml_).sliced(xf.open.end, xf.end - xf.open.end);
        const int index = static_cast<int>(xfs_.size() + made_.size());
        made_.insert(key, index);
        return index;
    }

    int format_id(const QString& code) {
        static const QHash<QString, int> kBuiltin = {{QStringLiteral("General"), 0},
                                                     {QStringLiteral("#,##0"), 3},
                                                     {QStringLiteral("#,##0.00"), 4},
                                                     {QStringLiteral("0%"), 9},
                                                     {QStringLiteral("0.00%"), 10}};
        if (const auto it = kBuiltin.constFind(code); it != kBuiltin.constEnd())
            return *it;
        if (const auto it = ids_.constFind(code); it != ids_.constEnd())
            return *it;
        const int id = next_id_++;
        ids_.insert(code, id);
        ++new_format_count_;
        new_formats_ += '<' + prefix_ + "numFmt numFmtId=\"" + QByteArray::number(id) + "\" formatCode=\"" +
                        xml_escape(code) + "\"/>";
        return id;
    }

    const QByteArray xml_;
    const StyleFormats formats_;
    QByteArray prefix_;
    qsizetype root_end_ = 0;
    XmlTag formats_open_;
    qsizetype formats_close_ = 0;
    XmlTag xfs_open_;
    qsizetype xfs_close_ = 0;
    QVector<Xf> xfs_;
    QHash<QString, int> ids_; // number formats by code
    int next_id_ = 164;       // lower numbers belong to Excel
    int format_count_ = 0;
    QHash<QString, int> made_;
    QByteArray new_xfs_;
    QByteArray new_formats_;
    int new_format_count_ = 0;
    bool usable_ = false;
    bool failed_ = false;
};

// ── Writing cells ────────────────────────────────────────────────────────────

struct CellBody {
    QByteArray type;  // the t attribute, empty = none
    QByteArray inner; // child elements
};

QByteArray value_element(const QByteArray& prefix, const QByteArray& text) {
    return '<' + prefix + "v>" + text + "</" + prefix + "v>";
}

/// Results Excel would give too. Its other errors depend on what each program
/// supports, so they are left for Excel to work out.
bool is_certain(const formula::Value& v) {
    if (v.is_error())
        return v.text == formula::errors::div0() || v.text == formula::errors::na() ||
               v.text == formula::errors::num() || v.text == formula::errors::ref();
    if (v.is_number())
        return std::isfinite(v.number);
    return !v.is_text() || v.text.size() <= kMaxCellText;
}

/// The stored result of a formula; nothing when it is not known, so that no reader
/// takes an outdated number for the current one.
CellBody result_body(const QByteArray& prefix, const formula::Value* v) {
    if (!v)
        return {};
    switch (v->type) {
        case formula::Value::Type::Empty:
            return {{}, value_element(prefix, "0")};
        case formula::Value::Type::Number:
            return {{}, value_element(prefix, exact_number(v->number).toLatin1())};
        case formula::Value::Type::Bool:
            return {"b", value_element(prefix, v->boolean ? "1" : "0")};
        case formula::Value::Type::Error:
            return {"e", value_element(prefix, xml_escape(v->text))};
        case formula::Value::Type::Text:
            return {"str", value_element(prefix, xml_escape(encode_office_escapes(v->text)))};
    }
    return {};
}

CellBody content_body(const QByteArray& prefix, const TypedCell& cell, const formula::Value* result, bool date1904) {
    switch (cell.kind) {
        case TypedCell::Kind::Empty:
            break;
        case TypedCell::Kind::Number: {
            const double shift = cell.counts_days && date1904 ? k1904Offset : 0;
            return {{}, value_element(prefix, exact_number(cell.number - shift).toLatin1())};
        }
        case TypedCell::Kind::Bool:
            return {"b", value_element(prefix, cell.boolean ? "1" : "0")};
        case TypedCell::Kind::Error:
            return {"e", value_element(prefix, xml_escape(cell.text))};
        case TypedCell::Kind::Text:
            return {"inlineStr", '<' + prefix + "is><" + prefix + "t xml:space=\"preserve\">" +
                                     xml_escape(encode_office_escapes(cell.text)) + "</" + prefix + "t></" + prefix +
                                     "is>"};
        case TypedCell::Kind::Formula: {
            CellBody body = result_body(prefix, result);
            body.inner.prepend('<' + prefix + "f>" + xml_escape(cell.text) + "</" + prefix + "f>");
            return body;
        }
    }
    return {};
}

struct CellChange {
    bool content = true; ///< false: the formula stays, only its stored result changes
    TypedCell cell;
    bool has_result = false;
    formula::Value result;
    const formula::Value* result_or_null() const { return has_result ? &result : nullptr; }
};

using RowChanges = QMap<int, CellChange>;   // by column
using SheetChanges = QMap<int, RowChanges>; // by row

/// One <c> element. `base` is the style the cell has, -1 = none. Empty when
/// nothing is left worth a cell.
QByteArray cell_element(const QByteArray& prefix, int row, int col, int base, const CellChange& change,
                        StyleTable& styles, bool date1904) {
    const CellBody body = content_body(prefix, change.cell, change.result_or_null(), date1904);
    const int style = body.inner.isEmpty() ? base : styles.for_cell(std::max(base, 0), change.cell);
    if (body.inner.isEmpty() && base < 0)
        return {};
    QByteArray out = '<' + prefix + "c r=\"" + cell_ref(row, col) + '"';
    if (style > 0 || base >= 0)
        out += " s=\"" + QByteArray::number(style) + '"';
    if (!body.type.isEmpty())
        out += " t=\"" + body.type + '"';
    if (body.inner.isEmpty())
        return out + "/>";
    return out + '>' + body.inner + "</" + prefix + "c>";
}

/// How the sheets of a new workbook look: indexes into the styles of kNewWorkbookStyles.
struct NewSheetLook {
    static constexpr int kHeading = 1;
    static constexpr int kLabel = 2;
    int heading_row = -1;
    int style(int row, int col, const TypedCell& cell) const {
        if (row == heading_row)
            return kHeading;
        return col == 0 && cell.kind == TypedCell::Kind::Text ? kLabel : -1;
    }
};

/// Copies a worksheet, replacing exactly the cells that change.
class SheetRewriter final : public SheetHandler {
  public:
    SheetRewriter(const QByteArray& xml, const SheetSurvey& survey, const SheetChanges& changes,
                  const QSet<int>& written_out, StyleTable& styles, bool date1904, const NewSheetLook* look = nullptr)
        : xml_(xml),
          survey_(survey),
          changes_(changes),
          written_out_(written_out),
          styles_(styles),
          date1904_(date1904),
          look_(look) {}

    QByteArray run() {
        walk_sheet(xml_, *this); // walked before, so it is known to be sound
        copy_to(xml_.size());
        return out_;
    }

    void outside(const XmlScan& scan, const XmlTag& t) override {
        Area now;
        if (t.closing || !scan.is(t, "dimension") || !read_area(scan.attr(t, "ref"), &now))
            return;
        Area grown = now;
        for (auto r = changes_.cbegin(); r != changes_.cend(); ++r) {
            for (auto c = r->cbegin(); c != r->cend(); ++c) {
                if (!adds(*c))
                    continue;
                grown.row1 = std::min(grown.row1, r.key());
                grown.row2 = std::max(grown.row2, r.key());
                grown.col1 = std::min(grown.col1, c.key());
                grown.col2 = std::max(grown.col2, c.key());
            }
        }
        if (area_ref(grown) != area_ref(now))
            replace(t.begin, t.end, with_attr(bytes(t), "ref", area_ref(grown)));
    }

    void data_begin(const XmlScan& scan, const XmlTag& open) override {
        prefix_ = scan.prefix(open);
        if (open.empty) {
            replace(open.begin, open.end, opened(bytes(open)));
            data_opened_ = true;
        }
    }

    void row_begin(const XmlScan& scan, const RowPart& row) override {
        write_rows_before(row.row, row.open.begin);
        row_ = row.row;
        pending_ = changes_.take(row.row);
        cells_inserted_ = false;
        row_opened_ = false;
        row_style_ = is_on(scan.attr(row.open, "customFormat")) ? scan.attr(row.open, "s").toInt() : -1;
        const bool number_it = !row.has_ref && (rows_inserted_ || !pending_.isEmpty());
        if (pending_.isEmpty() && !number_it)
            return;
        QByteArray open = bytes(row.open);
        if (number_it)
            open = with_attr(open, "r", QByteArray::number(row.row + 1));
        if (!pending_.isEmpty())
            open = without_attr(open, "spans"); // a hint about the columns in use, no longer true
        if (row.open.empty && std::any_of(pending_.cbegin(), pending_.cend(), adds)) {
            open = opened(open);
            row_opened_ = true;
        }
        replace(row.open.begin, row.open.end, open);
    }

    void cell(const XmlScan& scan, const CellPart& c) override {
        write_cells_before(c.col, c.open.begin);
        const QByteArray ref = cell_ref(c.row, c.col);
        const bool number_it = !c.has_ref && cells_inserted_;
        const bool write_out =
            c.has_f && scan.attr(c.f, "t") == "shared" && written_out_.contains(scan.attr(c.f, "si").toInt());
        const auto change = pending_.constFind(c.col);
        if (change != pending_.constEnd() && change->content) {
            const QByteArrayView s = scan.attr(c.open, "s");
            replace(c.open.begin, c.end,
                    cell_element(prefix_, c.row, c.col, s.isNull() ? -1 : s.toInt(), *change, styles_, date1904_));
            cells_inserted_ = true; // it may be gone, and the next cells may rely on its position
            pending_.remove(c.col);
            return;
        }
        const bool new_result = change != pending_.constEnd() && !c.open.empty;
        if (!new_result && !write_out) {
            if (number_it)
                replace(c.open.begin, c.open.end, with_attr(bytes(c.open), "r", ref));
            pending_.remove(c.col);
            return;
        }

        QByteArray open = bytes(c.open);
        if (number_it)
            open = with_attr(open, "r", ref);
        QByteArray formula;
        if (c.has_f)
            formula = write_out ? '<' + prefix_ + "f>" + xml_escape(written_out_text(scan, c)) + "</" + prefix_ + "f>"
                                : xml_.mid(c.f_all.begin, c.f_all.end - c.f_all.begin);
        if (!new_result) { // the same formula and value, no longer borrowed from another cell
            replace(c.open.begin, c.open.end, open);
            replace(c.f_all.begin, c.f_all.end, formula);
            return;
        }
        const CellBody body = result_body(prefix_, change->result_or_null());
        open = without_attr(without_attr(open, "t"), "vm");
        if (!body.type.isEmpty())
            open = with_attr(open, "t", body.type);
        replace(c.open.begin, c.end, open + formula + body.inner + "</" + prefix_ + "c>");
        pending_.remove(c.col);
    }

    void row_end(const XmlScan&, const RowPart&, const ByteSpan& close) override {
        write_cells_before(INT_MAX, close.begin);
        if (row_opened_)
            out_ += "</" + prefix_ + "row>";
    }

    void data_end(const XmlScan&, const ByteSpan& close) override {
        write_rows_before(INT_MAX, close.begin);
        if (data_opened_)
            out_ += "</" + prefix_ + "sheetData>";
    }

  private:
    static bool adds(const CellChange& c) { return c.content && c.cell.kind != TypedCell::Kind::Empty; }

    QByteArray bytes(const XmlTag& t) const { return xml_.mid(t.begin, t.end - t.begin); }

    void copy_to(qsizetype offset) {
        out_ += QByteArrayView(xml_).sliced(cursor_, offset - cursor_);
        cursor_ = offset;
    }

    void replace(qsizetype begin, qsizetype end, const QByteArray& with) {
        copy_to(begin);
        out_ += with;
        cursor_ = end;
    }

    QString written_out_text(const XmlScan& scan, const CellPart& c) const {
        const QString own = xml_text(xml_, c.f_text.begin, c.f_text.end).trimmed();
        if (!own.isEmpty())
            return own;
        const SheetSurvey::Master m = survey_.masters.value(scan.attr(c.f, "si").toInt());
        return shift_shared_formula(m.text, c.row - m.row, c.col - m.col);
    }

    QByteArray new_cell(int row, int col, int row_style, const CellChange& change) {
        const int style = look_            ? look_->style(row, col, change.cell)
                          : row_style >= 0 ? row_style
                                           : survey_.column_style(col);
        return cell_element(prefix_, row, col, style, change, styles_, date1904_);
    }

    void write_cells_before(int col, qsizetype offset) {
        while (!pending_.isEmpty() && pending_.firstKey() < col) {
            const int at = pending_.firstKey();
            const CellChange change = pending_.take(at);
            if (!adds(change))
                continue; // a result for a cell the file does not store
            copy_to(offset);
            out_ += new_cell(row_, at, row_style_, change);
            cells_inserted_ = true;
        }
    }

    void write_rows_before(int row, qsizetype offset) {
        while (!changes_.isEmpty() && changes_.firstKey() < row) {
            const int at = changes_.firstKey();
            const RowChanges cells = changes_.take(at);
            QByteArray inner;
            for (auto c = cells.cbegin(); c != cells.cend(); ++c)
                if (adds(*c))
                    inner += new_cell(at, c.key(), -1, *c);
            if (inner.isEmpty())
                continue;
            copy_to(offset);
            out_ += '<' + prefix_ + "row r=\"" + QByteArray::number(at + 1) + "\">" + inner + "</" + prefix_ + "row>";
            rows_inserted_ = true;
        }
    }

    const QByteArray& xml_;
    const SheetSurvey& survey_;
    SheetChanges changes_;
    const QSet<int>& written_out_;
    StyleTable& styles_;
    const bool date1904_;
    const NewSheetLook* look_;
    QByteArray out_;
    QByteArray prefix_;
    qsizetype cursor_ = 0;
    int row_ = 0;
    int row_style_ = -1;
    RowChanges pending_;
    bool rows_inserted_ = false;
    bool cells_inserted_ = false;
    bool row_opened_ = false;
    bool data_opened_ = false;
};

// ── Package parts ────────────────────────────────────────────────────────────

struct Root {
    XmlTag open;
    QByteArray prefix;
    qsizetype close = -1; // offset of the closing tag
    QByteArray main_namespace;
};

Root find_root(const QByteArray& xml) {
    Root root;
    XmlScan scan(xml);
    if (!scan.next(&root.open))
        return root;
    root.prefix = scan.prefix(root.open);
    root.main_namespace = root.prefix.isEmpty()
                              ? scan.attr(root.open, "xmlns").toByteArray()
                              : scan.attr(root.open, root.prefix.chopped(1).constData()).toByteArray(); // xmlns:x="…"
    root.close = root.open.empty ? -1 : scan.skip(root.open);
    return root;
}

/// Adds elements at the end of a part's root and drops others.
QByteArray edit_list(const QByteArray& xml, const QByteArray& added, const char* attribute, const QString& drop) {
    const Root root = find_root(xml);
    QVector<Splice> edits;
    XmlScan scan(xml, root.open.end);
    XmlTag t;
    while (!drop.isEmpty() && scan.next(&t)) {
        if (t.closing)
            continue;
        const qsizetype begin = t.begin;
        const bool match = scan.attr_text(t, attribute).compare(drop, Qt::CaseInsensitive) == 0;
        if (scan.skip(t) < 0)
            break;
        if (match)
            edits.append({begin, scan.position(), {}});
    }
    if (root.close >= 0 && !added.isEmpty())
        edits.append({root.close, root.close, added});
    return spliced(xml, edits);
}

const QByteArray kXmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const QByteArray kMainNamespace = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const QByteArray kRelationsBase = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";

/// For a workbook that came without a styles part.
const char* const kMinimalStyles =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<styleSheet xmlns=\"%NS%\"><fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
    "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/>"
    "</fill></fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
    "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
    "<cellXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/></cellXfs>"
    "</styleSheet>";

/// A workbook without sheets, for new_workbook() to fill.
QByteArray empty_workbook() {
    const QByteArray package = "http://schemas.openxmlformats.org/package/2006/";
    const QByteArray office = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
    ZipPackage zip;
    zip.set_part(QStringLiteral("[Content_Types].xml"),
                 kXmlHead + "<Types xmlns=\"" + package +
                     "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
                     "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                     "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" +
                     office +
                     "sheet.main+xml\"/>"
                     "<Override PartName=\"/xl/styles.xml\" ContentType=\"" +
                     office + "styles+xml\"/></Types>");
    zip.set_part(QStringLiteral("_rels/.rels"),
                 kXmlHead + "<Relationships xmlns=\"" + package + "relationships\"><Relationship Id=\"rId1\" Type=\"" +
                     kRelationsBase + "officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
    zip.set_part(QStringLiteral("xl/workbook.xml"), kXmlHead + "<workbook xmlns=\"" + kMainNamespace + "\" xmlns:r=\"" +
                                                        kRelationsBase.chopped(1) + "\"><sheets></sheets></workbook>");
    zip.set_part(QStringLiteral("xl/_rels/workbook.xml.rels"),
                 kXmlHead + "<Relationships xmlns=\"" + package + "relationships\"><Relationship Id=\"rId1\" Type=\"" +
                     kRelationsBase + "styles\" Target=\"styles.xml\"/></Relationships>");
    // The order of <cellXfs> is what NewSheetLook counts on.
    zip.set_part(
        QStringLiteral("xl/styles.xml"),
        kXmlHead + "<styleSheet xmlns=\"" + kMainNamespace + "\">" + kOwnLook +
            "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
            "<cellXfs count=\"3\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
            "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"1\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\" "
            "applyBorder=\"1\" applyAlignment=\"1\"><alignment horizontal=\"center\"/></xf>"
            "<xf numFmtId=\"0\" fontId=\"2\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/></cellXfs>"
            "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" "
            "builtinId=\"0\"/></cellStyles></styleSheet>");
    return zip.save();
}

/// The first row with content, when it starts with text.
int heading_row(const QVector<QVector<QString>>& cells) {
    for (int r = 0; r < cells.size(); ++r)
        for (const QString& text : cells[r])
            if (!text.trimmed().isEmpty())
                return read_typed_cell(text).kind == TypedCell::Kind::Text ? r : -1;
    return -1;
}

/// <cols>: every column as wide as its longest text, within reason.
QByteArray column_widths(const QVector<QVector<QString>>& cells) {
    QVector<int> widths;
    for (const QVector<QString>& row : cells) {
        if (widths.size() < row.size())
            widths.resize(row.size(), 10);
        for (int c = 0; c < row.size(); ++c)
            if (!row[c].isEmpty()) // a formula's text is much longer than its result
                widths[c] = std::max(widths[c], row[c].startsWith(QLatin1Char('='))
                                                    ? 12
                                                    : static_cast<int>(std::min<qsizetype>(row[c].size() + 2, 52)));
    }
    QByteArray out;
    for (int c = 0; c < widths.size(); ++c) {
        const QByteArray n = QByteArray::number(c + 1);
        out += "<col min=\"" + n + "\" max=\"" + n + "\" width=\"" + QByteArray::number(widths[c]) +
               "\" customWidth=\"1\"/>";
    }
    return out.isEmpty() ? out : "<cols>" + out + "</cols>";
}

bool same_meaning(const QString& typed, const QString& read) {
    if (typed == read)
        return true;
    const TypedCell a = read_typed_cell(typed);
    const TypedCell b = read_typed_cell(read);
    if (a.kind != b.kind)
        return false;
    switch (a.kind) {
        case TypedCell::Kind::Empty:
            return true;
        case TypedCell::Kind::Bool:
            return a.boolean == b.boolean;
        case TypedCell::Kind::Number: // the grid shows 15 digits of a number
            return std::fabs(a.number - b.number) <= std::max(std::fabs(a.number), std::fabs(b.number)) * 1e-14;
        case TypedCell::Kind::Error:
        case TypedCell::Kind::Text:
        case TypedCell::Kind::Formula:
            return a.text == b.text;
    }
    return false;
}

struct Difference {
    int row = 0;
    int col = 0;
    QString before;
    QString now;
};

QVector<Difference> differences(const QVector<QVector<QString>>& before, const QVector<QVector<QString>>& now) {
    QVector<Difference> out;
    const int rows = static_cast<int>(std::max(before.size(), now.size()));
    for (int r = 0; r < rows; ++r) {
        const qsizetype cols = std::max(r < before.size() ? before[r].size() : 0, r < now.size() ? now[r].size() : 0);
        for (int c = 0; c < cols; ++c) {
            const QString was = text_at(before, r, c);
            const QString is = text_at(now, r, c);
            if (was != is)
                out.append({r, c, was, is});
        }
    }
    return out;
}

} // namespace

bool excel_reads_formula(const QString& typed, const QStringList& sheet_names) {
    if (!formula::compile(typed).program)
        return false;
    const QString text = formula_for_file(typed);
    if (text.size() > 8192 || longest_text_literal(text) > 255) // Excel's limits
        return false;
    for (const FormulaWord& w : formula_words(text))
        if (w.kind == FormulaWord::Kind::Sheet &&
            !sheet_names.contains(unquoted_sheet_name(text.mid(w.pos, w.len)), Qt::CaseInsensitive))
            return false;
    return true;
}

QVector<CellAddress> cells_too_long(const QVector<GridSheet>& sheets) {
    QVector<CellAddress> out;
    for (const GridSheet& s : sheets)
        for (int r = 0; r < s.cells.size(); ++r)
            for (int c = 0; c < s.cells[r].size(); ++c)
                if (s.cells[r][c].size() > kMaxCellText && read_typed_cell(s.cells[r][c]).text.size() > kMaxCellText)
                    out.append({s.name, r, c});
    return out;
}

namespace {

/// `array_results`: by sheet, the cells array formulas fill. The file may have lost the numbers in
/// them, because a save drops results it cannot bring up to date; the grid still shows the old ones.
bool reads_back(const QByteArray& bytes, const QVector<GridSheet>& sheets, const ReadLimits& limits,
                const QVector<QVector<Area>>& array_results, QString* why) {
    auto fail = [why](const QString& reason) {
        if (why)
            *why = reason;
        return false;
    };
    ReadLimits wide = limits;
    for (const GridSheet& s : sheets) {
        wide.rows = std::max(wide.rows, static_cast<int>(s.cells.size()));
        for (const QVector<QString>& row : s.cells)
            wide.cols = std::max(wide.cols, static_cast<int>(row.size()));
    }
    const ReadBook book = read_workbook(bytes, wide);
    if (book.error != ReadError::None)
        return fail(QStringLiteral("it cannot be opened: %1").arg(book.detail));
    if (book.sheets.size() != sheets.size())
        return fail(QStringLiteral("%1 sheets instead of %2").arg(book.sheets.size()).arg(sheets.size()));
    for (qsizetype i = 0; i < sheets.size(); ++i) {
        if (book.sheets[i].name != sheets[i].name)
            return fail(QStringLiteral("sheet %1 is called %2").arg(sheets[i].name, book.sheets[i].name));
        const QVector<QVector<QString>>& read = book.sheets[i].cells;
        const QVector<QVector<QString>>& grid = sheets[i].cells;
        for (const Difference& d : differences(read, grid)) {
            if (d.now.isEmpty() && (d.row >= limits.rows || d.col >= limits.cols))
                continue; // was never loaded
            const QVector<Area> arrays = array_results.value(i);
            if (d.before.isEmpty() &&
                std::any_of(arrays.cbegin(), arrays.cend(), [&d](const Area& a) { return a.contains(d.row, d.col); }))
                continue;
            if (!same_meaning(d.now, d.before))
                return fail(
                    QStringLiteral("cell %1!%2 differs").arg(sheets[i].name, formula::cell_label(d.row, d.col)));
        }
    }
    return true;
}

} // namespace

bool reads_back_as(const QByteArray& bytes, const QVector<GridSheet>& sheets, const ReadLimits& limits, QString* why) {
    return reads_back(bytes, sheets, limits, {}, why);
}

bool is_legal_sheet_name(const QString& name) {
    if (name.trimmed().isEmpty() || name.size() > 31 || name.startsWith(QLatin1Char('\'')) ||
        name.endsWith(QLatin1Char('\'')) || name.compare(QLatin1String("History"), Qt::CaseInsensitive) == 0)
        return false; // Excel keeps "History" for itself
    return std::none_of(name.cbegin(), name.cend(),
                        [](QChar ch) { return ch < QLatin1Char(' ') || QStringLiteral("[]:*?/\\").contains(ch); });
}

QString legal_sheet_name(const QString& wanted, const QStringList& taken) {
    QString name = wanted;
    for (QChar& ch : name)
        if (ch < QLatin1Char(' ') || QStringLiteral("[]:*?/\\").contains(ch))
            ch = QLatin1Char('_');
    name = name.trimmed().left(31);
    while (name.startsWith(QLatin1Char('\'')))
        name.remove(0, 1);
    while (name.endsWith(QLatin1Char('\'')))
        name.chop(1);
    if (!is_legal_sheet_name(name))
        name = QStringLiteral("Sheet");
    QString candidate = name;
    for (int n = 2; taken.contains(candidate, Qt::CaseInsensitive); ++n) {
        const QString suffix = QStringLiteral("_%1").arg(n);
        candidate = name.left(31 - suffix.size()) + suffix;
    }
    return candidate;
}

namespace {

constexpr qsizetype kMaxSheetRows = 1048576;
constexpr qsizetype kMaxSheetColumns = 16384;

PatchResult save_sheets(const WorkbookFile& file, const QVector<GridSheet>& sheets, bool new_file) {
    PatchResult result;
    QSet<QPair<int, QString>> reported;
    auto refuse = [&](PatchProblem problem, const QString& sheet = {}, int row = -1, int col = -1) {
        result.changed = true;
        const QPair<int, QString> key(static_cast<int>(problem), sheet);
        if (reported.contains(key))
            return; // the first cell of each kind is enough to explain it
        reported.insert(key);
        result.issues.append({problem, {sheet, row, col}});
    };

    for (const GridSheet& s : sheets)
        if (s.cells.size() > kMaxSheetRows ||
            std::any_of(s.cells.cbegin(), s.cells.cend(),
                        [](const QVector<QString>& row) { return row.size() > kMaxSheetColumns; }))
            refuse(PatchProblem::SheetTooLarge, s.name);
    for (const CellAddress& a : cells_too_long(sheets))
        refuse(PatchProblem::TextTooLong, a.sheet, a.row, a.col);
    if (!result.issues.isEmpty())
        return result;

    ZipPackage zip;
    WorkbookMap map;
    if (zip.load(file.bytes) != ZipError::None || map_workbook(zip, &map, nullptr) != ReadError::None) {
        refuse(PatchProblem::Layout);
        return result;
    }
    QVector<WorkbookMap::Sheet> old;
    for (const WorkbookMap::Sheet& s : map.sheets)
        if (s.worksheet)
            old.append(s);
    if (old.size() != file.text.size()) {
        refuse(PatchProblem::Layout);
        return result;
    }
    const int old_count = static_cast<int>(old.size());

    // ── Which sheet is which ─────────────────────────────────────────────────
    QVector<int> grid_of(old_count, -1);
    QVector<int> added;
    int last_source = -1;
    for (int g = 0; g < sheets.size(); ++g) {
        const int source = sheets[g].source;
        if (source < 0 || source >= old_count || grid_of[source] >= 0) {
            added.append(g);
            continue;
        }
        grid_of[source] = g;
        if (source < last_source || !added.isEmpty())
            refuse(PatchProblem::SheetsReordered);
        last_source = source;
        if (sheets[g].name != old[source].name)
            refuse(PatchProblem::SheetRenamed, old[source].name);
    }
    QVector<QVector<Difference>> diffs(old_count);
    bool any = !added.isEmpty();
    for (int s = 0; s < old_count; ++s) {
        if (grid_of[s] < 0) {
            refuse(PatchProblem::SheetRemoved, old[s].name);
            continue;
        }
        diffs[s] = differences(file.text[s], sheets[grid_of[s]].cells);
        any = any || !diffs[s].isEmpty();
        if (!diffs[s].isEmpty() && sheets[grid_of[s]].moved)
            refuse(PatchProblem::CellsMoved, old[s].name);
    }
    if (!any && result.issues.isEmpty())
        return result;
    result.changed = true;
    for (const QString& name : zip.names())
        if (name.startsWith(QLatin1String("_xmlsignatures/"), Qt::CaseInsensitive))
            refuse(PatchProblem::Signed);
    if (!result.issues.isEmpty())
        return result;

    // ── What is in the file ──────────────────────────────────────────────────
    References references;
    for (const WorkbookMap::Sheet& s : old)
        references.sheets << s.name;
    for (const int g : added)
        references.sheets << sheets[g].name;
    QVector<SheetSurvey> surveys(old_count);
    QVector<QVector<Area>> array_results(old_count);
    for (int s = 0; s < old_count; ++s) {
        const SheetSurvey& survey = surveys[s];
        const bool sound = surveys[s].read(zip.part(old[s].part));
        if (!sound || (!diffs[s].isEmpty() && (survey.walk.irregular || !survey.walk.has_data || !survey.utf8))) {
            refuse(PatchProblem::Layout, old[s].name);
            continue;
        }
        QVector<Area>& arrays = array_results[s];
        for (const SheetSurvey::FormulaCell& f : survey.formulas)
            if (!f.fills.single())
                arrays.append(f.fills);
        QVector<Area> headings;
        QVector<Area> pivots;
        for (const Relationship& r : read_relationships(zip, old[s].part)) {
            if (r.external || (r.type != QLatin1String("table") && r.type != QLatin1String("pivotTable")))
                continue;
            const QByteArray xml = xml_as_utf8(zip.part(r.target));
            XmlScan scan(xml);
            XmlTag t;
            Area a;
            if (r.type == QLatin1String("table")) {
                if (!scan.next(&t) || !read_area(scan.attr(t, "ref"), &a)) {
                    refuse(PatchProblem::Layout, old[s].name);
                    continue;
                }
                references.add_table(scan.attr_text(t, "displayName"), {s, a});
                const QByteArrayView heading_rows = scan.attr(t, "headerRowCount");
                if (heading_rows.isNull() || heading_rows.toInt() > 0)
                    headings.append({a.row1, a.col1, a.row1, a.col2});
                if (scan.attr(t, "totalsRowCount").toInt() > 0)
                    headings.append({a.row2, a.col1, a.row2, a.col2});
                continue;
            }
            while (scan.next(&t)) {
                if (!scan.is(t, "location") || !read_area(scan.attr(t, "ref"), &a))
                    continue;
                // Page filters sit above the table, one blank row away.
                const int pages = scan.attr(t, "rowPageCount").toInt();
                pivots.append({pages > 0 ? std::max(0, a.row1 - pages - 1) : a.row1, a.col1, a.row2, a.col2});
                break;
            }
        }
        for (const Difference& d : diffs[s]) {
            auto inside = [&d](const Area& a) { return a.contains(d.row, d.col); };
            if (std::any_of(arrays.cbegin(), arrays.cend(), inside))
                refuse(PatchProblem::ArrayFormula, old[s].name, d.row, d.col);
            if (std::any_of(headings.cbegin(), headings.cend(), inside))
                refuse(PatchProblem::TableHeading, old[s].name, d.row, d.col);
            if (std::any_of(pivots.cbegin(), pivots.cend(), inside))
                refuse(PatchProblem::PivotTable, old[s].name, d.row, d.col);
            for (const Area& m : survey.merged)
                if (!d.now.isEmpty() && inside(m) && (d.row != m.row1 || d.col != m.col1))
                    refuse(PatchProblem::MergedCell, old[s].name, d.row, d.col);
            if (file.truncated.value(s) && (d.row >= file.limits.rows || d.col >= file.limits.cols))
                refuse(PatchProblem::BeyondLoaded, old[s].name, d.row, d.col);
        }
    }
    if (!result.issues.isEmpty())
        return result;

    const QByteArray workbook_xml = xml_as_utf8(zip.part(map.workbook_part));
    {
        XmlScan scan(workbook_xml);
        XmlTag t;
        while (scan.next(&t)) {
            if (t.closing || t.empty || !scan.is(t, "definedName"))
                continue;
            const QString name = scan.attr_text(t, "name");
            const qsizetype close = scan.skip(t);
            if (close >= 0)
                references.add_name(name, xml_text(workbook_xml, t.end, close));
        }
    }

    // ── What the grid holds now, and which stored results that outdates ──────
    struct NodeSource {
        int sheet = 0; // of the new workbook: the file's sheets, then the added ones
        int row = 0;
        int col = 0;
        bool typed = false;      // new or changed text
        bool has_result = false; // in the file
    };
    QHash<QString, QString> known; // formulas the engine cannot read but the file proves Excel can
    QVector<NodeSource> sources;
    Dependents dependents;
    QSet<CellId> changed_cells;
    QVector<const GridSheet*> grid;
    for (int s = 0; s < old_count; ++s)
        grid.append(&sheets[grid_of[s]]);
    for (const int g : added)
        grid.append(&sheets[g]);
    for (int s = 0; s < old_count; ++s) {
        for (const Difference& d : diffs[s])
            changed_cells.insert(cell_id(s, d.row, d.col));
        for (const SheetSurvey::FormulaCell& f : surveys[s].formulas) {
            const QString typed_form = QLatin1Char('=') + formula_from_file(f.text);
            if (!f.data_table && !known.contains(typed_form) && !formula::compile(typed_form).program)
                known.insert(typed_form, f.text);
            if (changed_cells.contains(cell_id(s, f.row, f.col)))
                continue;
            Dependents::Node node = references.node(s, f.fills, f.text);
            node.anything = node.anything || f.data_table; // works through other cells while it runs
            dependents.nodes.append(node);
            sources.append({s, f.row, f.col, false, f.has_result});
        }
    }
    auto add_typed = [&](int s, int row, int col, const QString& text) {
        if (!text.startsWith(QLatin1Char('=')))
            return;
        dependents.nodes.append(references.node(s, {row, col, row, col}, text.mid(1)));
        sources.append({s, row, col, true, false});
    };
    for (int s = 0; s < old_count; ++s)
        for (const Difference& d : diffs[s])
            add_typed(s, d.row, d.col, d.now);
    for (int s = old_count; s < grid.size(); ++s)
        for (int r = 0; r < grid[s]->cells.size(); ++r)
            for (int c = 0; c < grid[s]->cells[r].size(); ++c)
                add_typed(s, r, c, grid[s]->cells[r][c]);
    dependents.index(static_cast<int>(grid.size()));

    QVector<bool> outdated = dependents.reached(changed_cells);
    QSet<CellId> unknown_cells; // results the grid cannot vouch for
    QVector<bool> unknown(outdated.size(), false);
    for (int n = 0; n < sources.size(); ++n) {
        outdated[n] = outdated[n] || sources[n].typed;
        if (!outdated[n] && sources[n].has_result)
            continue;
        const NodeSource& src = sources[n];
        const Dependents::Node& node = dependents.nodes[n];
        const auto it = grid[src.sheet]->results.constFind(sheet_cell_key(src.row, src.col));
        // A 1904 workbook counts days from another start than the grid does.
        unknown[n] =
            map.date1904 || !node.fills.single() || it == grid[src.sheet]->results.constEnd() || !is_certain(*it);
        if (!unknown[n])
            continue;
        for (int r = node.fills.row1; r <= node.fills.row2; ++r)
            for (int c = node.fills.col1; c <= node.fills.col2; ++c)
                unknown_cells.insert(cell_id(node.sheet, r, c));
    }
    const QVector<bool> misled = dependents.reached(unknown_cells);

    // ── The changes, sheet by sheet ──────────────────────────────────────────
    QVector<SheetChanges> changes(grid.size());
    QVector<GridSheet> expected; // what the new file has to read back as
    for (const GridSheet* s : grid)
        expected.append(*s);
    auto expect = [&expected](int s, int row, int col, const QString& text) {
        QVector<QVector<QString>>& cells = expected[s].cells;
        if (row < cells.size() && col < cells[row].size())
            cells[row][col] = text;
    };
    auto typed_change = [&](int s, int row, int col, const QString& text) {
        CellChange change;
        change.cell = read_typed_cell(text);
        if (change.cell.kind != TypedCell::Kind::Formula)
            return change;
        const qint64 key = sheet_cell_key(row, col);
        const auto stored = grid[s]->stand_ins.constFind(key);
        const bool has_stored = stored != grid[s]->stand_ins.constEnd();
        if (const auto it = known.constFind(text.trimmed()); it != known.constEnd()) {
            change.cell.text = *it;
            return change;
        }
        // A new file has no tables or names for a formula to use, and no array formulas.
        const bool works = excel_reads_formula(text, references.sheets) &&
                           !(new_file && (grid[s]->stored_only.contains(key) ||
                                          (has_stored && !formula_reads(text.mid(1)).names.isEmpty())));
        if (works) {
            if (grid[s]->dates.contains(key)) {
                change.cell.format = QStringLiteral("yyyy-mm-dd");
                change.cell.format_kind = NumberKind::DateTime;
            }
        } else if (has_stored) {
            change.cell = read_typed_cell(*stored);
            result.formulas_as_values.append({grid[s]->name, row, col});
            expect(s, row, col, *stored);
        } else {
            change.cell = {};
            change.cell.kind = TypedCell::Kind::Text;
            change.cell.text = text;
            result.formulas_as_text.append({grid[s]->name, row, col});
            expect(s, row, col, QLatin1Char('\'') + text);
        }
        return change;
    };
    for (int s = 0; s < old_count; ++s)
        for (const Difference& d : diffs[s])
            changes[s][d.row].insert(d.col, typed_change(s, d.row, d.col, d.now));
    for (int s = old_count; s < grid.size(); ++s)
        for (int r = 0; r < grid[s]->cells.size(); ++r)
            for (int c = 0; c < grid[s]->cells[r].size(); ++c)
                if (!grid[s]->cells[r][c].isEmpty())
                    changes[s][r].insert(c, typed_change(s, r, c, grid[s]->cells[r][c]));
    for (int n = 0; n < sources.size(); ++n) {
        if (!outdated[n])
            continue;
        const NodeSource& src = sources[n];
        const bool certain = !unknown[n] && !misled[n];
        const formula::Value value =
            certain ? grid[src.sheet]->results.value(sheet_cell_key(src.row, src.col)) : formula::Value();
        if (src.typed) {
            CellChange& change = changes[src.sheet][src.row][src.col];
            change.has_result = certain;
            change.result = value;
            result.left_to_excel += !certain && change.cell.kind == TypedCell::Kind::Formula ? 1 : 0;
            continue;
        }
        result.left_to_excel += certain ? 0 : 1;
        const Area fills = dependents.nodes[n].fills;
        for (int r = fills.row1; r <= fills.row2; ++r) {
            for (int c = fills.col1; c <= fills.col2; ++c) {
                CellChange change;
                change.content = false;
                change.has_result = certain;
                change.result = value;
                changes[src.sheet][r].insert(c, change);
            }
        }
    }

    // ── Write the parts ──────────────────────────────────────────────────────
    const Root workbook_root = find_root(workbook_xml);
    QByteArray styles_xml = map.styles_part.isEmpty() ? QByteArray() : xml_as_utf8(zip.part(map.styles_part));
    const bool styles_missing = styles_xml.isEmpty();
    if (styles_missing)
        styles_xml = QByteArray(kMinimalStyles).replace("%NS%", workbook_root.main_namespace);
    StyleTable styles(styles_xml);
    QStringList touched;
    for (int s = 0; s < old_count; ++s) {
        if (changes[s].isEmpty())
            continue;
        QSet<int> written_out; // shared formulas whose first cell, which holds the text, changes
        for (auto m = surveys[s].masters.cbegin(); m != surveys[s].masters.cend(); ++m)
            if (changed_cells.contains(cell_id(s, m->row, m->col)))
                written_out.insert(m.key());
        const QByteArray xml = xml_as_utf8(zip.part(old[s].part));
        SheetRewriter writer(xml, surveys[s], changes[s], written_out, styles, map.date1904);
        zip.set_part(old[s].part, writer.run());
        touched << old[s].part;
    }

    // New sheets go behind the others.
    const QString workbook_rels = rels_part_of(map.workbook_part);
    const QByteArray rels_xml = xml_as_utf8(zip.part(workbook_rels));
    const Root rels_root = find_root(rels_xml);
    const QString types_part = QStringLiteral("[Content_Types].xml");
    const QByteArray types_xml = xml_as_utf8(zip.part(types_part));
    const Root types_root = find_root(types_xml);
    QByteArray new_rels;
    QByteArray new_types;
    QByteArray new_tabs;
    QString relation_base; // "http://…/relationships/", which differs between the two flavours of the format
    QString sheet_type;
    QSet<QString> relation_ids;
    {
        XmlScan scan(rels_xml);
        XmlTag t;
        while (scan.next(&t)) {
            relation_ids.insert(scan.attr_text(t, "Id"));
            const QString type = scan.attr_text(t, "Type");
            if (type.endsWith(QLatin1String("/worksheet")) || type.endsWith(QLatin1String("/styles")))
                relation_base = type.left(type.lastIndexOf(QLatin1Char('/')) + 1);
        }
    }
    auto new_relation = [&](const char* type, const QString& target) {
        int n = 1;
        while (relation_ids.contains(QStringLiteral("rId%1").arg(n)))
            ++n;
        const QString id = QStringLiteral("rId%1").arg(n);
        relation_ids.insert(id);
        new_rels += '<' + rels_root.prefix + "Relationship Id=\"" + id.toLatin1() + "\" Type=\"" +
                    xml_escape(relation_base) + type + "\" Target=\"" + xml_escape(QLatin1Char('/') + target) + "\"/>";
        return id.toLatin1();
    };
    auto new_type = [&](const QString& part, const char* type) {
        new_types += '<' + types_root.prefix + "Override PartName=\"" + xml_escape(QLatin1Char('/') + part) +
                     "\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml." + type + "\"/>";
    };
    if (!added.isEmpty()) {
        int sheet_id = 1;
        QByteArray tab_prefix;
        QByteArray id_attribute = "r:id";
        XmlScan scan(workbook_xml);
        XmlTag t;
        while (scan.next(&t)) {
            if (t.closing || !scan.is(t, "sheet"))
                continue;
            sheet_id = std::max(sheet_id, scan.attr(t, "sheetId").toInt() + 1);
            tab_prefix = scan.prefix(t);
            const QByteArray bytes = workbook_xml.mid(t.begin, t.end - t.begin);
            if (const qsizetype colon = bytes.indexOf(":id="); colon > 0) { // the prefix need not be "r"
                const qsizetype space = bytes.lastIndexOf(' ', colon);
                id_attribute = bytes.mid(space + 1, colon + 3 - space - 1);
            }
        }
        const QString folder = old.isEmpty()
                                   ? QStringLiteral("xl/worksheets/")
                                   : old.first().part.left(old.first().part.lastIndexOf(QLatin1Char('/')) + 1);
        int number = 1;
        for (int s = old_count; s < grid.size(); ++s) {
            QString part;
            do {
                part = folder + QStringLiteral("sheet%1.xml").arg(number++);
            } while (zip.contains(part));
            const QByteArray empty = kXmlHead + "<worksheet xmlns=\"" + workbook_root.main_namespace + "\">" +
                                     (new_file ? column_widths(grid[s]->cells) : QByteArray()) +
                                     "<sheetData/></worksheet>";
            const SheetSurvey blank;
            const QSet<int> none;
            const NewSheetLook look{heading_row(grid[s]->cells)};
            SheetRewriter writer(empty, blank, changes[s], none, styles, map.date1904, new_file ? &look : nullptr);
            zip.set_part(part, writer.run());
            touched << part;
            new_type(part, "worksheet+xml");
            new_tabs += '<' + tab_prefix + "sheet name=\"" + xml_escape(grid[s]->name) + "\" sheetId=\"" +
                        QByteArray::number(sheet_id++) + "\" " + id_attribute + "=\"" +
                        new_relation("worksheet", part) + "\"/>";
        }
    }
    if (styles.failed()) {
        refuse(PatchProblem::Layout);
        return result;
    }
    if (styles.changed()) {
        const QString part = styles_missing ? QStringLiteral("xl/styles.xml") : map.styles_part;
        zip.set_part(part, styles.xml());
        touched << part;
        if (styles_missing) {
            new_relation("styles", part);
            new_type(part, "styles+xml");
        }
    }

    // Excel works every formula out again when it opens the file, and rebuilds the
    // list of formula cells, which would no longer match.
    bool formulas_differ = false;
    for (const QVector<Difference>& list : diffs)
        for (const Difference& d : list)
            formulas_differ =
                formulas_differ || d.before.startsWith(QLatin1Char('=')) || d.now.startsWith(QLatin1Char('='));
    for (const NodeSource& src : sources)
        formulas_differ = formulas_differ || src.typed;
    const bool drop_chain = formulas_differ && !map.calc_chain_part.isEmpty();
    if (drop_chain)
        zip.remove_part(map.calc_chain_part);

    QVector<Splice> edits;
    {
        XmlScan scan(workbook_xml, workbook_root.open.end);
        XmlTag t;
        XmlTag calc;
        qsizetype after = -1; // where <calcPr> belongs
        while (scan.next(&t) && !t.closing) {
            const XmlTag child = t;
            const qsizetype close = scan.skip(child);
            if (close < 0)
                break;
            if (scan.is(child, "calcPr"))
                calc = child;
            for (const char* name : {"sheets", "functionGroups", "externalReferences", "definedNames"})
                if (scan.is(child, name))
                    after = scan.position();
            if (scan.is(child, "sheets") && !new_tabs.isEmpty())
                edits.append({close, close, new_tabs});
        }
        if (!sources.isEmpty()) {
            if (calc.end > 0)
                edits.append({calc.begin, calc.end,
                              with_attr(workbook_xml.mid(calc.begin, calc.end - calc.begin), "fullCalcOnLoad", "1")});
            else if (after >= 0)
                edits.append({after, after, '<' + workbook_root.prefix + "calcPr fullCalcOnLoad=\"1\"/>"});
        }
    }
    if (!edits.isEmpty()) {
        zip.set_part(map.workbook_part, spliced(workbook_xml, edits));
        touched << map.workbook_part;
    }
    if (!new_rels.isEmpty() || drop_chain) {
        QString chain_id;
        for (const Relationship& r : read_relationships(zip, map.workbook_part))
            if (drop_chain && r.type == QLatin1String("calcChain"))
                chain_id = r.id;
        zip.set_part(workbook_rels, edit_list(rels_xml, new_rels, "Id", chain_id));
        zip.set_part(types_part, edit_list(types_xml, new_types, "PartName",
                                           drop_chain ? QLatin1Char('/') + map.calc_chain_part : QString()));
        touched << workbook_rels << types_part;
    }

    // ── Check before anyone relies on it ─────────────────────────────────────
    for (const QString& part : touched) {
        if (!xml_well_formed(zip.part(part))) {
            refuse(PatchProblem::ReadBack, part);
            return result;
        }
    }
    const QByteArray bytes = zip.save();
    QString why;
    if (bytes.isEmpty() || !reads_back(bytes, expected, file.limits, array_results, &why)) {
        refuse(PatchProblem::ReadBack, why);
        return result;
    }
    result.bytes = bytes;
    for (const GridSheet& s : expected)
        result.text.append(s.cells);
    return result;
}

} // namespace

PatchResult patch_workbook(const WorkbookFile& file, const QVector<GridSheet>& sheets) {
    return save_sheets(file, sheets, false);
}

PatchResult new_workbook(const QVector<GridSheet>& sheets, bool stand_ins_hold) {
    QVector<GridSheet> added = sheets;
    for (GridSheet& s : added) {
        s.source = -1;
        for (auto it = s.stand_ins.cbegin(); stand_ins_hold && it != s.stand_ins.cend(); ++it)
            if (!s.results.contains(it.key()))
                s.results.insert(it.key(), formula::literal_value(it.value()));
    }
    WorkbookFile blank;
    blank.bytes = empty_workbook();
    return save_sheets(blank, added, true);
}

} // namespace fincept::screens::xlsx
