#include "services/workflow/ExpressionEngine.h"

#include "services/workflow/Extensions.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace fincept::workflow {

namespace {

// ── File-unique helpers (this TU is compiled in unity batches) ─────────────

constexpr int kExprEngMaxDepth = 64;
// More than any condition a person writes; bounds the recursion over a long `a + b + c ...`.
constexpr size_t kExprEngMaxTokens = 1000;
constexpr size_t kExprEngMaxNamePieces = 32;

using ExprEngTruth = ExpressionEngine::Truth;

struct ExprEngText {
    Q_DECLARE_TR_FUNCTIONS(ExpressionEngine)
};

// "No such key / index", or no result — distinct from a JSON null that IS present in the data.
QJsonValue expr_eng_undefined() {
    return QJsonValue(QJsonValue::Undefined);
}

bool expr_eng_is_quoted(const QString& t) {
    return t.size() >= 2 && ((t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"'))) ||
                             (t.startsWith(QLatin1Char('\'')) && t.endsWith(QLatin1Char('\''))));
}

bool expr_eng_is_ascii_digit(QChar c) {
    const ushort u = c.unicode();
    return u >= '0' && u <= '9';
}

bool expr_eng_is_ident_start(QChar c) {
    return c.isLetter() || c == QLatin1Char('_');
}

bool expr_eng_is_ident_cont(QChar c) {
    return c.isLetterOrNumber() || c.isMark() || c == QLatin1Char('_');
}

// Directly after a letter or digit a quote is an apostrophe (McDonald's, 6'2), not the start of quoted text.
bool expr_eng_opens_quote(const QString& s, qsizetype i) {
    return (s[i] == QLatin1Char('"') || s[i] == QLatin1Char('\'')) && (i == 0 || !expr_eng_is_ident_cont(s[i - 1]));
}

// Strip a single outer ={{ ... }} or {{ ... }} wrapper (for conditions). `={{price}} > {{target}}` has two pairs:
// there only the '=' goes, and each pair stays a group of its own.
QString expr_eng_strip_wrapper(const QString& expression) {
    QString expr = expression.trimmed();
    if (expr.startsWith(QLatin1String("={{")))
        expr = expr.mid(1);
    if (expr.startsWith(QLatin1String("{{")) && expr.size() >= 4 &&
        expr.indexOf(QLatin1String("}}")) == expr.size() - 2)
        expr = expr.mid(2, expr.size() - 4).trimmed();
    return expr;
}

// Split `s` at every top-level `sep` — i.e. not inside quotes, (), [] or {}.
QStringList expr_eng_split_top(const QString& s, QChar sep) {
    QStringList parts;
    QString cur;
    int depth = 0;
    QChar quote;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (!quote.isNull()) {
            cur += c;
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (expr_eng_opens_quote(s, i)) {
            quote = c;
            cur += c;
        } else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) {
            ++depth;
            cur += c;
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            if (depth > 0)
                --depth;
            cur += c;
        } else if (c == sep && depth == 0) {
            parts << cur;
            cur.clear();
        } else {
            cur += c;
        }
    }
    parts << cur;
    return parts;
}

// Splits `name(argument)`. The last ')' must be the one that closes the first '(': `sum() / abs(x)` is no call.
bool expr_eng_split_call(const QString& seg, QString* name, QString* arg) {
    const qsizetype open = seg.indexOf(QLatin1Char('('));
    if (open <= 0 || !seg.endsWith(QLatin1Char(')')))
        return false;
    *name = seg.left(open).trimmed();
    if (name->isEmpty() || !expr_eng_is_ident_start(name->at(0)) ||
        !std::all_of(name->cbegin(), name->cend(), expr_eng_is_ident_cont))
        return false;
    int depth = 0;
    QChar quote;
    for (qsizetype i = open; i < seg.size(); ++i) {
        const QChar c = seg[i];
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (expr_eng_opens_quote(seg, i)) {
            quote = c;
        } else if (c == QLatin1Char('(')) {
            ++depth;
        } else if (c == QLatin1Char(')') && --depth == 0) {
            *arg = seg.mid(open + 1, seg.size() - open - 2).trimmed();
            return i == seg.size() - 1;
        }
    }
    return false;
}

// One lookup step: object key, or array index (negative counts from the end).
QJsonValue expr_eng_lookup(const QJsonValue& v, const QString& key) {
    if (v.isObject())
        return v.toObject().value(key);
    if (v.isArray()) {
        bool ok = false;
        qsizetype idx = key.toInt(&ok);
        const QJsonArray arr = v.toArray();
        if (ok && idx < 0)
            idx += arr.size();
        if (ok && idx >= 0 && idx < arr.size())
            return arr.at(idx);
    }
    return expr_eng_undefined();
}

// Numbers, and strings that are plainly numeric ("12.5", "-3"), count as numbers.
bool expr_eng_to_number(const QJsonValue& v, double* out) {
    const std::optional<double> d = number_of(v);
    if (d)
        *out = *d;
    return d.has_value();
}

QJsonValue expr_eng_lookup_value(const QJsonValue& target, const QJsonValue& key) {
    if (target.isArray()) {
        double d = 0.0;
        if (!expr_eng_to_number(key, &d) || std::floor(d) != d)
            return expr_eng_undefined();
        const QJsonArray arr = target.toArray();
        const double size = static_cast<double>(arr.size());
        if (d < -size || d >= size)
            return expr_eng_undefined();
        return arr.at(static_cast<qsizetype>(d < 0 ? d + size : d));
    }
    if (target.isObject()) {
        if (key.isString())
            return target.toObject().value(key.toString());
        if (key.isDouble())
            return target.toObject().value(ExpressionEngine::number_to_string(key.toDouble()));
    }
    return expr_eng_undefined();
}

// Nothing to work with: absent, null, or a failed calculation's NaN / infinity.
bool expr_eng_no_value(const QJsonValue& v) {
    return v.isNull() || v.isUndefined() || (v.isDouble() && !std::isfinite(v.toDouble()));
}

bool expr_eng_truthy(const QJsonValue& v) {
    if (expr_eng_no_value(v))
        return false;
    if (v.isBool())
        return v.toBool();
    if (v.isDouble())
        return v.toDouble() != 0.0;
    if (v.isString())
        return !v.toString().isEmpty() && v.toString() != QLatin1String("false");
    return true;
}

ExprEngTruth expr_eng_truth(bool b) {
    return b ? ExprEngTruth::True : ExprEngTruth::False;
}

// Numeric when both are numbers, exact text otherwise.
bool expr_eng_equal(const QJsonValue& l, const QJsonValue& r) {
    double a = 0.0;
    double b = 0.0;
    if (expr_eng_to_number(l, &a) && expr_eng_to_number(r, &b))
        return a == b;
    if (l.isBool() && r.isBool())
        return l.toBool() == r.toBool();
    return ExpressionEngine::value_to_string(l) == ExpressionEngine::value_to_string(r);
}

// A date, a date-time ("2024-06-01", "2024-06-01 09:30", ISO with an offset) or a time of day
// ("09:30"): text whose order is known. `out` is comparable only between two of one kind.
enum class ExprEngClock { None, Date, Time };
ExprEngClock expr_eng_clock(const QJsonValue& v, qint64* out) {
    if (!v.isString())
        return ExprEngClock::None;
    static const QRegularExpression date_re(
        QStringLiteral(R"(^\d{4}-\d{2}-\d{2}([T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}:?\d{2})?)?$)"));
    static const QRegularExpression time_re(QStringLiteral(R"(^(\d{1,2}):(\d{2})(?::(\d{2}))?$)"));
    const QString s = v.toString().trimmed();
    if (date_re.match(s).hasMatch()) {
        QDateTime dt = s.size() == 10 ? QDateTime(QDate::fromString(s, Qt::ISODate), QTime(0, 0), QTimeZone::UTC)
                                      : QDateTime::fromString(s, Qt::ISODate);
        if (dt.timeSpec() == Qt::LocalTime)
            dt.setTimeZone(QTimeZone::UTC); // no offset given: read both sides alike
        if (!dt.isValid())
            return ExprEngClock::None;
        *out = dt.toMSecsSinceEpoch();
        return ExprEngClock::Date;
    }
    if (const QRegularExpressionMatch m = time_re.match(s); m.hasMatch()) {
        const QTime t(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
        if (!t.isValid())
            return ExprEngClock::None;
        *out = t.msecsSinceStartOfDay();
        return ExprEngClock::Time;
    }
    return ExprEngClock::None;
}

// ── Function registry (free calls backed by Extensions.h) ──────────────────

struct ExprEngFuncSpec {
    const char* name;
    int min_args;
    int max_args; // -1 = variadic (at least min_args)
};

const ExprEngFuncSpec* expr_eng_find_func(const QString& name) {
    static constexpr ExprEngFuncSpec kFuncs[] = {
        // Number / math
        {"abs", 1, 1},
        {"round", 1, 2},
        {"floor", 1, 1},
        {"ceil", 1, 1},
        {"clamp", 3, 3},
        {"sqrt", 1, 1},
        {"pow", 2, 2},
        {"min", 1, -1},
        {"max", 1, -1},
        {"sum", 1, -1},
        {"calculateReturn", 2, 2},
        {"formatCurrency", 1, 2},
        {"formatPercent", 1, 2},
        // Array
        {"first", 1, 1},
        {"last", 1, 1},
        {"average", 1, 2},
        {"avg", 1, 2},
        {"unique", 1, 2},
        {"pluck", 2, 2},
        {"returns", 1, 1},
        {"volatility", 1, 2}, // periods per year: 252 when left out
        {"filterBy", 3, 3},
        {"sortBy", 2, 3},
        // String
        {"toLower", 1, 1},
        {"lower", 1, 1},
        {"toUpper", 1, 1},
        {"upper", 1, 1},
        {"trim", 1, 1},
        {"split", 2, 2},
        {"replace", 3, 3},
        {"contains", 2, 2},
        {"startsWith", 2, 2},
        {"endsWith", 2, 2},
        {"isTicker", 1, 1},
        {"toSymbol", 1, 1},
        // General / object
        {"length", 1, 1},
        {"len", 1, 1},
        {"isEmpty", 1, 1},
        {"keys", 1, 1},
        {"values", 1, 1},
        {"hasField", 2, 2},
        {"merge", 2, 2},
    };
    for (const auto& spec : kFuncs) {
        if (name == QLatin1String(spec.name))
            return &spec;
    }
    return nullptr;
}

// The helpers written after a dot: prices.sum(), headline.contains(rate cut).
struct ExprEngHelperSpec {
    const char* name;
    int min_args;
    int max_args;   // -1 = more are ignored, as they always were
    bool plain_arg; // the argument is text as written, with or without quotes
};

const ExprEngHelperSpec* expr_eng_find_helper(const QString& name) {
    static constexpr ExprEngHelperSpec kHelpers[] = {
        // Array
        {"first", 0, -1, false},
        {"last", 0, -1, false},
        {"isEmpty", 0, -1, false},
        {"length", 0, -1, false},
        {"sum", 0, -1, true},
        {"min", 0, -1, true},
        {"max", 0, -1, true},
        {"average", 0, -1, true},
        {"returns", 0, -1, false},
        {"volatility", 0, -1, false},
        {"unique", 0, -1, true},
        {"pluck", 1, -1, true},
        {"filterBy", 2, 2, false},
        {"sortBy", 1, 2, false},
        // String
        {"toLower", 0, -1, false},
        {"toUpper", 0, -1, false},
        {"trim", 0, -1, false},
        {"isTicker", 0, -1, false},
        {"toSymbol", 0, -1, false},
        {"contains", 1, -1, true},
        {"startsWith", 1, -1, true},
        {"endsWith", 1, -1, true},
        {"split", 1, 1, false},
        {"replace", 2, 2, false},
        // Number
        {"round", 0, -1, false},
        {"floor", 0, -1, false},
        {"ceil", 0, -1, false},
        {"abs", 0, -1, false},
        {"clamp", 2, 2, false},
        {"formatCurrency", 0, -1, true},
        {"formatPercent", 0, -1, false},
        // Object
        {"keys", 0, -1, false},
        {"values", 0, -1, false},
        {"hasField", 1, -1, true},
    };
    for (const auto& spec : kHelpers) {
        if (name == QLatin1String(spec.name))
            return &spec;
    }
    return nullptr;
}

QJsonValue expr_eng_finite_or_undefined(const std::optional<double>& d) {
    if (!d || !std::isfinite(*d))
        return expr_eng_undefined();
    return *d == 0.0 ? 0.0 : *d;
}

// The items whose `field` equals `wanted`, by the same rule as `==`; null asks for the items without a value.
QJsonArray expr_eng_filter(const QJsonArray& items, const QString& field, const QJsonValue& wanted) {
    QJsonArray out;
    for (const auto& item : items) {
        const QJsonValue v = item.toObject().value(field);
        const bool nothing = expr_eng_no_value(v);
        if (nothing || expr_eng_no_value(wanted) ? nothing == expr_eng_no_value(wanted) : expr_eng_equal(v, wanted))
            out.append(item);
    }
    return out;
}

QJsonValue expr_eng_eval_func(const QString& name, const std::vector<QJsonValue>& args) {
    const auto num = [&](size_t i) { return i < args.size() ? number_of(args[i]) : std::nullopt; };
    const auto text = [&](size_t i) {
        return i < args.size() ? ExpressionEngine::value_to_string(args[i]) : QString();
    };
    // Two functions ask whether something is there, so a missing value is an answer for them.
    if (name == QLatin1String("isEmpty")) {
        if (args[0].isArray())
            return ArrayExt::is_empty(args[0].toArray());
        if (args[0].isString())
            return StringExt::is_empty(args[0].toString());
        if (args[0].isObject())
            return ObjectExt::is_empty(args[0].toObject());
        return expr_eng_no_value(args[0]);
    }
    if (name == QLatin1String("hasField"))
        return args[0].isObject() && !expr_eng_no_value(args[1]) && ObjectExt::has_field(args[0].toObject(), text(1));

    // Every other one has no result without its arguments: contains(headline, 'x') is not "no" when there is no
    // headline, or its negation would be a "yes".
    for (size_t i = 0; i < args.size(); ++i) {
        const bool null_wanted = i == 2 && args[i].isNull() && name == QLatin1String("filterBy");
        if (expr_eng_no_value(args[i]) && !null_wanted)
            return expr_eng_undefined();
    }

    // Number / math
    if (name == QLatin1String("abs"))
        return expr_eng_finite_or_undefined(num(0) ? std::optional(NumberExt::abs(*num(0))) : std::nullopt);
    if (name == QLatin1String("round") || name == QLatin1String("formatPercent")) {
        const std::optional<double> decimals = args.size() >= 2 ? num(1) : std::optional<double>(2.0);
        if (!num(0) || !decimals)
            return expr_eng_undefined();
        const int places = static_cast<int>(std::clamp(*decimals, -15.0, 15.0));
        if (name == QLatin1String("round"))
            return expr_eng_finite_or_undefined(NumberExt::round(*num(0), places));
        return NumberExt::format_percent(*num(0), places);
    }
    if (name == QLatin1String("floor"))
        return expr_eng_finite_or_undefined(num(0) ? std::optional(NumberExt::floor(*num(0))) : std::nullopt);
    if (name == QLatin1String("ceil"))
        return expr_eng_finite_or_undefined(num(0) ? std::optional(NumberExt::ceil(*num(0))) : std::nullopt);
    if (name == QLatin1String("clamp")) {
        if (!num(0) || !num(1) || !num(2))
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(NumberExt::clamp(*num(0), *num(1), *num(2)));
    }
    if (name == QLatin1String("sqrt"))
        return expr_eng_finite_or_undefined(num(0) ? std::optional(std::sqrt(*num(0))) : std::nullopt);
    if (name == QLatin1String("pow"))
        return expr_eng_finite_or_undefined(num(0) && num(1) ? std::optional(std::pow(*num(0), *num(1)))
                                                             : std::nullopt);
    if (name == QLatin1String("calculateReturn"))
        return expr_eng_finite_or_undefined(num(0) && num(1) ? NumberExt::calculate_return(*num(0), *num(1))
                                                             : std::nullopt);
    if (name == QLatin1String("formatCurrency"))
        return num(0) ? QJsonValue(NumberExt::format_currency(*num(0), text(1))) : expr_eng_undefined();

    // Variadic numeric or array aggregates: min / max / sum
    if (name == QLatin1String("min") || name == QLatin1String("max") || name == QLatin1String("sum")) {
        QJsonArray values;
        QString field;
        if (args[0].isArray()) {
            values = args[0].toArray();
            field = text(1);
        } else {
            for (size_t i = 0; i < args.size(); ++i) {
                if (!num(i))
                    return expr_eng_undefined();
                values.append(*num(i));
            }
        }
        return expr_eng_finite_or_undefined(name == QLatin1String("min")   ? ArrayExt::min(values, field)
                                            : name == QLatin1String("max") ? ArrayExt::max(values, field)
                                                                           : ArrayExt::sum(values, field));
    }

    // Array
    if (args[0].isArray()) {
        const QJsonArray arr = args[0].toArray();
        if (name == QLatin1String("first"))
            return ArrayExt::first(arr);
        if (name == QLatin1String("last"))
            return ArrayExt::last(arr);
        if (name == QLatin1String("average") || name == QLatin1String("avg"))
            return expr_eng_finite_or_undefined(ArrayExt::average(arr, text(1)));
        if (name == QLatin1String("unique"))
            return QJsonValue(ArrayExt::unique(arr, text(1)));
        if (name == QLatin1String("pluck"))
            return QJsonValue(ArrayExt::pluck(arr, text(1)));
        if (name == QLatin1String("returns"))
            return QJsonValue(ArrayExt::returns(arr));
        if (name == QLatin1String("volatility"))
            return expr_eng_finite_or_undefined(ArrayExt::volatility(arr, num(1).value_or(252.0)));
        if (name == QLatin1String("filterBy"))
            return QJsonValue(expr_eng_filter(arr, text(1), args[2]));
        if (name == QLatin1String("sortBy"))
            return QJsonValue(ArrayExt::sort_by(arr, text(1), args.size() < 3 || expr_eng_truthy(args[2])));
        if (name == QLatin1String("contains"))
            return std::any_of(arr.cbegin(), arr.cend(),
                               [&](const QJsonValue& item) { return expr_eng_equal(item, args[1]); });
        if (name == QLatin1String("length") || name == QLatin1String("len"))
            return ArrayExt::length(arr);
        return expr_eng_undefined();
    }

    // Object
    if (args[0].isObject()) {
        const QJsonObject obj = args[0].toObject();
        if (name == QLatin1String("length") || name == QLatin1String("len"))
            return static_cast<int>(obj.size());
        if (name == QLatin1String("keys"))
            return QJsonValue(QJsonArray::fromStringList(ObjectExt::keys(obj)));
        if (name == QLatin1String("values"))
            return QJsonValue(ObjectExt::values(obj));
        if (name == QLatin1String("merge") && args[1].isObject())
            return QJsonValue(ObjectExt::merge(obj, args[1].toObject()));
        return expr_eng_undefined();
    }

    // String (a number or true/false is taken as the text it shows as)
    const QString s = text(0);
    if (name == QLatin1String("toLower") || name == QLatin1String("lower"))
        return StringExt::to_lower(s);
    if (name == QLatin1String("toUpper") || name == QLatin1String("upper"))
        return StringExt::to_upper(s);
    if (name == QLatin1String("trim"))
        return StringExt::trim(s);
    if (name == QLatin1String("split"))
        return QJsonValue(QJsonArray::fromStringList(StringExt::split(s, text(1))));
    if (name == QLatin1String("replace"))
        return StringExt::replace(s, text(1), text(2));
    if (name == QLatin1String("contains"))
        return StringExt::contains(s, text(1));
    if (name == QLatin1String("startsWith"))
        return StringExt::starts_with(s, text(1));
    if (name == QLatin1String("endsWith"))
        return StringExt::ends_with(s, text(1));
    if (name == QLatin1String("isTicker"))
        return StringExt::is_ticker(s);
    if (name == QLatin1String("toSymbol"))
        return StringExt::to_symbol(s);
    if ((name == QLatin1String("length") || name == QLatin1String("len")) && args[0].isString())
        return StringExt::length(s);
    return expr_eng_undefined();
}

// ── Lexer ──────────────────────────────────────────────────────────────────

enum class ExprEngTokKind {
    End,
    Number,
    String,
    Stamp, // 2026-12-28, 2026-12-28 09:30, 09:31
    Ident,
    Bool,
    Null,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Dot,
    Comma,
    OpenBrace2,  // {{
    CloseBrace2, // }}
    Plus,
    Minus,
    Star,
    Slash,
    Bang,
    AndAnd,
    OrOr,
    EqEq, // == or lone =
    NotEq,
    Gt,
    Lt,
    Ge,
    Le,
    Other, // ^ % & : # ... — has no meaning of its own, but names and plain text contain it (^NSEI, S&P 500)
};

struct ExprEngToken {
    ExprEngTokKind kind = ExprEngTokKind::End;
    QString text;      // as written; a String's between its quotes, a $name's without the $
    QString unescaped; // String: with \n, \t and \\ read as escapes
    double number = 0.0;
    bool boolean = false;
    bool from_dollar = false;
    qsizetype start = 0; // place in the source: [start, end)
    qsizetype end = 0;
};

// Reads the quoted text that starts at tok->start. False when it is never closed.
bool expr_eng_read_quoted(const QString& input, ExprEngToken* tok) {
    const qsizetype n = input.size();
    const QChar quote = input[tok->start];
    // `"C:\dir\"`: a backslash in front of the quote that ends the text is only a backslash.
    const auto text_ends_after = [&](qsizetype at) {
        while (at < n && input[at].isSpace())
            ++at;
        const QString next = input.mid(at, 2);
        return at >= n || next == QLatin1String("&&") || next == QLatin1String("||") ||
               (QStringLiteral(")],=!<>").contains(next[0]) && input.indexOf(quote, at) < 0);
    };
    qsizetype i = tok->start + 1;
    while (i < n) {
        const QChar c = input[i];
        if (c == QLatin1Char('\\') && i + 1 < n && !(input[i + 1] == quote && text_ends_after(i + 2))) {
            const QChar esc = input[i + 1];
            const bool line = esc == QLatin1Char('n');
            const bool tab = esc == QLatin1Char('t');
            const bool ret = esc == QLatin1Char('r');
            const bool plain = esc == QLatin1Char('\\') || esc == QLatin1Char('"') || esc == QLatin1Char('\'');
            tok->unescaped += line    ? QStringLiteral("\n")
                              : tab   ? QStringLiteral("\t")
                              : ret   ? QStringLiteral("\r")
                              : plain ? QString(esc)
                                      : input.mid(i, 2);
            tok->text += esc == quote ? QString(esc) : input.mid(i, 2);
            i += 2;
            continue;
        }
        // Inside 'O'Brien' the second quote is an apostrophe: nothing that can follow quoted text is a letter.
        if (c == quote && !(i + 1 < n && expr_eng_is_ident_cont(input[i + 1]))) {
            tok->end = i + 1;
            return true;
        }
        tok->unescaped += c;
        tok->text += c;
        ++i;
    }
    return false;
}

bool expr_eng_tokenize(const QString& input, std::vector<ExprEngToken>* out, QString* error) {
    // Dates and times look like arithmetic (2026-12-28 is 1986) and like nothing at all (09:31).
    static const QRegularExpression stamp_re(
        QStringLiteral(R"((?:\d{4}-\d{2}-\d{2}(?:[T ]\d{2}:\d{2}(?::\d{2}(?:\.\d+)?)?(?:Z|[+-]\d{2}:?\d{2})?)?)"
                       R"(|\d{1,2}:\d{2}(?::\d{2})?)(?![\w:]))"));

    out->clear();
    const qsizetype n = input.size();
    qsizetype i = 0;
    const auto push = [&](ExprEngTokKind kind, qsizetype length) -> ExprEngToken& {
        ExprEngToken tok;
        tok.kind = kind;
        tok.text = input.mid(i, length);
        tok.start = i;
        tok.end = i + length;
        i += length;
        out->push_back(tok);
        return out->back();
    };

    while (i < n) {
        const QChar c = input[i];
        if (c.isSpace()) {
            ++i;
            continue;
        }
        if (out->size() >= kExprEngMaxTokens) {
            *error = ExprEngText::tr("the expression is too long; put long text in quotes");
            return false;
        }

        // Two-character tokens
        const QString two = input.mid(i, 2);
        if (two == QLatin1String("&&")) {
            push(ExprEngTokKind::AndAnd, 2);
            continue;
        }
        if (two == QLatin1String("||")) {
            push(ExprEngTokKind::OrOr, 2);
            continue;
        }
        if (two == QLatin1String("==")) {
            push(ExprEngTokKind::EqEq, 2);
            continue;
        }
        if (two == QLatin1String("!=")) {
            push(ExprEngTokKind::NotEq, 2);
            continue;
        }
        if (two == QLatin1String(">=")) {
            push(ExprEngTokKind::Ge, 2);
            continue;
        }
        if (two == QLatin1String("<=")) {
            push(ExprEngTokKind::Le, 2);
            continue;
        }
        if (two == QLatin1String("{{")) {
            push(ExprEngTokKind::OpenBrace2, 2);
            continue;
        }
        if (two == QLatin1String("}}")) {
            push(ExprEngTokKind::CloseBrace2, 2);
            continue;
        }

        const bool after_word = i > 0 && expr_eng_is_ident_cont(input[i - 1]);

        // Single-character punctuation & operators
        switch (c.unicode()) {
            case '(':
                push(ExprEngTokKind::LParen, 1);
                continue;
            case ')':
                push(ExprEngTokKind::RParen, 1);
                continue;
            case '[':
                push(ExprEngTokKind::LBracket, 1);
                continue;
            case ']':
                push(ExprEngTokKind::RBracket, 1);
                continue;
            case '.': {
                const bool digit_next = i + 1 < n && expr_eng_is_ascii_digit(input[i + 1]);
                const bool after_value = !out->empty() && out->back().end == i &&
                                         (after_word || out->back().kind == ExprEngTokKind::RBracket ||
                                          out->back().kind == ExprEngTokKind::RParen);
                if (digit_next && !after_value)
                    break; // leading-dot number (.5)
                push(ExprEngTokKind::Dot, 1);
                // items.0.price: digits after the dot are an index, not the fraction of a number.
                if (digit_next) {
                    qsizetype length = 1;
                    while (i + length < n && expr_eng_is_ident_cont(input[i + length]))
                        ++length;
                    push(ExprEngTokKind::Ident, length);
                }
                continue;
            }
            case ',':
                push(ExprEngTokKind::Comma, 1);
                continue;
            case '+':
                push(ExprEngTokKind::Plus, 1);
                continue;
            case '-':
                push(ExprEngTokKind::Minus, 1);
                continue;
            case '*':
                push(ExprEngTokKind::Star, 1);
                continue;
            case '/':
                push(ExprEngTokKind::Slash, 1);
                continue;
            case '!':
                push(after_word ? ExprEngTokKind::Other : ExprEngTokKind::Bang, 1); // Yahoo! is a name
                continue;
            case '>':
                push(ExprEngTokKind::Gt, 1);
                continue;
            case '<':
                push(ExprEngTokKind::Lt, 1);
                continue;
            case '=':
                push(ExprEngTokKind::EqEq, 1);
                continue;
            default:
                break;
        }

        // String literal
        if (expr_eng_opens_quote(input, i)) {
            ExprEngToken tok;
            tok.kind = ExprEngTokKind::String;
            tok.start = i;
            if (!expr_eng_read_quoted(input, &tok)) {
                *error = ExprEngText::tr("the quoted text is not closed");
                return false;
            }
            i = tok.end;
            out->push_back(tok);
            continue;
        }

        // Date, time or number literal
        if (expr_eng_is_ascii_digit(c) || c == QLatin1Char('.')) {
            const QRegularExpressionMatch stamp = after_word
                                                      ? QRegularExpressionMatch()
                                                      : stamp_re.match(input, i, QRegularExpression::NormalMatch,
                                                                       QRegularExpression::AnchorAtOffsetMatchOption);
            if (stamp.hasMatch()) {
                push(ExprEngTokKind::Stamp, stamp.capturedLength());
                continue;
            }
            qsizetype j = i;
            while (j < n && expr_eng_is_ascii_digit(input[j]))
                ++j;
            if (j + 1 < n && input[j] == QLatin1Char('.') && expr_eng_is_ascii_digit(input[j + 1])) {
                ++j;
                while (j < n && expr_eng_is_ascii_digit(input[j]))
                    ++j;
            }
            if (j < n && (input[j] == QLatin1Char('e') || input[j] == QLatin1Char('E'))) {
                qsizetype k = j + 1;
                if (k < n && (input[k] == QLatin1Char('+') || input[k] == QLatin1Char('-')))
                    ++k;
                if (k < n && expr_eng_is_ascii_digit(input[k])) {
                    j = k;
                    while (j < n && expr_eng_is_ascii_digit(input[j]))
                        ++j;
                }
            }
            if (j < n && expr_eng_is_ident_cont(input[j])) { // a name that begins with digits: 10Y, 52w_high
                while (j < n && expr_eng_is_ident_cont(input[j]))
                    ++j;
                push(ExprEngTokKind::Ident, j - i);
                continue;
            }
            bool ok = false;
            const double value = input.mid(i, j - i).toDouble(&ok);
            if (!ok || !std::isfinite(value)) {
                *error = ExprEngText::tr("invalid number '%1'").arg(input.mid(i, j - i));
                return false;
            }
            push(ExprEngTokKind::Number, j - i).number = value;
            continue;
        }

        // Identifier (optionally prefixed with '$'); `$.a` and `$[0]` begin at the input itself.
        const QChar after_dollar = c == QLatin1Char('$') && i + 1 < n ? input[i + 1] : QChar();
        if (after_dollar == QLatin1Char('.') || after_dollar == QLatin1Char('[')) {
            ExprEngToken& tok = push(ExprEngTokKind::Ident, 1);
            tok.text = QStringLiteral("input");
            tok.from_dollar = true;
            continue;
        }
        if (expr_eng_is_ident_start(c) || expr_eng_is_ident_start(after_dollar)) {
            const bool from_dollar = c == QLatin1Char('$');
            qsizetype j = i + 1;
            while (j < n && expr_eng_is_ident_cont(input[j]))
                ++j;
            ExprEngToken& tok = push(ExprEngTokKind::Ident, j - i);
            tok.from_dollar = from_dollar;
            if (from_dollar) {
                tok.text = tok.text.mid(1);
            } else if (tok.text == QLatin1String("true") || tok.text == QLatin1String("false")) {
                tok.kind = ExprEngTokKind::Bool;
                tok.boolean = tok.text == QLatin1String("true");
            } else if (tok.text == QLatin1String("null")) {
                tok.kind = ExprEngTokKind::Null;
            }
            continue;
        }

        push(ExprEngTokKind::Other, c.isHighSurrogate() && i + 1 < n ? 2 : 1);
    }

    ExprEngToken end;
    end.start = n;
    end.end = n;
    out->push_back(end);
    return true;
}

// ── AST ────────────────────────────────────────────────────────────────────

enum class ExprEngNodeKind {
    Literal,
    Root,
    Ident,
    Path, // a piece like `day-high` that the data has as it is written
    Member,
    Index,
    MethodCall,
    FuncCall,
    Group,   // ( ... ) or {{ ... }}
    Operand, // one side of a comparison, or a clause without one
    Unary,
    Binary,
};

enum class ExprEngUnaryOp {
    Not,
    Neg,
    Pos,
};

enum class ExprEngBinaryOp {
    Or,
    And,
    Eq,
    Ne,
    Gt,
    Lt,
    Ge,
    Le,
    Contains,
    StartsWith,
    EndsWith,
    Add,
    Sub,
    Mul,
    Div,
};

struct ExprEngNode;
using ExprEngNodePtr = std::unique_ptr<ExprEngNode>;

struct ExprEngNode {
    ExprEngNodeKind kind = ExprEngNodeKind::Literal;
    QJsonValue literal;
    QString name;
    QString text; // as written in the expression
    bool from_dollar = false;
    ExprEngUnaryOp unary_op = ExprEngUnaryOp::Not;
    ExprEngBinaryOp binary_op = ExprEngBinaryOp::Eq;
    ExprEngNodePtr left;
    ExprEngNodePtr right;
    std::vector<ExprEngNodePtr> args;
    // Operand
    bool literal_only = false;  // just a number, a quoted text, true / false / null
    bool evaluate_only = false; // has a call that must not be read as a path (isEmpty(items))
    bool plain_text = false;    // stands for its own text when it has no value (`symbol == BTC-USD`)
};

// ── Recursive-descent parser ───────────────────────────────────────────────

class ExprEngParser {
  public:
    /// `data` is what the expression will be evaluated on; null for a check of the syntax alone. It decides
    /// one thing: whether `day-high` is the name of a field or a subtraction.
    ExprEngParser(const QString& source, const std::vector<ExprEngToken>& tokens, const QJsonValue* data)
        : source_(source), tokens_(tokens), data_(data), limit_(tokens.size() - 1) {}

    ExprEngNodePtr parse(QString* error) {
        ExprEngNodePtr root = parse_or();
        if (root && pos_ < limit_) {
            unexpected();
            root.reset();
        }
        if (!root)
            *error = error_;
        return root;
    }

  private:
    const QString& source_;
    const std::vector<ExprEngToken>& tokens_;
    const QJsonValue* data_;
    size_t pos_ = 0;
    size_t limit_; // tokens from here on belong to someone else; at the top it is the End token
    int depth_ = 0;
    bool in_args_ = false;       // a comma ends the clause
    bool bare_ = false;          // the clause has no comparison
    bool evaluate_only_ = false; // the operand has a call that must not be read as a path
    QString error_;

    // ── Tokens ──

    const ExprEngToken& peek(size_t offset = 0) const {
        return pos_ + offset < limit_ ? tokens_[pos_ + offset] : tokens_.back();
    }

    const ExprEngToken& advance() {
        const ExprEngToken& tok = peek();
        if (pos_ < limit_)
            ++pos_;
        return tok;
    }

    bool match(ExprEngTokKind kind) {
        if (peek().kind == kind) {
            advance();
            return true;
        }
        return false;
    }

    void fail(const QString& msg) {
        if (error_.isEmpty())
            error_ = msg;
    }

    void unexpected() {
        const ExprEngToken& tok = peek();
        if (tok.kind == ExprEngTokKind::End)
            fail(ExprEngText::tr("something is missing at the end"));
        else if (tok.text == QLatin1String("&") || tok.text == QLatin1String("|"))
            fail(ExprEngText::tr("unexpected '%1' (did you mean '%1%1'?)").arg(tok.text));
        else
            fail(ExprEngText::tr("unexpected '%1'").arg(source_.mid(tok.start, tok.end - tok.start)));
    }

    /// No space between this token and the one before it.
    bool glued(size_t k) const { return k > 0 && tokens_[k].start == tokens_[k - 1].end; }

    QString text_of(size_t begin, size_t end) const {
        return source_.mid(tokens_[begin].start, tokens_[end - 1].end - tokens_[begin].start);
    }

    static bool is_arithmetic(ExprEngTokKind kind) {
        return kind == ExprEngTokKind::Plus || kind == ExprEngTokKind::Minus || kind == ExprEngTokKind::Star ||
               kind == ExprEngTokKind::Slash;
    }

    static bool is_comparison(ExprEngTokKind kind) {
        return kind == ExprEngTokKind::EqEq || kind == ExprEngTokKind::NotEq || kind == ExprEngTokKind::Gt ||
               kind == ExprEngTokKind::Lt || kind == ExprEngTokKind::Ge || kind == ExprEngTokKind::Le;
    }

    /// How many brackets the token opens (positive) or closes. The two characters of }} may close two single ones.
    static int nesting(const ExprEngToken& tok) {
        switch (tok.kind) {
            case ExprEngTokKind::LParen:
            case ExprEngTokKind::LBracket:
                return 1;
            case ExprEngTokKind::RParen:
            case ExprEngTokKind::RBracket:
                return -1;
            case ExprEngTokKind::OpenBrace2:
                return 2;
            case ExprEngTokKind::CloseBrace2:
                return -2;
            default:
                return tok.text == QLatin1String("{") ? 1 : tok.text == QLatin1String("}") ? -1 : 0;
        }
    }

    /// The = of EURUSD=X: part of a word, unless it is the only comparison of the clause.
    bool is_inner_equals(size_t k) const {
        return tokens_[k].kind == ExprEngTokKind::EqEq && tokens_[k].text.size() == 1 && glued(k) && k + 1 < limit_ &&
               glued(k + 1);
    }

    /// A piece of a name or of plain text, as opposed to an operator, a bracket or quoted text.
    bool is_word(size_t k) const {
        if (k >= limit_)
            return false;
        switch (tokens_[k].kind) {
            case ExprEngTokKind::Ident:
                return !tokens_[k].from_dollar;
            case ExprEngTokKind::Number:
            case ExprEngTokKind::Stamp:
            case ExprEngTokKind::Bool:
            case ExprEngTokKind::Null:
            case ExprEngTokKind::Other:
                return true;
            default:
                return is_inner_equals(k);
        }
    }

    // ── Clauses and comparisons ──

    /// Where the clause that starts at `begin` ends: at && or ||, at the comma of an argument list, or at the
    /// bracket that closes the group around it.
    size_t clause_end(size_t begin) const {
        int depth = 0;
        for (size_t k = begin; k < limit_; ++k) {
            const ExprEngTokKind kind = tokens_[k].kind;
            if (depth == 0 && (kind == ExprEngTokKind::AndAnd || kind == ExprEngTokKind::OrOr ||
                               (kind == ExprEngTokKind::Comma && in_args_)))
                return k;
            depth += nesting(tokens_[k]);
            if (depth < 0)
                return k;
        }
        return limit_;
    }

    /// The contains / startsWith / endsWith between two operands: neither the helper x.contains(y) nor the
    /// function contains(x, y).
    static bool word_operator(const QString& word, ExprEngBinaryOp* op) {
        const QString lower = word.toLower();
        *op = lower == QLatin1String("contains")     ? ExprEngBinaryOp::Contains
              : lower == QLatin1String("startswith") ? ExprEngBinaryOp::StartsWith
              : lower == QLatin1String("endswith")   ? ExprEngBinaryOp::EndsWith
                                                     : ExprEngBinaryOp::Or;
        return *op != ExprEngBinaryOp::Or;
    }

    bool comparison_op(size_t k, size_t begin, ExprEngBinaryOp* op) const {
        switch (tokens_[k].kind) {
            case ExprEngTokKind::EqEq:
                *op = ExprEngBinaryOp::Eq;
                return true;
            case ExprEngTokKind::NotEq:
                *op = ExprEngBinaryOp::Ne;
                return true;
            case ExprEngTokKind::Gt:
                *op = ExprEngBinaryOp::Gt;
                return true;
            case ExprEngTokKind::Lt:
                *op = ExprEngBinaryOp::Lt;
                return true;
            case ExprEngTokKind::Ge:
                *op = ExprEngBinaryOp::Ge;
                return true;
            case ExprEngTokKind::Le:
                *op = ExprEngBinaryOp::Le;
                return true;
            case ExprEngTokKind::Ident: {
                if (k == begin || tokens_[k].from_dollar || !word_operator(tokens_[k].text, op))
                    return false;
                const ExprEngTokKind before = tokens_[k - 1].kind;
                const bool closed = before == ExprEngTokKind::RParen || before == ExprEngTokKind::RBracket ||
                                    before == ExprEngTokKind::CloseBrace2 || before == ExprEngTokKind::String;
                return closed || (!glued(k) && (is_word(k - 1) || tokens_[k - 1].from_dollar));
            }
            default:
                return false;
        }
    }

    /// The first comparison in [begin, end) that is not inside brackets; `end` when there is none. In `GC=F > 2000`
    /// that is the > sign, in `status=active` the = sign.
    size_t find_comparison(size_t begin, size_t end, ExprEngBinaryOp* op) const {
        int depth = 0;
        size_t inner = end;
        for (size_t k = begin; k < end; ++k) {
            depth += nesting(tokens_[k]);
            if (depth != 0 || !comparison_op(k, begin, op))
                continue;
            if (!is_inner_equals(k))
                return k;
            inner = std::min(inner, k);
        }
        *op = ExprEngBinaryOp::Eq;
        return inner;
    }

    /// Whether [begin, end), the right side of a comparison, is itself a comparison: `1 < x < 5`, `a == 1 & b == 2`.
    /// Not `== EURUSD=X`, nor `contains <div>`, where nothing stands before or after the sign.
    bool has_second_comparison(size_t begin, size_t end) const {
        int depth = 0;
        for (size_t k = begin; k < end; ++k) {
            depth += nesting(tokens_[k]);
            if (depth == 0 && k > begin && k + 1 < end && is_comparison(tokens_[k].kind) && !is_inner_equals(k))
                return true;
        }
        return false;
    }

    /// Whether [begin, end) may stand for the text it is written as: `symbol == BTC-USD`, `idx == ^NSEI`,
    /// `headline contains rate cut`. Not when it can only be meant as an expression: with no `base` in the data,
    /// `symbol != base + 'USD'` has no answer and must not become a comparison with that very text.
    bool may_be_text(size_t begin, size_t end, bool parsed, bool equality) const {
        int depth = 0;
        for (size_t k = begin; k < end; ++k) {
            const ExprEngToken& tok = tokens_[k];
            const bool glued_right = k + 1 < end && glued(k + 1);
            depth += nesting(tok);
            if (depth < 0)
                return false;
            switch (tok.kind) {
                case ExprEngTokKind::OpenBrace2:
                    return false;
                case ExprEngTokKind::Ident: // $input.x, or a call such as absolute(x), misspelt or not
                    if (tok.from_dollar || (glued_right && tokens_[k + 1].kind == ExprEngTokKind::LParen))
                        return false;
                    break;
                case ExprEngTokKind::String:
                case ExprEngTokKind::LParen:
                case ExprEngTokKind::Bang:
                    if (parsed)
                        return false;
                    break;
                case ExprEngTokKind::Plus:
                case ExprEngTokKind::Star:
                    if (parsed && equality)
                        return false;
                    break;
                case ExprEngTokKind::Minus: // BTC-USD and EUR/USD are names, `base - fee` is not
                case ExprEngTokKind::Slash:
                    if (parsed && equality && (!glued_right || (k > begin && !glued(k))))
                        return false;
                    break;
                default:
                    break;
            }
        }
        if (parsed)
            return true;
        // `status === active`, `price == target *`: one sign too many, or something left out.
        const bool stray_start = end > begin + 1 && is_comparison(tokens_[begin].kind) && !glued(begin + 1);
        const bool stray_end = end > begin + 1 && is_arithmetic(tokens_[end - 1].kind) && !glued(end - 1);
        return depth == 0 && !stray_start && !stray_end;
    }

    // ── Nodes ──

    ExprEngNodePtr make(ExprEngNodeKind kind, size_t begin) const {
        auto node = std::make_unique<ExprEngNode>();
        node->kind = kind;
        node->text = text_of(begin, pos_);
        return node;
    }

    ExprEngNodePtr make_literal(const QJsonValue& value, size_t begin) const {
        ExprEngNodePtr node = make(ExprEngNodeKind::Literal, begin);
        node->literal = value;
        return node;
    }

    ExprEngNodePtr make_binary(ExprEngBinaryOp op, ExprEngNodePtr left, ExprEngNodePtr right, size_t begin) const {
        ExprEngNodePtr node = make(ExprEngNodeKind::Binary, begin);
        node->binary_op = op;
        node->left = std::move(left);
        node->right = std::move(right);
        return node;
    }

    /// `expr` as one side of a comparison or a whole clause; null for text that is not an expression.
    ExprEngNodePtr make_operand(ExprEngNodePtr expr, size_t begin, bool evaluate_only) const {
        ExprEngNodePtr node = make(ExprEngNodeKind::Operand, begin);
        node->literal_only = expr && expr->kind == ExprEngNodeKind::Literal && pos_ == begin + 1 &&
                             tokens_[begin].kind != ExprEngTokKind::Stamp;
        node->evaluate_only = evaluate_only;
        node->left = std::move(expr);
        return node;
    }

    // ── Grammar ──

    ExprEngNodePtr parse_or() {
        const QScopedValueRollback<int> level(depth_, depth_ + 1);
        if (depth_ > kExprEngMaxDepth) {
            fail(ExprEngText::tr("too many brackets inside each other"));
            return nullptr;
        }
        const size_t begin = pos_;
        ExprEngNodePtr left = parse_and();
        while (left && match(ExprEngTokKind::OrOr)) {
            ExprEngNodePtr right = parse_and();
            if (!right)
                return nullptr;
            left = make_binary(ExprEngBinaryOp::Or, std::move(left), std::move(right), begin);
        }
        return left;
    }

    ExprEngNodePtr parse_and() {
        const size_t begin = pos_;
        ExprEngNodePtr left = parse_comparison();
        while (left && match(ExprEngTokKind::AndAnd)) {
            ExprEngNodePtr right = parse_comparison();
            if (!right)
                return nullptr;
            left = make_binary(ExprEngBinaryOp::And, std::move(left), std::move(right), begin);
        }
        return left;
    }

    ExprEngNodePtr parse_comparison() {
        const size_t begin = pos_;
        const size_t end = clause_end(begin);
        if (begin == end) {
            unexpected();
            return nullptr;
        }
        ExprEngBinaryOp op = ExprEngBinaryOp::Eq;
        const size_t at = find_comparison(begin, end, &op);
        if (at == end) {
            const QScopedValueRollback<bool> bare(bare_, true);
            ExprEngNodePtr clause = parse_operand(begin, end);
            if (clause && in_args_)
                clause->plain_text = may_be_text(begin, end, true, true);
            return clause;
        }

        const QScopedValueRollback<bool> bare(bare_, false);
        if (at == begin || at + 1 == end) {
            fail(ExprEngText::tr("one side of the comparison is empty"));
            return nullptr;
        }
        if (tokens_[begin].kind == ExprEngTokKind::Bang) {
            // `!status == active` asked whether "false" is "active".
            fail(ExprEngText::tr("put the comparison after '!' in parentheses: !(%1)").arg(text_of(begin + 1, end)));
            return nullptr;
        }
        if (has_second_comparison(at + 1, end)) {
            fail(ExprEngText::tr("two comparisons need && or || between them; put plain text in quotes"));
            return nullptr;
        }
        const bool ordering = op == ExprEngBinaryOp::Gt || op == ExprEngBinaryOp::Lt || op == ExprEngBinaryOp::Ge ||
                              op == ExprEngBinaryOp::Le;
        ExprEngNodePtr left = parse_operand(begin, at);
        if (!left)
            return nullptr;
        const bool equality = op == ExprEngBinaryOp::Eq || op == ExprEngBinaryOp::Ne;
        ExprEngNodePtr right = ordering ? parse_operand(at + 1, end) : parse_text_operand(at + 1, end, equality);
        if (!right)
            return nullptr;
        return make_binary(op, std::move(left), std::move(right), begin);
    }

    /// [begin, end) as one expression without a comparison.
    ExprEngNodePtr parse_operand(size_t begin, size_t end) {
        const QScopedValueRollback<bool> evaluate_only(evaluate_only_, false);
        ExprEngNodePtr expr;
        {
            const QScopedValueRollback<size_t> range(limit_, end);
            pos_ = begin;
            if (end == begin + 1 && tokens_[begin].kind == ExprEngTokKind::String) {
                advance(); // exactly as typed: "C:\new" has no line break in it
                expr = make_literal(tokens_[begin].text, begin);
            } else {
                expr = parse_additive();
                if (expr && pos_ < limit_) {
                    unexpected();
                    expr.reset();
                }
            }
        }
        pos_ = end;
        return expr ? make_operand(std::move(expr), begin, evaluate_only_) : nullptr;
    }

    /// The same for the right side of == != contains startsWith endsWith, which may also be plain text.
    ExprEngNodePtr parse_text_operand(size_t begin, size_t end, bool equality) {
        const QString outer_error = std::exchange(error_, QString());
        ExprEngNodePtr node = parse_operand(begin, end);
        const QString own_error = std::exchange(error_, outer_error);
        const bool text = may_be_text(begin, end, node != nullptr, equality);
        if (!node && !text) {
            fail(own_error);
            return nullptr;
        }
        if (!node)
            node = make_operand(nullptr, begin, false);
        node->plain_text = text;
        return node;
    }

    ExprEngNodePtr parse_additive() {
        const size_t begin = pos_;
        ExprEngNodePtr left = parse_multiplicative();
        while (left && (peek().kind == ExprEngTokKind::Plus || peek().kind == ExprEngTokKind::Minus)) {
            const ExprEngBinaryOp op =
                advance().kind == ExprEngTokKind::Plus ? ExprEngBinaryOp::Add : ExprEngBinaryOp::Sub;
            ExprEngNodePtr right = parse_multiplicative();
            if (!right)
                return nullptr;
            left = make_binary(op, std::move(left), std::move(right), begin);
        }
        return left;
    }

    ExprEngNodePtr parse_multiplicative() {
        const size_t begin = pos_;
        ExprEngNodePtr left = parse_unary();
        while (left && (peek().kind == ExprEngTokKind::Star || peek().kind == ExprEngTokKind::Slash)) {
            const ExprEngBinaryOp op =
                advance().kind == ExprEngTokKind::Star ? ExprEngBinaryOp::Mul : ExprEngBinaryOp::Div;
            ExprEngNodePtr right = parse_unary();
            if (!right)
                return nullptr;
            left = make_binary(op, std::move(left), std::move(right), begin);
        }
        return left;
    }

    ExprEngNodePtr parse_unary() {
        const ExprEngTokKind kind = peek().kind;
        if (kind != ExprEngTokKind::Bang && kind != ExprEngTokKind::Minus && kind != ExprEngTokKind::Plus)
            return parse_postfix();
        const QScopedValueRollback<int> level(depth_, depth_ + 1);
        if (depth_ > kExprEngMaxDepth) {
            fail(ExprEngText::tr("too many signs in a row"));
            return nullptr;
        }
        const size_t begin = pos_;
        advance();
        ExprEngNodePtr operand = parse_unary();
        if (!operand)
            return nullptr;
        ExprEngNodePtr node = make(ExprEngNodeKind::Unary, begin);
        node->unary_op = kind == ExprEngTokKind::Bang    ? ExprEngUnaryOp::Not
                         : kind == ExprEngTokKind::Minus ? ExprEngUnaryOp::Neg
                                                         : ExprEngUnaryOp::Pos;
        node->left = std::move(operand);
        return node;
    }

    ExprEngNodePtr parse_postfix() {
        const size_t begin = pos_;
        ExprEngNodePtr node = parse_known_name();
        if (!node)
            node = parse_primary();
        while (node) {
            if (match(ExprEngTokKind::Dot)) {
                if (!is_word(pos_)) {
                    fail(ExprEngText::tr("a field or helper name must follow the '.'"));
                    return nullptr;
                }
                if (peek().kind == ExprEngTokKind::Ident && peek(1).kind == ExprEngTokKind::LParen) {
                    node = parse_helper(std::move(node), begin);
                    continue;
                }
                QString member;
                if (!parse_words(&member))
                    return nullptr;
                ExprEngNodePtr next = make(ExprEngNodeKind::Member, begin);
                next->name = member;
                next->left = std::move(node);
                node = std::move(next);
                continue;
            }
            if (match(ExprEngTokKind::LBracket)) {
                const size_t inner = pos_;
                ExprEngNodePtr index = parse_inside(ExprEngTokKind::RBracket, QStringLiteral("]"));
                if (!index)
                    return nullptr;
                ExprEngNodePtr next = make(ExprEngNodeKind::Index, begin);
                const bool quoted = pos_ == inner + 2 && tokens_[inner].kind == ExprEngTokKind::String;
                next->name = quoted ? tokens_[inner].text : text_of(inner, pos_ - 1);
                next->left = std::move(node);
                next->right = std::move(index);
                node = std::move(next);
                continue;
            }
            break;
        }
        return node;
    }

    /// An expression up to `close`; the opening bracket has been read.
    ExprEngNodePtr parse_inside(ExprEngTokKind close, const QString& sign) {
        const QScopedValueRollback<bool> args(in_args_, false);
        ExprEngNodePtr inner = parse_or();
        if (!inner)
            return nullptr;
        if (!match(close)) {
            fail(ExprEngText::tr("'%1' is missing").arg(sign));
            return nullptr;
        }
        return inner;
    }

    bool parse_arg_list(std::vector<ExprEngNodePtr>* args) {
        if (match(ExprEngTokKind::RParen))
            return true;
        const QScopedValueRollback<bool> in_args(in_args_, true);
        for (;;) {
            ExprEngNodePtr arg = parse_or();
            if (!arg)
                return false;
            args->push_back(std::move(arg));
            if (match(ExprEngTokKind::Comma))
                continue;
            if (match(ExprEngTokKind::RParen))
                return true;
            fail(ExprEngText::tr("'%1' is missing").arg(QStringLiteral(")")));
            return false;
        }
    }

    bool check_arg_count(const QString& name, size_t count, int min_args, int max_args) {
        const int argc = static_cast<int>(count);
        if (argc >= min_args && (max_args < 0 || argc <= max_args))
            return true;
        const QString expected = max_args < 0           ? ExprEngText::tr("at least %1").arg(min_args)
                                 : min_args == max_args ? QString::number(min_args)
                                                        : QStringLiteral("%1-%2").arg(min_args).arg(max_args);
        fail(ExprEngText::tr("'%1' takes %2 value(s) in its parentheses, not %3").arg(name, expected).arg(argc));
        return false;
    }

    /// `.name(...)` after `target`.
    ExprEngNodePtr parse_helper(ExprEngNodePtr target, size_t begin) {
        const QString name = advance().text;
        const ExprEngHelperSpec* spec = expr_eng_find_helper(name);
        if (!spec) {
            fail(ExprEngText::tr("there is no helper called '%1'").arg(name));
            return nullptr;
        }
        advance(); // (
        const size_t inner = pos_;
        const size_t close = clause_end_of_group(inner);
        std::vector<ExprEngNodePtr> args;
        if (spec->plain_arg && close > inner && is_plain_arg(inner, close)) {
            // items.pluck(symbol), headline.contains(rate cut): the text as written, never the field of that name.
            pos_ = close;
            const bool quoted = close == inner + 1 && tokens_[inner].kind == ExprEngTokKind::String;
            args.push_back(make_literal(quoted ? tokens_[inner].text : text_of(inner, close), inner));
            advance(); // )
        } else {
            if (!parse_arg_list(&args))
                return nullptr;
            // Read as a path the helper would get the text of its argument instead of its value.
            for (const ExprEngNodePtr& arg : args)
                evaluate_only_ = evaluate_only_ || !(arg->kind == ExprEngNodeKind::Operand && arg->literal_only);
        }
        if (!check_arg_count(name, args.size(), spec->min_args, spec->max_args))
            return nullptr;
        ExprEngNodePtr call = make(ExprEngNodeKind::MethodCall, begin);
        call->name = name;
        call->left = std::move(target);
        call->args = std::move(args);
        return call;
    }

    /// The bracket that closes the group whose first token is `begin`; limit_ when it is never closed.
    size_t clause_end_of_group(size_t begin) const {
        int depth = 0;
        for (size_t k = begin; k < limit_; ++k) {
            depth += nesting(tokens_[k]);
            if (depth < 0)
                return tokens_[k].kind == ExprEngTokKind::RParen ? k : limit_;
        }
        return limit_;
    }

    bool is_plain_arg(size_t begin, size_t close) const {
        if (close == limit_)
            return false;
        if (close == begin + 1)
            return !tokens_[begin].from_dollar;
        for (size_t k = begin; k < close; ++k) {
            if (tokens_[k].kind == ExprEngTokKind::String || tokens_[k].kind == ExprEngTokKind::OpenBrace2 ||
                tokens_[k].from_dollar)
                return false;
        }
        return true;
    }

    /// name(...)
    ExprEngNodePtr parse_call() {
        const size_t begin = pos_;
        evaluate_only_ = true;
        const QString name = advance().text;
        const ExprEngFuncSpec* spec = expr_eng_find_func(name);
        if (!spec) {
            fail(ExprEngText::tr("there is no function called '%1'").arg(name));
            return nullptr;
        }
        advance(); // (
        std::vector<ExprEngNodePtr> args;
        if (!parse_arg_list(&args) || !check_arg_count(name, args.size(), spec->min_args, spec->max_args))
            return nullptr;
        ExprEngNodePtr call = make(ExprEngNodeKind::FuncCall, begin);
        call->name = name;
        call->args = std::move(args);
        return call;
    }

    /// The comma of `Property, plant and equipment`; not the one of `1,000`, nor one between arguments.
    bool is_comma_in_name(size_t k, size_t begin) const {
        return k > begin && k < limit_ && !in_args_ && tokens_[k].kind == ExprEngTokKind::Comma &&
               tokens_[k - 1].kind == ExprEngTokKind::Ident && is_word(k + 1);
    }

    /// Words side by side are one name: `Adj Close`, `Change %`, `^NSEI`.
    bool parse_words(QString* name) {
        const size_t begin = pos_;
        bool numbers = true;
        while (is_word(pos_) || is_comma_in_name(pos_, begin)) {
            const ExprEngToken& tok = tokens_[pos_];
            // `Food & Beverages > 2` may well be a field, and so may `S&P 500`. A clause that is nothing but
            // `flag & halted` is a slip, and so are two numbers in a row.
            const bool sign = tok.kind == ExprEngTokKind::Other;
            const bool joint = tok.text == QLatin1String("&") || tok.text == QLatin1String("|");
            const bool loose = !glued(pos_) || !glued(pos_ + 1);
            const bool between = pos_ > begin && !glued(pos_) && is_word(pos_ + 1) && !glued(pos_ + 1);
            numbers = numbers && tok.kind == ExprEngTokKind::Number;
            if ((bare_ && sign && (between || (joint && loose))) || (numbers && pos_ > begin && !is_word(pos_ + 1))) {
                unexpected();
                return false;
            }
            ++pos_;
        }
        *name = text_of(begin, pos_);
        return true;
    }

    /// `day-high`, `P/E` and `headers.Content-Type` are names when the data has them as they are written. The longest
    /// such piece without a space wins over a calculation.
    ExprEngNodePtr parse_known_name() {
        const ExprEngToken& first = peek();
        if (!data_ || !(is_word(pos_) || first.kind == ExprEngTokKind::LBracket || first.from_dollar))
            return nullptr;
        std::vector<size_t> ends;
        const auto add_end = [&](size_t k) {
            if (!is_arithmetic(tokens_[k - 1].kind) && !is_word(k) && peek(k - pos_).kind != ExprEngTokKind::LParen)
                ends.push_back(k);
        };
        int depth = 0;
        bool joined = false; // the piece has an operator character in it
        size_t k = pos_;
        for (; k < limit_ && ends.size() < kExprEngMaxNamePieces; ++k) {
            const ExprEngToken& tok = tokens_[k];
            if ((k > pos_ && !glued(k)) || depth + nesting(tok) < 0)
                break;
            if (depth == 0) {
                const bool op = is_arithmetic(tok.kind);
                const bool step = tok.kind == ExprEngTokKind::Dot || tok.kind == ExprEngTokKind::LBracket;
                if (joined && (op || step))
                    add_end(k);
                joined = joined || op;
                const bool empty_call = tok.kind == ExprEngTokKind::LParen && k >= pos_ + 2 &&
                                        tokens_[k - 2].kind == ExprEngTokKind::Dot &&
                                        peek(k + 1 - pos_).kind == ExprEngTokKind::RParen;
                if (!op && !step && !empty_call && !is_word(k) && !tok.from_dollar)
                    break;
            }
            depth += nesting(tok);
        }
        if (joined && depth == 0 && k > pos_)
            add_end(k);
        for (auto end = ends.crbegin(); end != ends.crend(); ++end) {
            const QString name = text_of(pos_, *end);
            if (ExpressionEngine::resolve_path(*data_, name).isUndefined())
                continue;
            const size_t begin = pos_;
            pos_ = *end;
            ExprEngNodePtr node = make(ExprEngNodeKind::Path, begin);
            node->name = name;
            return node;
        }
        return nullptr;
    }

    ExprEngNodePtr parse_primary() {
        const size_t begin = pos_;
        const ExprEngToken& tok = peek();
        switch (tok.kind) {
            case ExprEngTokKind::String:
                advance();
                return make_literal(tok.unescaped, begin);
            case ExprEngTokKind::LParen:
            case ExprEngTokKind::OpenBrace2: {
                const bool paren = tok.kind == ExprEngTokKind::LParen;
                advance();
                ExprEngNodePtr inner = parse_inside(paren ? ExprEngTokKind::RParen : ExprEngTokKind::CloseBrace2,
                                                    paren ? QStringLiteral(")") : QStringLiteral("}}"));
                if (!inner)
                    return nullptr;
                ExprEngNodePtr group = make(ExprEngNodeKind::Group, begin);
                group->left = std::move(inner);
                return group;
            }
            case ExprEngTokKind::LBracket: { // [0].price — a subscript of the input itself
                auto root = std::make_unique<ExprEngNode>();
                root->kind = ExprEngNodeKind::Root;
                return root;
            }
            case ExprEngTokKind::Ident: {
                if (tok.from_dollar) {
                    advance();
                    ExprEngNodePtr node = make(
                        tok.text == QLatin1String("input") ? ExprEngNodeKind::Root : ExprEngNodeKind::Ident, begin);
                    node->name = tok.text;
                    node->from_dollar = true;
                    return node;
                }
                if (peek(1).kind == ExprEngTokKind::LParen)
                    return parse_call();
                break;
            }
            case ExprEngTokKind::Number:
            case ExprEngTokKind::Stamp:
            case ExprEngTokKind::Bool:
            case ExprEngTokKind::Null: {
                if (is_word(pos_ + 1))
                    break; // `52 Week High`, `5%`
                advance();
                return make_literal(tok.kind == ExprEngTokKind::Number  ? QJsonValue(tok.number)
                                    : tok.kind == ExprEngTokKind::Bool  ? QJsonValue(tok.boolean)
                                    : tok.kind == ExprEngTokKind::Stamp ? QJsonValue(tok.text)
                                                                        : QJsonValue(QJsonValue::Null),
                                    begin);
            }
            default:
                if (!is_word(pos_)) {
                    unexpected();
                    return nullptr;
                }
                break;
        }
        QString name;
        if (!parse_words(&name))
            return nullptr;
        ExprEngNodePtr node = make(ExprEngNodeKind::Ident, begin);
        node->name = name;
        return node;
    }
};

ExprEngNodePtr expr_eng_parse(const QString& expr, const QJsonValue* data, QString* error) {
    QString err;
    std::vector<ExprEngToken> tokens;
    ExprEngNodePtr ast;
    if (expr_eng_tokenize(expr, &tokens, &err))
        ast = ExprEngParser(expr, tokens, data).parse(&err);
    if (!ast)
        *error = ExprEngText::tr("Cannot evaluate '%1': %2").arg(expr, err);
    return ast;
}

// ── AST Evaluator ──────────────────────────────────────────────────────────

QJsonValue expr_eng_eval_node(const ExprEngNode& node, const QJsonValue& root);
// `why` (set when the answer is Unknown) names the clause and what is missing.
ExprEngTruth expr_eng_eval_truth(const ExprEngNode& node, const QJsonValue& root, QString* why);

// An operand read as a path, the way it is written: a field called `Price - USD`, a helper with its plain argument.
// Undefined when the data has nothing under that text. An operand with a function call can only be the key itself: as
// a path, isEmpty(items) asks the whole input.
QJsonValue expr_eng_as_path(const ExprEngNode& operand, const QJsonValue& root) {
    if (operand.literal_only)
        return expr_eng_undefined();
    return operand.evaluate_only ? expr_eng_lookup(root, operand.text)
                                 : ExpressionEngine::resolve_path(root, operand.text);
}

// A plain reference to the data, without a call or a calculation.
bool expr_eng_is_path(const ExprEngNode& node) {
    switch (node.kind) {
        case ExprEngNodeKind::Root:
        case ExprEngNodeKind::Ident:
        case ExprEngNodeKind::Path:
            return true;
        case ExprEngNodeKind::Member:
        case ExprEngNodeKind::Index:
            return expr_eng_is_path(*node.left);
        default:
            return false;
    }
}

// The first reference in an expression that the data has no value for; empty when there is none.
QString expr_eng_missing_field(const ExprEngNode& node, const QJsonValue& root) {
    if (expr_eng_is_path(node))
        return expr_eng_no_value(expr_eng_eval_node(node, root)) ? node.text : QString();
    if (node.kind == ExprEngNodeKind::Operand && !expr_eng_no_value(expr_eng_as_path(node, root)))
        return {};
    QString field;
    if (node.left)
        field = expr_eng_missing_field(*node.left, root);
    if (field.isEmpty() && node.right)
        field = expr_eng_missing_field(*node.right, root);
    for (size_t i = 0; field.isEmpty() && i < node.args.size(); ++i)
        field = expr_eng_missing_field(*node.args[i], root);
    return field;
}

QString expr_eng_why_no_value(const ExprEngNode& node, const QJsonValue& root) {
    const QString field = expr_eng_missing_field(node, root);
    return field.isEmpty() ? ExprEngText::tr("'%1' has no result").arg(node.text)
                           : ExprEngText::tr("the data has no value for '%1'").arg(field);
}

// What the calculation gives on paper. In binary 0.1 + 0.2 is a hair more than 0.3, and a condition on the exact
// limit would go the wrong way; past 15 digits of the `largest` number in it there is nothing but that hair.
double expr_eng_decimal(double result, double largest) {
    if (result == 0.0 || !std::isfinite(result) || largest >= 1e15)
        return result;
    return QString::number(result, 'f', 14 - static_cast<int>(std::floor(std::log10(largest)))).toDouble();
}

// Whether the number comes out of a calculation or a call, as opposed to one read from the data or typed.
bool expr_eng_is_worked_out(const ExprEngNode& node) {
    switch (node.kind) {
        case ExprEngNodeKind::Group:
        case ExprEngNodeKind::Operand:
            return node.left && expr_eng_is_worked_out(*node.left);
        case ExprEngNodeKind::MethodCall:
        case ExprEngNodeKind::FuncCall:
        case ExprEngNodeKind::Unary:
        case ExprEngNodeKind::Binary:
            return true;
        default:
            return false;
    }
}

// The value of a whole expression: a side of a comparison, an argument, a template. Only here is a product or a
// quotient cut to 15 digits; cut on the way, (price / 3) * 3 is no longer the price.
QJsonValue expr_eng_value(const ExprEngNode& node, const QJsonValue& root) {
    const QJsonValue v = expr_eng_eval_node(node, root);
    if (!v.isDouble() || !expr_eng_is_worked_out(node))
        return v;
    return expr_eng_decimal(v.toDouble(), std::fabs(v.toDouble()));
}

// The field name in sum(items, price) and items.sortBy(price): a bare word is the name itself.
QJsonValue expr_eng_field_arg(const ExprEngNode& node, const QJsonValue& root) {
    if (node.plain_text)
        return node.text;
    const QJsonValue v = expr_eng_value(node, root);
    return v.isString() ? v : expr_eng_undefined();
}

// The value in filterBy(side, buy): a word that is no field is text, as on the right of `side == buy`.
QJsonValue expr_eng_text_arg(const ExprEngNode& node, const QJsonValue& root) {
    const QJsonValue v = expr_eng_value(node, root);
    return v.isUndefined() && node.plain_text ? QJsonValue(node.text) : v;
}

QJsonValue expr_eng_eval_call(const ExprEngNode& node, const QJsonValue& root) {
    static const QStringList by_field = {
        QStringLiteral("sum"),    QStringLiteral("min"),     QStringLiteral("max"),   QStringLiteral("average"),
        QStringLiteral("avg"),    QStringLiteral("unique"),  QStringLiteral("pluck"), QStringLiteral("filterBy"),
        QStringLiteral("sortBy"), QStringLiteral("hasField")};
    std::vector<QJsonValue> args;
    args.reserve(node.args.size());
    for (size_t i = 0; i < node.args.size(); ++i) {
        const ExprEngNode& arg = *node.args[i];
        if (i == 1 && (args[0].isArray() || args[0].isObject()) && by_field.contains(node.name))
            args.push_back(expr_eng_field_arg(arg, root));
        else if (i == 2 && node.name == QLatin1String("filterBy"))
            args.push_back(expr_eng_text_arg(arg, root));
        else
            args.push_back(expr_eng_value(arg, root));
    }
    return expr_eng_eval_func(node.name, args);
}

QJsonValue expr_eng_eval_method(const ExprEngNode& node, const QJsonValue& root) {
    const QJsonValue target = expr_eng_eval_node(*node.left, root);
    if (expr_eng_no_value(target))
        return expr_eng_undefined();

    const QString& method = node.name;
    const bool filter = method == QLatin1String("filterBy");
    const bool sort = method == QLatin1String("sortBy");
    if (filter || sort || method == QLatin1String("split") || method == QLatin1String("replace") ||
        method == QLatin1String("clamp")) {
        std::vector<QJsonValue> args{target}; // the same as the function with the value in front
        for (size_t i = 0; i < node.args.size(); ++i) {
            const ExprEngNode& arg = *node.args[i];
            args.push_back(i == 0 && (filter || sort) ? expr_eng_field_arg(arg, root)
                           : i == 1 && filter         ? expr_eng_text_arg(arg, root)
                                                      : expr_eng_value(arg, root));
        }
        return expr_eng_eval_func(method, args);
    }

    QJsonValue arg;
    if (!node.args.empty()) {
        arg = expr_eng_value(*node.args[0], root);
        if (expr_eng_no_value(arg))
            return expr_eng_undefined(); // contains("") would be true
    }
    return call_extension(method, target, arg);
}

QJsonValue expr_eng_arithmetic(ExprEngBinaryOp op, const QJsonValue& l, const QJsonValue& r) {
    double a = 0.0;
    double b = 0.0;
    if (!expr_eng_to_number(l, &a) || !expr_eng_to_number(r, &b)) {
        const auto joins = [](const QJsonValue& v) { return !expr_eng_no_value(v) && !v.isObject() && !v.isArray(); };
        if (op != ExprEngBinaryOp::Add || !joins(l) || !joins(r))
            return expr_eng_undefined();
        return QString(ExpressionEngine::value_to_string(l) + ExpressionEngine::value_to_string(r));
    }
    if (op == ExprEngBinaryOp::Add || op == ExprEngBinaryOp::Sub) {
        // Cut at once: in 0.1 + 0.2 - 0.3 only the hair would be left.
        const double result = op == ExprEngBinaryOp::Add ? a + b : a - b;
        const double largest = std::max({std::fabs(a), std::fabs(b), std::fabs(result)});
        return expr_eng_finite_or_undefined(expr_eng_decimal(result, largest));
    }
    if (op == ExprEngBinaryOp::Div && b == 0.0)
        return expr_eng_undefined();
    return expr_eng_finite_or_undefined(op == ExprEngBinaryOp::Mul ? a * b : a / b);
}

QJsonValue expr_eng_eval_node(const ExprEngNode& node, const QJsonValue& root) {
    switch (node.kind) {
        case ExprEngNodeKind::Literal:
            return node.literal;
        case ExprEngNodeKind::Root:
            return root;
        case ExprEngNodeKind::Ident:
            return expr_eng_lookup(root, node.name);
        case ExprEngNodeKind::Path:
            return ExpressionEngine::resolve_path(root, node.name);
        case ExprEngNodeKind::Member: {
            const QJsonValue target = expr_eng_eval_node(*node.left, root);
            if (node.name == QLatin1String("length") && target.isArray())
                return static_cast<int>(target.toArray().size());
            if (node.name == QLatin1String("length") && target.isString())
                return static_cast<int>(target.toString().size());
            return expr_eng_lookup(target, node.name);
        }
        case ExprEngNodeKind::Index: {
            // The key as written first: row[price] is the field "price", not the one that price holds.
            const QJsonValue target = expr_eng_eval_node(*node.left, root);
            const QJsonValue found = expr_eng_lookup(target, node.name);
            return found.isUndefined() ? expr_eng_lookup_value(target, expr_eng_value(*node.right, root)) : found;
        }
        case ExprEngNodeKind::MethodCall:
            return expr_eng_eval_method(node, root);
        case ExprEngNodeKind::FuncCall:
            return expr_eng_eval_call(node, root);
        case ExprEngNodeKind::Group:
            return expr_eng_eval_node(*node.left, root);
        case ExprEngNodeKind::Operand: {
            const QJsonValue found = expr_eng_as_path(node, root);
            return found.isUndefined() && node.left ? expr_eng_eval_node(*node.left, root) : found;
        }
        case ExprEngNodeKind::Unary: {
            if (node.unary_op == ExprEngUnaryOp::Not)
                break;
            double n = 0.0;
            if (!expr_eng_to_number(expr_eng_eval_node(*node.left, root), &n))
                return expr_eng_undefined();
            return expr_eng_finite_or_undefined(node.unary_op == ExprEngUnaryOp::Neg ? -n : n);
        }
        case ExprEngNodeKind::Binary:
            if (node.binary_op == ExprEngBinaryOp::Add || node.binary_op == ExprEngBinaryOp::Sub ||
                node.binary_op == ExprEngBinaryOp::Mul || node.binary_op == ExprEngBinaryOp::Div)
                return expr_eng_arithmetic(node.binary_op, expr_eng_eval_node(*node.left, root),
                                           expr_eng_eval_node(*node.right, root));
            break;
    }
    // !, && and || and the comparisons
    QString why;
    const ExprEngTruth t = expr_eng_eval_truth(node, root, &why);
    return t == ExprEngTruth::Unknown ? expr_eng_undefined() : QJsonValue(t == ExprEngTruth::True);
}

// One side of a comparison.
struct ExprEngSide {
    QJsonValue value;
    QString text;              // as written
    QString reason;            // why there is no value
    bool literal_null = false; // the word null itself: `price != null` asks whether there is a value
    bool plain_text = false;   // `active` in `status == active`: not a field, taken as written
    bool stamp = false;        // a date or a time written here
    bool number_typed = false; // a number written here, or worked out from what is written: `0700`, `10-5`

    // Nothing to compare, which makes the clause unknown.
    bool missing() const { return !literal_null && expr_eng_no_value(value); }
};

ExprEngSide expr_eng_side(const ExprEngNode& operand, const QJsonValue& root) {
    ExprEngSide out;
    out.text = operand.text;
    out.value = expr_eng_as_path(operand, root);
    if (out.value.isUndefined() && operand.left) {
        const ExprEngNode& expr = *operand.left;
        const bool literal = expr.kind == ExprEngNodeKind::Literal;
        out.value = expr_eng_value(expr, root);
        out.literal_null = literal && expr.literal.isNull();
        out.stamp = literal && !operand.literal_only;
        out.number_typed = (literal || expr.kind == ExprEngNodeKind::Binary) && out.value.isDouble();
    }
    if (out.value.isUndefined() && operand.plain_text) {
        out.value = expr_eng_is_quoted(out.text) ? out.text.mid(1, out.text.size() - 2) : out.text;
        out.plain_text = true;
    }
    if (out.missing())
        out.reason = expr_eng_why_no_value(operand, root);
    return out;
}

// `symbol == BTC-USD` with a BTC and a USD field in the data: text is compared with the text, not with the difference.
bool expr_eng_equal_side(const QJsonValue& l, const ExprEngSide& r) {
    double unused = 0.0;
    if (r.number_typed && l.isString() && !expr_eng_to_number(l, &unused))
        return l.toString() == r.text;
    return expr_eng_equal(l, r.value);
}

// A missing value is neither smaller, larger, equal nor different: taking it for any of them sent real orders down a
// branch nobody chose. `reason` is set when the answer is Unknown.
ExprEngTruth expr_eng_compare(const ExprEngSide& l, ExprEngBinaryOp op, const ExprEngSide& r, const QString& sign,
                              QString* reason) {
    const bool equality = op == ExprEngBinaryOp::Eq || op == ExprEngBinaryOp::Ne;
    if (equality && (l.literal_null || r.literal_null)) {
        // Next to null a word can only be a field: `null != lower_band` is no comparison with that word.
        const bool nothing_right = expr_eng_no_value(r.value) || (l.literal_null && r.plain_text);
        const bool both = expr_eng_no_value(l.value) && nothing_right;
        return expr_eng_truth(op == ExprEngBinaryOp::Eq ? both : !both);
    }
    if (l.missing() || r.missing()) {
        *reason = l.missing() ? l.reason : r.reason;
        return ExprEngTruth::Unknown;
    }
    double number = 0.0;
    const bool l_number = expr_eng_to_number(l.value, &number);
    const bool r_number = expr_eng_to_number(r.value, &number);

    if (equality) {
        // `price != lower_band` with no such field: a number is never compared with a word, so the word was meant
        // as a field. Nor is it ever a date: that is a condition on the wrong field.
        if (l_number && !r_number && (r.plain_text || r.stamp)) {
            *reason = r.stamp ? ExprEngText::tr("'%1' is a number and '%2' is not")
                                    .arg(ExpressionEngine::value_to_string(l.value), r.text)
                              : ExprEngText::tr("the data has no value for '%1'").arg(r.text);
            return ExprEngTruth::Unknown;
        }
        const bool same = expr_eng_equal_side(l.value, r);
        return expr_eng_truth(op == ExprEngBinaryOp::Eq ? same : !same);
    }

    // Text operators — case-insensitive, because the usual subject is free text
    // (an LLM answer, a headline) whose casing nobody controls.
    if (op == ExprEngBinaryOp::Contains || op == ExprEngBinaryOp::StartsWith || op == ExprEngBinaryOp::EndsWith) {
        if (op == ExprEngBinaryOp::Contains && l.value.isArray()) {
            const QJsonArray items = l.value.toArray();
            return expr_eng_truth(std::any_of(items.cbegin(), items.cend(),
                                              [&](const QJsonValue& item) { return expr_eng_equal_side(item, r); }));
        }
        const QString text = ExpressionEngine::value_to_string(l.value);
        const QString part = r.number_typed ? r.text : ExpressionEngine::value_to_string(r.value); // 0700 is not 700
        return expr_eng_truth(op == ExprEngBinaryOp::Contains     ? text.contains(part, Qt::CaseInsensitive)
                              : op == ExprEngBinaryOp::StartsWith ? text.startsWith(part, Qt::CaseInsensitive)
                                                                  : text.endsWith(part, Qt::CaseInsensitive));
    }

    const std::optional<int> order = ExpressionEngine::compare_order(l.value, r.value);
    if (!order) {
        const QJsonValue& bad = l_number ? r.value : l.value;
        *reason = ExprEngText::tr("'%1' compares numbers and '%2' is not a number")
                      .arg(sign, ExpressionEngine::value_to_string(bad).left(40));
        return ExprEngTruth::Unknown;
    }
    return expr_eng_truth(op == ExprEngBinaryOp::Gt   ? *order > 0
                          : op == ExprEngBinaryOp::Lt ? *order < 0
                          : op == ExprEngBinaryOp::Ge ? *order >= 0
                                                      : *order <= 0);
}

// The sign, for a message about an ordering.
QString expr_eng_op_string(ExprEngBinaryOp op) {
    switch (op) {
        case ExprEngBinaryOp::Gt:
            return QStringLiteral(">");
        case ExprEngBinaryOp::Lt:
            return QStringLiteral("<");
        case ExprEngBinaryOp::Ge:
            return QStringLiteral(">=");
        case ExprEngBinaryOp::Le:
            return QStringLiteral("<=");
        default:
            return {};
    }
}

ExprEngTruth expr_eng_eval_truth(const ExprEngNode& node, const QJsonValue& root, QString* why) {
    if (node.kind == ExprEngNodeKind::Group)
        return expr_eng_eval_truth(*node.left, root, why);

    if (node.kind == ExprEngNodeKind::Operand) {
        const QJsonValue found = expr_eng_as_path(node, root);
        return found.isUndefined() ? expr_eng_eval_truth(*node.left, root, why)
                                   : expr_eng_truth(expr_eng_truthy(found));
    }

    if (node.kind == ExprEngNodeKind::Unary && node.unary_op == ExprEngUnaryOp::Not) {
        const ExprEngTruth t = expr_eng_eval_truth(*node.left, root, why);
        return t == ExprEngTruth::Unknown ? t : expr_eng_truth(t == ExprEngTruth::False);
    }

    if (node.kind == ExprEngNodeKind::Binary) {
        // An unknown clause only matters where it could change the answer. One false clause settles an AND, one true
        // clause settles an OR, whatever else is missing — which also makes `vix != null && vix < 20` the way to say
        // "a missing vix counts as no".
        if (node.binary_op == ExprEngBinaryOp::Or || node.binary_op == ExprEngBinaryOp::And) {
            const bool any = node.binary_op == ExprEngBinaryOp::Or;
            const ExprEngTruth settles = any ? ExprEngTruth::True : ExprEngTruth::False;
            const ExprEngTruth l = expr_eng_eval_truth(*node.left, root, why);
            if (l == settles)
                return settles;
            QString right_why;
            const ExprEngTruth r = expr_eng_eval_truth(*node.right, root, &right_why);
            if (r == settles)
                return settles;
            if (l == ExprEngTruth::Unknown)
                return l;
            if (r == ExprEngTruth::Unknown)
                *why = right_why;
            return r;
        }
        if (node.binary_op != ExprEngBinaryOp::Add && node.binary_op != ExprEngBinaryOp::Sub &&
            node.binary_op != ExprEngBinaryOp::Mul && node.binary_op != ExprEngBinaryOp::Div) {
            QString reason;
            const ExprEngTruth t =
                expr_eng_compare(expr_eng_side(*node.left, root), node.binary_op, expr_eng_side(*node.right, root),
                                 expr_eng_op_string(node.binary_op), &reason);
            if (t == ExprEngTruth::Unknown)
                *why = ExprEngText::tr("Cannot evaluate '%1': %2").arg(node.text, reason);
            return t;
        }
    }

    // A bare path asks whether there is a (non-empty) value: none is a plain "no". A call or a calculation that has no
    // result says nothing.
    const QJsonValue v = expr_eng_eval_node(node, root);
    if (!v.isUndefined() || expr_eng_is_path(node))
        return expr_eng_truth(expr_eng_truthy(v));
    *why = ExprEngText::tr("Cannot evaluate '%1': %2").arg(node.text, expr_eng_why_no_value(node, root));
    return ExprEngTruth::Unknown;
}

} // namespace

// ── Public helpers ─────────────────────────────────────────────────────────

QString ExpressionEngine::number_to_string(double value) {
    if (!std::isfinite(value))
        return QString::number(value); // "inf" / "nan" — nothing better to say
    return QString::number(value, 'g', 15);
}

QString ExpressionEngine::value_to_string(const QJsonValue& value) {
    switch (value.type()) {
        case QJsonValue::String:
            return value.toString();
        case QJsonValue::Double:
            return number_to_string(value.toDouble());
        case QJsonValue::Bool:
            return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        case QJsonValue::Array:
            return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
        case QJsonValue::Object:
            return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
        case QJsonValue::Null:
        case QJsonValue::Undefined:
            break;
    }
    return {};
}

std::optional<int> ExpressionEngine::compare_order(const QJsonValue& a, const QJsonValue& b) {
    double x = 0.0;
    double y = 0.0;
    if (expr_eng_to_number(a, &x) && expr_eng_to_number(b, &y))
        return x < y ? -1 : x > y ? 1 : 0;
    qint64 s = 0;
    qint64 t = 0;
    const ExprEngClock kind = expr_eng_clock(a, &s);
    if (kind == ExprEngClock::None || kind != expr_eng_clock(b, &t))
        return std::nullopt;
    return s < t ? -1 : s > t ? 1 : 0;
}

ExpressionEngine::Truth ExpressionEngine::evaluate_truth(const QString& expression, const QJsonValue& data,
                                                         QString* why) {
    const QString expr = expr_eng_strip_wrapper(expression);
    if (expr.isEmpty())
        return Truth::False;

    const QJsonObject context = data.isObject() ? data.toObject() : QJsonObject{{QStringLiteral("value"), data}};
    const QJsonValue root(context);
    QString reason;
    const ExprEngNodePtr ast = expr_eng_parse(expr, &root, &reason);
    const Truth t = ast ? expr_eng_eval_truth(*ast, root, &reason) : Truth::Unknown;
    if (t == Truth::Unknown && why)
        *why = reason;
    return t;
}

bool ExpressionEngine::evaluate_condition(const QString& expression, const QJsonValue& data) {
    return evaluate_truth(expression, data) == Truth::True;
}

bool ExpressionEngine::evaluate_condition(const QString& expression, const QJsonValue& data, QString* error) {
    // First as the check before a run sees it, without the data: the same mistakes are found in both places.
    QString reason = condition_syntax_error(expression);
    const Truth t = reason.isEmpty() ? evaluate_truth(expression, data, &reason) : Truth::Unknown;
    if (t == Truth::Unknown && error)
        *error = reason;
    return t == Truth::True;
}

QString ExpressionEngine::condition_syntax_error(const QString& expression) {
    const QString expr = expr_eng_strip_wrapper(expression);
    if (expr.isEmpty())
        return {};
    QString err;
    expr_eng_parse(expr, nullptr, &err);
    return err;
}

QJsonValue ExpressionEngine::evaluate(const QJsonValue& param_value, const QJsonObject& context) {
    return evaluate(param_value, context, nullptr);
}

QJsonValue ExpressionEngine::evaluate(const QJsonValue& param_value, const QJsonObject& context, QStringList* missing) {
    if (!param_value.isString())
        return param_value;

    QString str = param_value.toString();

    // Full expression: ={{...}} (a single expression — not "={{a}} text {{b}}")
    if (str.startsWith(QLatin1String("={{")) && str.endsWith(QLatin1String("}}")) &&
        str.indexOf(QLatin1String("}}")) == str.length() - 2) {
        QString expr = str.mid(3, str.length() - 5).trimmed();
        return resolve_expression(expr, context);
    }
    if (str.startsWith(QLatin1String("={{")))
        str = str.mid(1); // "={{a}} and {{b}}" — the leading '=' only marks it as an expression

    // Template interpolation: text with {{...}} placeholders
    static const QRegularExpression re(QStringLiteral(R"(\{\{(.+?)\}\})"));
    auto it = re.globalMatch(str);
    if (!it.hasNext())
        return param_value; // no templates

    // Put together piece by piece, so that braces inside a value are never taken for a placeholder.
    QString result;
    qsizetype done = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString expr = match.captured(1).trimmed();
        const QJsonValue resolved = resolve_expression(expr, context);

        // A placeholder with no value becomes empty text and is reported — it used to print the word "null" into the
        // message ("AAPL is at null").
        result += str.mid(done, match.capturedStart() - done);
        done = match.capturedEnd();
        if (!expr_eng_no_value(resolved))
            result += value_to_string(resolved);
        else if (missing && !missing->contains(expr))
            missing->append(expr);
    }
    return QJsonValue(result + str.mid(done));
}

