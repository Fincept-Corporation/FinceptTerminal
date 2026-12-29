// src/screens/excel/XlsxFormula.cpp
#include "screens/excel/XlsxFormula.h"

#include "screens/excel/FormulaEngine.h"

#include <QHash>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace fincept::screens::xlsx {

namespace {

constexpr int kSheetRows = 1048576;
constexpr int kSheetCols = 16384;

bool is_word_char(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('.') || c == QLatin1Char('$') ||
           c == QLatin1Char('\\') || c == QLatin1Char('?');
}

bool is_digit(QChar c) {
    return c.unicode() >= '0' && c.unicode() <= '9';
}

bool is_letter(QChar c) {
    const ushort u = c.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

struct RefWord {
    enum class Shape { None, Cell, Column, Row };
    Shape shape = Shape::None;
    int row = 0; // 0-based
    int col = 0;
    bool abs_row = false;
    bool abs_col = false;
};

/// "$AB$12" / "AB" / "$12"; None when the word is no reference on Excel's grid.
RefWord read_ref(QStringView w) {
    RefWord r;
    qsizetype i = 0;
    const qsizetype n = w.size();
    bool first_dollar = false;
    if (i < n && w[i] == QLatin1Char('$')) {
        first_dollar = true;
        ++i;
    }
    const qsizetype letters = i;
    while (i < n && is_letter(w[i]))
        ++i;
    const QStringView col = w.sliced(letters, i - letters);
    bool second_dollar = false;
    if (!col.isEmpty() && i < n && w[i] == QLatin1Char('$')) {
        second_dollar = true;
        ++i;
    }
    const qsizetype digits = i;
    while (i < n && is_digit(w[i]))
        ++i;
    const QStringView row = w.sliced(digits, i - digits);
    if (i != n || (col.isEmpty() && row.isEmpty()) || (second_dollar && row.isEmpty()))
        return r;

    if (!col.isEmpty()) {
        r.col = formula::column_index(col.toString());
        if (r.col < 0)
            return r;
        r.abs_col = first_dollar;
    }
    if (!row.isEmpty()) {
        bool ok = false;
        const int number = row.toInt(&ok);
        if (!ok || number < 1 || number > kSheetRows)
            return r;
        r.row = number - 1;
        r.abs_row = col.isEmpty() ? first_dollar : second_dollar;
    }
    r.shape = row.isEmpty() ? RefWord::Shape::Column : col.isEmpty() ? RefWord::Shape::Row : RefWord::Shape::Cell;
    return r;
}

QString ref_text(const RefWord& r) {
    QString out;
    if (r.shape != RefWord::Shape::Row)
        out += (r.abs_col ? QStringLiteral("$") : QString()) + formula::column_label(r.col);
    if (r.shape != RefWord::Shape::Column)
        out += (r.abs_row ? QStringLiteral("$") : QString()) + QString::number(r.row + 1);
    return out;
}

/// One past the closing quote of the literal that opens at `i` (doubled quotes stay inside).
qsizetype skip_quoted(const QString& s, qsizetype i) {
    const QChar quote = s[i];
    for (++i; i < s.size(); ++i) {
        if (s[i] != quote)
            continue;
        if (i + 1 < s.size() && s[i + 1] == quote)
            ++i;
        else
            return i + 1;
    }
    return s.size();
}

/// One past the bracket that closes the one at `i`. Inside a structured reference an
/// apostrophe escapes the next character.
qsizetype skip_brackets(const QString& s, qsizetype i) {
    int depth = 0;
    for (; i < s.size(); ++i) {
        if (s[i] == QLatin1Char('\''))
            ++i;
        else if (s[i] == QLatin1Char('['))
            ++depth;
        else if (s[i] == QLatin1Char(']') && --depth == 0)
            return i + 1;
    }
    return s.size();
}

/// Functions Excel stores with a prefix because they are newer than the 2007 file
/// format. Without it Excel shows #NAME? until the cell is entered again.
const QHash<QString, QString>& prefixed_functions() {
    static const QHash<QString, QString> table = []() {
        QHash<QString, QString> t;
        const char* const plain =
            "ACOT ACOTH AGGREGATE ANCHORARRAY ARABIC ARRAYTOTEXT BASE BETA.DIST BETA.INV BINOM.DIST BINOM.DIST.RANGE "
            "BINOM.INV "
            "BITAND BITLSHIFT BITOR BITRSHIFT BITXOR CEILING.MATH CEILING.PRECISE CHISQ.DIST CHISQ.DIST.RT CHISQ.INV "
            "CHISQ.INV.RT CHISQ.TEST CHOOSECOLS CHOOSEROWS COMBINA CONCAT CONFIDENCE.NORM CONFIDENCE.T COT COTH "
            "COVARIANCE.P COVARIANCE.S CSC CSCH DAYS DECIMAL DROP ERF.PRECISE ERFC.PRECISE EXPAND EXPON.DIST F.DIST "
            "F.DIST.RT F.INV F.INV.RT F.TEST FLOOR.MATH FLOOR.PRECISE FORECAST.ETS FORECAST.ETS.CONFINT "
            "FORECAST.ETS.SEASONALITY FORECAST.ETS.STAT FORECAST.LINEAR FORMULATEXT GAMMA GAMMA.DIST GAMMA.INV "
            "GAMMALN.PRECISE GAUSS HSTACK HYPGEOM.DIST IFNA IFS IMCOSH IMCOT IMCSC IMCSCH IMSEC IMSECH IMSINH IMTAN "
            "ISFORMULA ISOWEEKNUM LOGNORM.DIST LOGNORM.INV MAXIFS MINIFS MODE.MULT MODE.SNGL MUNIT NEGBINOM.DIST "
            "NORM.DIST NORM.INV NORM.S.DIST NORM.S.INV NUMBERVALUE PDURATION PERCENTILE.EXC PERCENTILE.INC "
            "PERCENTRANK.EXC PERCENTRANK.INC PERMUTATIONA PHI POISSON.DIST QUARTILE.EXC QUARTILE.INC RANDARRAY "
            "RANK.AVG "
            "RANK.EQ RRI SEC SECH SEQUENCE SHEET SHEETS SINGLE SKEW.P SORTBY STDEV.P STDEV.S SWITCH T.DIST T.DIST.2T "
            "T.DIST.RT T.INV T.INV.2T T.TEST TAKE TEXTAFTER TEXTBEFORE TEXTJOIN TEXTSPLIT TOCOL TOROW UNICHAR UNICODE "
            "UNIQUE VALUETOTEXT VAR.P VAR.S VSTACK WEIBULL.DIST WRAPCOLS WRAPROWS XLOOKUP XMATCH XOR Z.TEST";
        for (const QString& name : QString::fromLatin1(plain).split(QLatin1Char(' ')))
            t.insert(name, QStringLiteral("_xlfn.") + name);
        for (const QString& name : {QStringLiteral("FILTER"), QStringLiteral("SORT")})
            t.insert(name, QStringLiteral("_xlfn._xlws.") + name);
        return t;
    }();
    return table;
}

struct CallArgs {
    qsizetype close = -1; // offset of the matching ')'
    int separators = 0;   // at the call's own level
    bool empty = true;    // nothing but blanks between the parentheses
};

CallArgs scan_call(const QString& s, qsizetype open) {
    CallArgs a;
    int depth = 0;
    int braces = 0;
    for (qsizetype i = open; i < s.size();) {
        const QChar c = s[i];
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            a.empty = false;
            i = skip_quoted(s, i);
            continue;
        }
        if (c == QLatin1Char('[')) {
            a.empty = false;
            i = skip_brackets(s, i);
            continue;
        }
        if (c == QLatin1Char('(')) {
            if (depth++ > 0)
                a.empty = false;
        } else if (c == QLatin1Char(')')) {
            if (--depth == 0) {
                a.close = i;
                return a;
            }
        } else if (c == QLatin1Char('{')) {
            ++braces;
            a.empty = false;
        } else if (c == QLatin1Char('}')) {
            --braces;
        } else if ((c == QLatin1Char(',') || c == QLatin1Char(';')) && depth == 1 && braces == 0) {
            ++a.separators;
            a.empty = false;
        } else if (!c.isSpace()) {
            a.empty = false;
        }
        ++i;
    }
    return a;
}

/// Semicolons between arguments become commas; those inside {array;constants} stay.
QString with_comma_separators(const QString& s) {
    QString out = s;
    int braces = 0;
    for (qsizetype i = 0; i < out.size();) {
        const QChar c = out[i];
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            i = skip_quoted(out, i);
            continue;
        }
        if (c == QLatin1Char('[')) {
            i = skip_brackets(out, i);
            continue;
        }
        if (c == QLatin1Char('{'))
            ++braces;
        else if (c == QLatin1Char('}'))
            --braces;
        else if (c == QLatin1Char(';') && braces == 0)
            out[i] = QLatin1Char(',');
        ++i;
    }
    return out;
}

} // namespace

QVector<FormulaWord> formula_words(const QString& f) {
    QVector<FormulaWord> words;
    QVector<RefWord> refs; // parallel to `words`
    const qsizetype n = f.size();
    for (qsizetype i = 0; i < n;) {
        const QChar c = f[i];
        if (c == QLatin1Char('"')) {
            i = skip_quoted(f, i);
            continue;
        }
        if (c == QLatin1Char('\'')) {
            const qsizetype end = skip_quoted(f, i);
            if (end < n && f[end] == QLatin1Char('!')) {
                words.push_back({FormulaWord::Kind::Sheet, i, end - i});
                refs.push_back({});
            }
            i = end;
            continue;
        }
        if (c == QLatin1Char('[')) {
            i = skip_brackets(f, i);
            continue;
        }
        if (c == QLatin1Char('#')) { // an error code ("#REF!", "#N/A"), or the spill mark after a cell
            ++i;
            while (i < n && (is_letter(f[i]) || (is_digit(f[i]) && f[i - 1] == QLatin1Char('/')) ||
                             (f[i] == QLatin1Char('/') && is_letter(f[i - 1]))))
                ++i;
            if (i < n && (f[i] == QLatin1Char('!') || f[i] == QLatin1Char('?')))
                ++i;
            continue;
        }
        if (!is_word_char(c)) {
            ++i;
            continue;
        }
        const qsizetype start = i;
        while (i < n && is_word_char(f[i]))
            ++i;
        FormulaWord w;
        w.pos = start;
        w.len = i - start;
        const RefWord ref = read_ref(QStringView(f).sliced(start, w.len));
        qsizetype next = i;
        while (next < n && f[next].isSpace())
            ++next;
        if (i < n && f[i] == QLatin1Char('!')) {
            w.kind = FormulaWord::Kind::Sheet;
        } else if (next < n && f[next] == QLatin1Char('(') && !is_digit(c)) {
            w.kind = FormulaWord::Kind::Function;
        } else if (ref.shape == RefWord::Shape::Cell) {
            w.kind = FormulaWord::Kind::Cell;
        } else if (is_digit(c) || c == QLatin1Char('.')) {
            if (ref.shape != RefWord::Shape::Row)
                continue;                     // a number such as 1.5 or 2E5
            w.kind = FormulaWord::Kind::Name; // a plain integer: a row only next to ':' (below)
        }
        words.push_back(w);
        refs.push_back(ref);
    }

    // "A:C", "1:3" and "Sheet1:Sheet3!" are recognised by their neighbour.
    auto joined = [&](qsizetype a) {
        const qsizetype end = words[a].pos + words[a].len;
        return a + 1 < words.size() && words[a + 1].pos == end + 1 && f[end] == QLatin1Char(':');
    };
    for (qsizetype i = words.size() - 2; i >= 0; --i)
        if (joined(i) && words[i + 1].kind == FormulaWord::Kind::Sheet &&
            (words[i].pos == 0 || f[words[i].pos - 1] != QLatin1Char('!'))) // not Sheet1!A1:Sheet1!B2
            words[i].kind = FormulaWord::Kind::Sheet;
    for (qsizetype i = 0; i + 1 < words.size(); ++i) {
        if (!joined(i) || words[i].kind == FormulaWord::Kind::Sheet || refs[i].shape != refs[i + 1].shape)
            continue;
        if (refs[i].shape == RefWord::Shape::Column)
            words[i].kind = words[i + 1].kind = FormulaWord::Kind::Column;
        else if (refs[i].shape == RefWord::Shape::Row)
            words[i].kind = words[i + 1].kind = FormulaWord::Kind::Row;
    }

    // Integers that are no row reference are numbers, not words.
    QVector<FormulaWord> out;
    out.reserve(words.size());
    for (const FormulaWord& w : words)
        if (w.kind != FormulaWord::Kind::Name || !is_digit(f[w.pos]))
            out.push_back(w);
    return out;
}