QJsonObject ExpressionEngine::resolve_params(const QJsonObject& params, const QJsonObject& context) {
    QJsonObject resolved;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
        resolved[it.key()] = evaluate(it.value(), context);
    }
    return resolved;
}

QJsonValue ExpressionEngine::resolve_expression(const QString& expr, const QJsonObject& context) {
    const QJsonValue root(context);
    QString err;
    const ExprEngNodePtr ast = expr_eng_parse(expr, &root, &err);
    // As a path first, which is all a template could hold before: {{EURUSD=X}} is a quote and no comparison, {{2024}}
    // in data by year is not the number. Only a function call is never a path: isEmpty(items) would ask the whole
    // input.
    if (!ast || !ast->evaluate_only) {
        const QJsonValue found = resolve_path(root, expr);
        if (!found.isUndefined())
            return found;
    }
    return ast ? expr_eng_value(*ast, root) : expr_eng_undefined();
}

QJsonValue ExpressionEngine::resolve_path(const QJsonValue& root, const QString& path_in) {
    QString path = path_in.trimmed();
    if (path == QLatin1String("$input"))
        return root;
    if (path.startsWith(QLatin1String("$input.")))
        path = path.mid(7);
    else if (path.startsWith(QLatin1String("$input[")))
        path = path.mid(6);
    else if (path.startsWith(QLatin1Char('$')))
        path = path.mid(1);
    if (path.isEmpty())
        return root;

    QJsonValue current = root;
    for (const QString& raw_segment : expr_eng_split_top(path, QLatin1Char('.'))) {
        const QString seg = raw_segment.trimmed();
        if (seg.isEmpty())
            continue;

        // A key as it is written: `Price [USD]` is a name too.
        const QJsonValue key_value = current.isObject() ? current.toObject().value(seg) : expr_eng_undefined();
        if (!key_value.isUndefined()) {
            current = key_value;
            continue;
        }

        // Helper call: sum(), toUpper(), round(2), contains("x"), ...
        QString helper;
        QString arg;
        if (expr_eng_split_call(seg, &helper, &arg)) {
            const ExprEngHelperSpec* spec = expr_eng_find_helper(helper);
            if (!spec || (arg.isEmpty() && spec->min_args > 0))
                return expr_eng_undefined();
            QJsonValue value;
            if (expr_eng_is_quoted(arg))
                value = arg.mid(1, arg.size() - 2);
            else if (!arg.isEmpty())
                value = arg;
            double number = 0.0;
            if (!spec->plain_arg && expr_eng_to_number(value, &number))
                value = number; // round(2)
            current = call_extension(helper, current, value);
            if (current.isUndefined())
                return expr_eng_undefined(); // no such helper for this value type, or no result
            continue;
        }

        // key, key[0], key["a"][1], [0]
        qsizetype open = seg.indexOf(QLatin1Char('['));
        const QString name = open < 0 ? seg : seg.left(open).trimmed();
        if (!name.isEmpty()) {
            if (name == QLatin1String("length") && current.isArray())
                current = static_cast<int>(current.toArray().size());
            else if (name == QLatin1String("length") && current.isString())
                current = static_cast<int>(current.toString().size());
            else
                current = expr_eng_lookup(current, name);
        }
        while (open >= 0) {
            const qsizetype close = seg.indexOf(QLatin1Char(']'), open);
            if (close < 0)
                return expr_eng_undefined(); // unbalanced subscript
            QString key = seg.mid(open + 1, close - open - 1).trimmed();
            if (expr_eng_is_quoted(key))
                key = key.mid(1, key.size() - 2);
            current = expr_eng_lookup(current, key);
            open = seg.indexOf(QLatin1Char('['), close);
            // `prices[0] - 5` is a calculation; read as a path it was prices[0].
            if (!seg.mid(close + 1, (open < 0 ? seg.size() : open) - close - 1).trimmed().isEmpty())
                return expr_eng_undefined();
        }

        if (current.isUndefined())
            return expr_eng_undefined(); // path not found
    }

    return current;
}

} // namespace fincept::workflow