QString shift_shared_formula(const QString& formula, int rows, int cols) {
    if (rows == 0 && cols == 0)
        return formula;
    QString out;
    out.reserve(formula.size() + 8);
    qsizetype cursor = 0;
    for (const FormulaWord& w : formula_words(formula)) {
        if (w.kind != FormulaWord::Kind::Cell && w.kind != FormulaWord::Kind::Column &&
            w.kind != FormulaWord::Kind::Row)
            continue;
        RefWord r = read_ref(QStringView(formula).sliced(w.pos, w.len));
        if (!r.abs_row)
            r.row = ((r.row + rows) % kSheetRows + kSheetRows) % kSheetRows;
        if (!r.abs_col)
            r.col = ((r.col + cols) % kSheetCols + kSheetCols) % kSheetCols;
        out += QStringView(formula).sliced(cursor, w.pos - cursor);
        out += ref_text(r);
        cursor = w.pos + w.len;
    }
    out += QStringView(formula).sliced(cursor);
    return out;
}

QString formula_from_file(const QString& stored) {
    if (!stored.contains(QLatin1String("_xl"), Qt::CaseInsensitive))
        return stored;
    QString out;
    qsizetype cursor = 0;
    for (const FormulaWord& w : formula_words(stored)) {
        if (w.kind != FormulaWord::Kind::Function)
            continue;
        qsizetype skip = 0;
        for (const QString& prefix : {QStringLiteral("_xlfn."), QStringLiteral("_xlws.")})
            if (QStringView(stored).sliced(w.pos + skip, w.len - skip).startsWith(prefix, Qt::CaseInsensitive))
                skip += prefix.size();
        if (skip == 0)
            continue;
        out += QStringView(stored).sliced(cursor, w.pos - cursor);
        cursor = w.pos + skip;
    }
    out += QStringView(stored).sliced(cursor);
    return out;
}

QString formula_for_file(const QString& typed) {
    QString body = typed.trimmed();
    if (body.startsWith(QLatin1Char('=')))
        body = body.mid(1).trimmed();
    body = with_comma_separators(body);

    static const QSet<QString> known = []() {
        const QStringList names = formula::supported_functions();
        return QSet<QString>(names.cbegin(), names.cend());
    }();

    struct Edit {
        qsizetype pos;
        qsizetype len;
        QString text;
    };
    QVector<Edit> edits; // in order of position
    auto add = [&edits](qsizetype pos, qsizetype len, const QString& text) {
        qsizetype at = edits.size();
        while (at > 0 && edits[at - 1].pos > pos)
            --at;
        edits.insert(at, Edit{pos, len, text});
    };
    for (const FormulaWord& w : formula_words(body)) {
        const QString word = body.mid(w.pos, w.len);
        switch (w.kind) {
            case FormulaWord::Kind::Function: {
                const QString upper = word.toUpper();
                QString name = upper == QLatin1String("AVG") ? QStringLiteral("AVERAGE") : upper;
                if (const auto it = prefixed_functions().constFind(name); it != prefixed_functions().constEnd())
                    name = it.value();
                else if (!known.contains(upper))
                    name = word; // a macro or a function not known here: exactly as typed
                if (name != word)
                    add(w.pos, w.len, name);
                // The grid accepts these without their last argument, Excel does not.
                const bool rounds = upper == QLatin1String("ROUND") || upper == QLatin1String("ROUNDUP") ||
                                    upper == QLatin1String("ROUNDDOWN");
                if (rounds || upper == QLatin1String("IF")) {
                    const CallArgs args = scan_call(body, body.indexOf(QLatin1Char('('), w.pos + w.len));
                    if (args.close >= 0 && args.separators == 0 && !args.empty)
                        add(args.close, 0, rounds ? QStringLiteral(",0") : QStringLiteral(",TRUE"));
                }
                break;
            }
            case FormulaWord::Kind::Cell:
            case FormulaWord::Kind::Column:
                if (word != word.toUpper())
                    add(w.pos, w.len, word.toUpper());
                break;
            case FormulaWord::Kind::Sheet:
                // An unquoted sheet name that reads as a cell ("Q1") must be quoted.
                if (!word.startsWith(QLatin1Char('\'')) && read_ref(word).shape != RefWord::Shape::None &&
                    w.pos + w.len < body.size() && body[w.pos + w.len] == QLatin1Char('!') &&
                    (w.pos == 0 || body[w.pos - 1] != QLatin1Char(':')))
                    add(w.pos, w.len, QLatin1Char('\'') + word + QLatin1Char('\''));
                break;
            case FormulaWord::Kind::Name:
                if (word != word.toUpper() && (word.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0 ||
                                               word.compare(QLatin1String("FALSE"), Qt::CaseInsensitive) == 0))
                    add(w.pos, w.len, word.toUpper());
                break;
            case FormulaWord::Kind::Row:
                break;
        }
    }

    QString out;
    qsizetype cursor = 0;
    for (const Edit& e : edits) {
        out += QStringView(body).sliced(cursor, e.pos - cursor);
        out += e.text;
        cursor = e.pos + e.len;
    }
    out += QStringView(body).sliced(cursor);
    return out;
}

QString unquoted_sheet_name(const QString& text) {
    if (text.size() < 2 || !text.startsWith(QLatin1Char('\'')) || !text.endsWith(QLatin1Char('\'')))
        return text;
    return text.mid(1, text.size() - 2).replace(QLatin1String("''"), QLatin1String("'"));
}

qsizetype longest_text_literal(const QString& f) {
    qsizetype longest = 0;
    for (qsizetype i = 0; i < f.size();) {
        if (f[i] == QLatin1Char('[')) {
            i = skip_brackets(f, i);
        } else if (f[i] == QLatin1Char('"') || f[i] == QLatin1Char('\'')) {
            const qsizetype end = skip_quoted(f, i);
            if (f[i] == QLatin1Char('"')) {
                const QStringView inside = QStringView(f).sliced(i + 1, std::max<qsizetype>(0, end - i - 2));
                longest = std::max(longest, inside.size() - inside.count(QLatin1String("\"\"")));
            }
            i = end;
        } else {
            ++i;
        }
    }
    return longest;
}

FormulaReads formula_reads(const QString& f) {
    FormulaReads out;
    const QVector<FormulaWord> words = formula_words(f);
    const auto end_of = [](const FormulaWord& w) { return w.pos + w.len; };
    const auto at = [&f](qsizetype i) { return i >= 0 && i < f.size() ? f[i] : QChar(); };

    int ranges = 0; // colons that sit between two halves of one reference
    for (qsizetype i = 0; i < words.size(); ++i) {
        FormulaWord w = words[i];
        QString sheet;
        QString last_sheet;
        bool elsewhere = false; // in another workbook
        if (w.kind == FormulaWord::Kind::Sheet) {
            elsewhere = at(w.pos - 1) == QLatin1Char(']');
            sheet = unquoted_sheet_name(f.mid(w.pos, w.len));
            if (at(end_of(w)) == QLatin1Char(':') && i + 1 < words.size()) { // Sheet1:Sheet3!A1
                ++ranges;
                w = words[++i];
                last_sheet = unquoted_sheet_name(f.mid(w.pos, w.len));
            } else if (sheet.contains(QLatin1Char('['))) { // '[Book.xlsx]Sheet'!A1
                elsewhere = true;
            } else if (const qsizetype colon = sheet.indexOf(QLatin1Char(':')); colon > 0) { // 'Jan 1:Mar 1'!A1
                last_sheet = sheet.mid(colon + 1);
                sheet.truncate(colon);
            }
            if (i + 1 >= words.size() || words[i + 1].pos != end_of(w) + 1)
                continue; // Sheet1!#REF!
            w = words[++i];
        } else if (at(w.pos - 1) == QLatin1Char('!')) { // [1]!Name
            elsewhere = true;
        }

        const QString word = f.mid(w.pos, w.len);
        if (w.kind == FormulaWord::Kind::Function) {
            const QString name = formula_from_file(word + QLatin1Char('(')).chopped(1).toUpper();
            out.anything = out.anything || name == QLatin1String("INDIRECT") || name == QLatin1String("OFFSET");
            continue;
        }
        if (w.kind == FormulaWord::Kind::Name) {
            if (!elsewhere && word.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) != 0 &&
                word.compare(QLatin1String("FALSE"), Qt::CaseInsensitive) != 0)
                out.names << word;
            continue;
        }
        if (w.kind == FormulaWord::Kind::Sheet)
            continue;

        const RefWord first = read_ref(QStringView(f).sliced(w.pos, w.len));
        RefWord second = first;
        if (at(end_of(w)) == QLatin1Char(':') && i + 1 < words.size() && words[i + 1].kind == w.kind &&
            words[i + 1].pos == end_of(w) + 1) {
            ++ranges;
            ++i;
            second = read_ref(QStringView(f).sliced(words[i].pos, words[i].len));
        }
        if (elsewhere)
            continue;
        FormulaReads::Area a;
        a.sheet = sheet;
        a.last_sheet = last_sheet;
        a.row1 = std::min(first.row, second.row);
        a.row2 = first.shape == RefWord::Shape::Column ? kSheetRows - 1 : std::max(first.row, second.row);
        a.col1 = std::min(first.col, second.col);
        a.col2 = first.shape == RefWord::Shape::Row ? kSheetCols - 1 : std::max(first.col, second.col);
        out.areas << a;
    }

    // Any other colon joins results: A1:INDEX(B:B,5), Sheet1!A1:Sheet1!B2.
    for (qsizetype i = 0; i < f.size();) {
        const QChar c = f[i];
        if (c == QLatin1Char('"') || c == QLatin1Char('\''))
            i = skip_quoted(f, i);
        else if (c == QLatin1Char('['))
            i = skip_brackets(f, i);
        else {
            if (c == QLatin1Char(':'))
                --ranges;
            ++i;
        }
    }
    out.anything = out.anything || ranges < 0;
    return out;
}

} // namespace fincept::screens::xlsx
