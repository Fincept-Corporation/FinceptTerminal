#include "services/workflow/ExpressionEngine.h"

#include "services/workflow/Extensions.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>

#include <cmath>
#include <memory>
#include <vector>

namespace fincept::workflow {

namespace {

// ── File-unique helpers (this TU is compiled in unity batches) ─────────────

constexpr int kExprEngMaxDepth = 64;

QJsonValue expr_eng_undefined() {
    return QJsonValue(QJsonValue::Undefined);
}

bool expr_eng_is_quoted(const QString& t) {
    return t.size() >= 2 && ((t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"'))) ||
                             (t.startsWith(QLatin1Char('\'')) && t.endsWith(QLatin1Char('\''))));
}

bool expr_eng_is_ascii_alpha(QChar c) {
    const ushort u = c.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

bool expr_eng_is_ascii_digit(QChar c) {
    const ushort u = c.unicode();
    return u >= '0' && u <= '9';
}

bool expr_eng_is_ident_start(QChar c) {
    return expr_eng_is_ascii_alpha(c) || c == QLatin1Char('_');
}

bool expr_eng_is_ident_cont(QChar c) {
    return expr_eng_is_ident_start(c) || expr_eng_is_ascii_digit(c);
}

// Strip a single outer ={{ ... }} or {{ ... }} wrapper (for conditions).
QString expr_eng_strip_wrapper(const QString& expression) {
    QString expr = expression.trimmed();
    if (expr.startsWith(QLatin1String("={{")) && expr.endsWith(QLatin1String("}}"))) {
        expr = expr.mid(3, expr.length() - 5).trimmed();
    } else if (expr.startsWith(QLatin1String("{{")) && expr.endsWith(QLatin1String("}}")) &&
               expr.count(QLatin1String("{{")) == 1) {
        expr = expr.mid(2, expr.length() - 4).trimmed();
    }
    return expr;
}

// Split `s` at every top-level `sep` — i.e. not inside quotes, (), [] or {}.
QStringList expr_eng_split_top(const QString& s, QChar sep) {
    QStringList parts;
    QString cur;
    int depth = 0;
    QChar quote;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (!quote.isNull()) {
            cur += c;
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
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

// One lookup step: object key, or array index (negative counts from the end).
QJsonValue expr_eng_lookup(const QJsonValue& v, const QString& key) {
    if (v.isObject())
        return v.toObject().value(key);
    if (v.isArray()) {
        bool ok = false;
        int idx = key.toInt(&ok);
        const QJsonArray arr = v.toArray();
        if (ok && idx < 0)
            idx += arr.size();
        if (ok && idx >= 0 && idx < arr.size())
            return arr.at(idx);
    }
    return expr_eng_undefined();
}

// A literal argument inside `name(...)` for legacy resolve_path().
QJsonValue expr_eng_parse_arg(const QString& text) {
    const QString t = text.trimmed();
    if (t.isEmpty())
        return QJsonValue();
    if (expr_eng_is_quoted(t))
        return t.mid(1, t.size() - 2);
    if (t == QLatin1String("true"))
        return true;
    if (t == QLatin1String("false"))
        return false;
    bool ok = false;
    const double d = t.toDouble(&ok);
    if (ok && std::isfinite(d))
        return d;
    return t;
}

// Numbers, and strings that are plainly numeric ("12.5", "-3"), count as numbers.
bool expr_eng_to_number(const QJsonValue& v, double* out) {
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::isfinite(d)) {
            *out = d;
            return true;
        }
        return false;
    }
    if (v.isString()) {
        const QString s = v.toString().trimmed();
        if (s.isEmpty())
            return false;
        const QChar first = s[0];
        if (!(expr_eng_is_ascii_digit(first) || first == QLatin1Char('-') || first == QLatin1Char('+') ||
              first == QLatin1Char('.'))) {
            return false; // keeps "inf" / "nan" / "e5" from parsing as numbers
        }
        bool ok = false;
        const double d = s.toDouble(&ok);
        if (ok && std::isfinite(d)) {
            *out = d;
            return true;
        }
    }
    return false;
}

QJsonValue expr_eng_lookup_value(const QJsonValue& target, const QJsonValue& key) {
    if (target.isArray()) {
        double d = 0.0;
        if (!expr_eng_to_number(key, &d) || std::floor(d) != d)
            return expr_eng_undefined();
        const QJsonArray arr = target.toArray();
        const double max_idx = static_cast<double>(arr.size());
        if (d < -max_idx || d >= max_idx)
            return expr_eng_undefined();
        int idx = static_cast<int>(d);
        if (idx < 0)
            idx += arr.size();
        if (idx >= 0 && idx < arr.size())
            return arr.at(idx);
        return expr_eng_undefined();
    }
    if (target.isObject()) {
        if (key.isString())
            return target.toObject().value(key.toString());
        if (key.isDouble())
            return target.toObject().value(ExpressionEngine::number_to_string(key.toDouble()));
    }
    return expr_eng_undefined();
}

bool expr_eng_truthy(const QJsonValue& v) {
    if (v.isBool())
        return v.toBool();
    if (v.isDouble())
        return v.toDouble() != 0.0;
    if (v.isString())
        return !v.toString().isEmpty() && v.toString() != QLatin1String("false");
    return !v.isNull() && !v.isUndefined();
}

bool expr_eng_compare(const QJsonValue& l, const QString& op, const QJsonValue& r) {
    // Text operators — case-insensitive, because the usual subject is free text
    // (an LLM answer, a headline) whose casing nobody controls.
    if (op == QLatin1String("contains")) {
        if (l.isArray()) {
            for (const QJsonValue& item : l.toArray()) {
                if (expr_eng_compare(item, QStringLiteral("=="), r))
                    return true;
            }
            return false;
        }
        return ExpressionEngine::value_to_string(l).contains(ExpressionEngine::value_to_string(r), Qt::CaseInsensitive);
    }
    if (op == QLatin1String("startsWith")) {
        return ExpressionEngine::value_to_string(l).startsWith(ExpressionEngine::value_to_string(r),
                                                               Qt::CaseInsensitive);
    }
    if (op == QLatin1String("endsWith")) {
        return ExpressionEngine::value_to_string(l).endsWith(ExpressionEngine::value_to_string(r), Qt::CaseInsensitive);
    }

    double a = 0.0;
    double b = 0.0;
    if (expr_eng_to_number(l, &a) && expr_eng_to_number(r, &b)) {
        if (op == QLatin1String(">"))
            return a > b;
        if (op == QLatin1String("<"))
            return a < b;
        if (op == QLatin1String(">="))
            return a >= b;
        if (op == QLatin1String("<="))
            return a <= b;
        if (op == QLatin1String("=="))
            return a == b;
        if (op == QLatin1String("!="))
            return a != b;
        return false;
    }

    const bool l_null = l.isNull() || l.isUndefined();
    const bool r_null = r.isNull() || r.isUndefined();
    if (l_null || r_null) {
        if (op == QLatin1String("=="))
            return l_null && r_null;
        if (op == QLatin1String("!="))
            return l_null != r_null;
        return false; // ordering against a missing value is never true
    }

    if (l.isBool() && r.isBool()) {
        if (op == QLatin1String("=="))
            return l.toBool() == r.toBool();
        if (op == QLatin1String("!="))
            return l.toBool() != r.toBool();
    }

    const int c = ExpressionEngine::value_to_string(l).compare(ExpressionEngine::value_to_string(r));
    if (op == QLatin1String("=="))
        return c == 0;
    if (op == QLatin1String("!="))
        return c != 0;
    if (op == QLatin1String(">"))
        return c > 0;
    if (op == QLatin1String("<"))
        return c < 0;
    if (op == QLatin1String(">="))
        return c >= 0;
    if (op == QLatin1String("<="))
        return c <= 0;
    return false;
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
        {"volatility", 1, 1},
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

QJsonValue expr_eng_finite_or_undefined(double d) {
    if (!std::isfinite(d))
        return expr_eng_undefined();
    return d == 0.0 ? 0.0 : d;
}

QJsonValue expr_eng_eval_func(const QString& name, const std::vector<QJsonValue>& args) {
    const auto num_at = [&](size_t i, double* out) { return i < args.size() && expr_eng_to_number(args[i], out); };
    const auto present = [&](size_t i) { return i < args.size() && !args[i].isNull() && !args[i].isUndefined(); };

    // Number / math
    if (name == QLatin1String("abs")) {
        double v = 0.0;
        return num_at(0, &v) ? expr_eng_finite_or_undefined(NumberExt::abs(v)) : expr_eng_undefined();
    }
    if (name == QLatin1String("round")) {
        double v = 0.0;
        if (!num_at(0, &v))
            return expr_eng_undefined();
        int decimals = 2;
        if (args.size() >= 2) {
            double d = 0.0;
            if (!num_at(1, &d))
                return expr_eng_undefined();
            decimals = static_cast<int>(d);
        }
        return expr_eng_finite_or_undefined(NumberExt::round(v, decimals));
    }
    if (name == QLatin1String("floor")) {
        double v = 0.0;
        return num_at(0, &v) ? expr_eng_finite_or_undefined(NumberExt::floor(v)) : expr_eng_undefined();
    }
    if (name == QLatin1String("ceil")) {
        double v = 0.0;
        return num_at(0, &v) ? expr_eng_finite_or_undefined(NumberExt::ceil(v)) : expr_eng_undefined();
    }
    if (name == QLatin1String("clamp")) {
        double v = 0.0;
        double lo = 0.0;
        double hi = 0.0;
        if (!num_at(0, &v) || !num_at(1, &lo) || !num_at(2, &hi))
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(NumberExt::clamp(v, lo, hi));
    }
    if (name == QLatin1String("sqrt")) {
        double v = 0.0;
        if (!num_at(0, &v) || v < 0.0)
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(std::sqrt(v));
    }
    if (name == QLatin1String("pow")) {
        double base = 0.0;
        double exp = 0.0;
        if (!num_at(0, &base) || !num_at(1, &exp))
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(std::pow(base, exp));
    }
    if (name == QLatin1String("calculateReturn")) {
        double old_v = 0.0;
        double new_v = 0.0;
        if (!num_at(0, &old_v) || !num_at(1, &new_v))
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(NumberExt::calculate_return(old_v, new_v));
    }
    if (name == QLatin1String("formatCurrency")) {
        double v = 0.0;
        if (!num_at(0, &v))
            return expr_eng_undefined();
        const QString currency = args.size() >= 2 ? ExpressionEngine::value_to_string(args[1]) : QString();
        return NumberExt::format_currency(v, currency);
    }
    if (name == QLatin1String("formatPercent")) {
        double v = 0.0;
        if (!num_at(0, &v))
            return expr_eng_undefined();
        int decimals = 2;
        if (args.size() >= 2) {
            double d = 0.0;
            if (!num_at(1, &d))
                return expr_eng_undefined();
            decimals = static_cast<int>(d);
        }
        return NumberExt::format_percent(v, decimals);
    }

    // Variadic numeric or array aggregates: min / max / sum
    if (name == QLatin1String("min") || name == QLatin1String("max") || name == QLatin1String("sum")) {
        if (!args.empty() && args[0].isArray()) {
            const QJsonArray arr = args[0].toArray();
            const QString field = args.size() >= 2 ? ExpressionEngine::value_to_string(args[1]) : QString();
            if (name == QLatin1String("min"))
                return ArrayExt::min(arr, field);
            if (name == QLatin1String("max"))
                return ArrayExt::max(arr, field);
            return ArrayExt::sum(arr, field);
        }
        if (args.empty())
            return expr_eng_undefined();
        double acc = 0.0;
        if (!num_at(0, &acc))
            return expr_eng_undefined();
        for (size_t i = 1; i < args.size(); ++i) {
            double v = 0.0;
            if (!num_at(i, &v))
                return expr_eng_undefined();
            if (name == QLatin1String("min"))
                acc = std::min(acc, v);
            else if (name == QLatin1String("max"))
                acc = std::max(acc, v);
            else
                acc += v;
        }
        return expr_eng_finite_or_undefined(acc);
    }

    // Array
    if (name == QLatin1String("first"))
        return args[0].isArray() ? ArrayExt::first(args[0].toArray()) : expr_eng_undefined();
    if (name == QLatin1String("last"))
        return args[0].isArray() ? ArrayExt::last(args[0].toArray()) : expr_eng_undefined();
    if (name == QLatin1String("average") || name == QLatin1String("avg")) {
        if (!args[0].isArray())
            return expr_eng_undefined();
        const QString field = args.size() >= 2 ? ExpressionEngine::value_to_string(args[1]) : QString();
        return ArrayExt::average(args[0].toArray(), field);
    }
    if (name == QLatin1String("unique")) {
        if (!args[0].isArray())
            return expr_eng_undefined();
        const QString field = args.size() >= 2 ? ExpressionEngine::value_to_string(args[1]) : QString();
        return QJsonValue(ArrayExt::unique(args[0].toArray(), field));
    }
    if (name == QLatin1String("pluck")) {
        if (!args[0].isArray())
            return expr_eng_undefined();
        return QJsonValue(ArrayExt::pluck(args[0].toArray(), ExpressionEngine::value_to_string(args[1])));
    }
    if (name == QLatin1String("returns"))
        return args[0].isArray() ? QJsonValue(ArrayExt::returns(args[0].toArray())) : expr_eng_undefined();
    if (name == QLatin1String("volatility"))
        return args[0].isArray() ? QJsonValue(ArrayExt::volatility(args[0].toArray())) : expr_eng_undefined();
    if (name == QLatin1String("filterBy")) {
        if (!args[0].isArray())
            return expr_eng_undefined();
        return QJsonValue(ArrayExt::filter_by(args[0].toArray(), ExpressionEngine::value_to_string(args[1]), args[2]));
    }
    if (name == QLatin1String("sortBy")) {
        if (!args[0].isArray())
            return expr_eng_undefined();
        const bool asc = args.size() >= 3 ? expr_eng_truthy(args[2]) : true;
        return QJsonValue(ArrayExt::sort_by(args[0].toArray(), ExpressionEngine::value_to_string(args[1]), asc));
    }

    // String
    if (name == QLatin1String("toLower") || name == QLatin1String("lower"))
        return present(0) ? QJsonValue(StringExt::to_lower(ExpressionEngine::value_to_string(args[0])))
                          : expr_eng_undefined();
    if (name == QLatin1String("toUpper") || name == QLatin1String("upper"))
        return present(0) ? QJsonValue(StringExt::to_upper(ExpressionEngine::value_to_string(args[0])))
                          : expr_eng_undefined();
    if (name == QLatin1String("trim"))
        return present(0) ? QJsonValue(StringExt::trim(ExpressionEngine::value_to_string(args[0])))
                          : expr_eng_undefined();
    if (name == QLatin1String("split")) {
        if (!present(0) || !present(1))
            return expr_eng_undefined();
        return QJsonValue(QJsonArray::fromStringList(
            StringExt::split(ExpressionEngine::value_to_string(args[0]), ExpressionEngine::value_to_string(args[1]))));
    }
    if (name == QLatin1String("replace")) {
        if (!present(0) || !present(1) || !present(2))
            return expr_eng_undefined();
        return StringExt::replace(ExpressionEngine::value_to_string(args[0]),
                                  ExpressionEngine::value_to_string(args[1]),
                                  ExpressionEngine::value_to_string(args[2]));
    }
    if (name == QLatin1String("contains")) {
        if (args[0].isArray()) {
            for (const QJsonValue& item : args[0].toArray()) {
                if (expr_eng_compare(item, QStringLiteral("=="), args[1]))
                    return true;
            }
            return false;
        }
        if (!present(0) || !present(1))
            return false;
        return StringExt::contains(ExpressionEngine::value_to_string(args[0]),
                                   ExpressionEngine::value_to_string(args[1]));
    }
    if (name == QLatin1String("startsWith")) {
        if (!present(0) || !present(1))
            return false;
        return StringExt::starts_with(ExpressionEngine::value_to_string(args[0]),
                                      ExpressionEngine::value_to_string(args[1]));
    }
    if (name == QLatin1String("endsWith")) {
        if (!present(0) || !present(1))
            return false;
        return StringExt::ends_with(ExpressionEngine::value_to_string(args[0]),
                                    ExpressionEngine::value_to_string(args[1]));
    }
    if (name == QLatin1String("isTicker"))
        return present(0) ? QJsonValue(StringExt::is_ticker(ExpressionEngine::value_to_string(args[0]))) : false;
    if (name == QLatin1String("toSymbol"))
        return present(0) ? QJsonValue(StringExt::to_symbol(ExpressionEngine::value_to_string(args[0])))
                          : expr_eng_undefined();

    // General / object
    if (name == QLatin1String("length") || name == QLatin1String("len")) {
        if (args[0].isArray())
            return ArrayExt::length(args[0].toArray());
        if (args[0].isString())
            return StringExt::length(args[0].toString());
        if (args[0].isObject())
            return static_cast<int>(args[0].toObject().size());
        return 0;
    }
    if (name == QLatin1String("isEmpty")) {
        if (args[0].isArray())
            return ArrayExt::is_empty(args[0].toArray());
        if (args[0].isString())
            return StringExt::is_empty(args[0].toString());
        if (args[0].isObject())
            return ObjectExt::is_empty(args[0].toObject());
        return args[0].isNull() || args[0].isUndefined();
    }
    if (name == QLatin1String("keys"))
        return args[0].isObject() ? QJsonValue(QJsonArray::fromStringList(ObjectExt::keys(args[0].toObject())))
                                  : expr_eng_undefined();
    if (name == QLatin1String("values"))
        return args[0].isObject() ? QJsonValue(ObjectExt::values(args[0].toObject())) : expr_eng_undefined();
    if (name == QLatin1String("hasField"))
        return args[0].isObject()
                   ? QJsonValue(ObjectExt::has_field(args[0].toObject(), ExpressionEngine::value_to_string(args[1])))
                   : false;
    if (name == QLatin1String("merge")) {
        if (!args[0].isObject() || !args[1].isObject())
            return expr_eng_undefined();
        return QJsonValue(ObjectExt::merge(args[0].toObject(), args[1].toObject()));
    }

    return expr_eng_undefined();
}

// ── Lexer ──────────────────────────────────────────────────────────────────

enum class ExprEngTokKind {
    End,
    Number,
    String,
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
};

struct ExprEngToken {
    ExprEngTokKind kind = ExprEngTokKind::End;
    QString text;
    double number = 0.0;
    bool boolean = false;
    bool from_dollar = false;
};

bool expr_eng_tokenize(const QString& input, std::vector<ExprEngToken>* out, QString* error) {
    out->clear();
    const int n = static_cast<int>(input.size());
    int i = 0;

    while (i < n) {
        const QChar c = input[i];
        if (c.isSpace()) {
            ++i;
            continue;
        }

        // Two-character tokens
        if (i + 1 < n) {
            const QChar next = input[i + 1];
            if (c == QLatin1Char('&') && next == QLatin1Char('&')) {
                out->push_back({ExprEngTokKind::AndAnd, QStringLiteral("&&")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('|') && next == QLatin1Char('|')) {
                out->push_back({ExprEngTokKind::OrOr, QStringLiteral("||")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('=') && next == QLatin1Char('=')) {
                out->push_back({ExprEngTokKind::EqEq, QStringLiteral("==")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('!') && next == QLatin1Char('=')) {
                out->push_back({ExprEngTokKind::NotEq, QStringLiteral("!="), 0.0, false, false});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('>') && next == QLatin1Char('=')) {
                out->push_back({ExprEngTokKind::Ge, QStringLiteral(">=")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('<') && next == QLatin1Char('=')) {
                out->push_back({ExprEngTokKind::Le, QStringLiteral("<=")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('{') && next == QLatin1Char('{')) {
                out->push_back({ExprEngTokKind::OpenBrace2, QStringLiteral("{{")});
                i += 2;
                continue;
            }
            if (c == QLatin1Char('}') && next == QLatin1Char('}')) {
                out->push_back({ExprEngTokKind::CloseBrace2, QStringLiteral("}}")});
                i += 2;
                continue;
            }
        }

        // Single-character punctuation & operators
        switch (c.unicode()) {
            case '(':
                out->push_back({ExprEngTokKind::LParen, QString(c)});
                ++i;
                continue;
            case ')':
                out->push_back({ExprEngTokKind::RParen, QString(c)});
                ++i;
                continue;
            case '[':
                out->push_back({ExprEngTokKind::LBracket, QString(c)});
                ++i;
                continue;
            case ']':
                out->push_back({ExprEngTokKind::RBracket, QString(c)});
                ++i;
                continue;
            case '.':
                if (i + 1 < n && expr_eng_is_ascii_digit(input[i + 1]))
                    break; // leading-dot number (.5)
                out->push_back({ExprEngTokKind::Dot, QString(c)});
                ++i;
                continue;
            case ',':
                out->push_back({ExprEngTokKind::Comma, QString(c)});
                ++i;
                continue;
            case '+':
                out->push_back({ExprEngTokKind::Plus, QString(c)});
                ++i;
                continue;
            case '-':
                out->push_back({ExprEngTokKind::Minus, QString(c)});
                ++i;
                continue;
            case '*':
                out->push_back({ExprEngTokKind::Star, QString(c)});
                ++i;
                continue;
            case '/':
                out->push_back({ExprEngTokKind::Slash, QString(c)});
                ++i;
                continue;
            case '!':
                out->push_back({ExprEngTokKind::Bang, QString(c)});
                ++i;
                continue;
            case '>':
                out->push_back({ExprEngTokKind::Gt, QString(c)});
                ++i;
                continue;
            case '<':
                out->push_back({ExprEngTokKind::Lt, QString(c)});
                ++i;
                continue;
            case '=':
                out->push_back({ExprEngTokKind::EqEq, QStringLiteral("==")});
                ++i;
                continue;
            case '&':
                *error = QStringLiteral("unexpected '&' (did you mean '&&'?)");
                return false;
            case '|':
                *error = QStringLiteral("unexpected '|' (did you mean '||'?)");
                return false;
            default:
                break;
        }

        // String literal
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const QChar quote = c;
            ++i;
            QString value;
            bool closed = false;
            while (i < n) {
                const QChar ch = input[i++];
                if (ch == QLatin1Char('\\') && i < n) {
                    const QChar esc = input[i++];
                    switch (esc.unicode()) {
                        case 'n':
                            value += QLatin1Char('\n');
                            break;
                        case 'r':
                            value += QLatin1Char('\r');
                            break;
                        case 't':
                            value += QLatin1Char('\t');
                            break;
                        case '\\':
                        case '"':
                        case '\'':
                            value += esc;
                            break;
                        default:
                            value += esc;
                            break;
                    }
                    continue;
                }
                if (ch == quote) {
                    closed = true;
                    break;
                }
                value += ch;
            }
            if (!closed) {
                *error = QStringLiteral("unterminated string literal");
                return false;
            }
            out->push_back({ExprEngTokKind::String, value});
            continue;
        }

        // Number literal (digits, optional fractional part when followed by digit, optional exponent)
        if (expr_eng_is_ascii_digit(c) ||
            (c == QLatin1Char('.') && i + 1 < n && expr_eng_is_ascii_digit(input[i + 1]))) {
            const int start = i;
            while (i < n && expr_eng_is_ascii_digit(input[i]))
                ++i;
            if (i < n && input[i] == QLatin1Char('.') && i + 1 < n && expr_eng_is_ascii_digit(input[i + 1])) {
                ++i;
                while (i < n && expr_eng_is_ascii_digit(input[i]))
                    ++i;
            }
            if (i < n && (input[i] == QLatin1Char('e') || input[i] == QLatin1Char('E'))) {
                int j = i + 1;
                if (j < n && (input[j] == QLatin1Char('+') || input[j] == QLatin1Char('-')))
                    ++j;
                if (j < n && expr_eng_is_ascii_digit(input[j])) {
                    i = j;
                    while (i < n && expr_eng_is_ascii_digit(input[i]))
                        ++i;
                }
            }
            const QString raw = input.mid(start, i - start);
            bool ok = false;
            const double val = raw.toDouble(&ok);
            if (!ok || !std::isfinite(val)) {
                *error = QStringLiteral("invalid number '%1'").arg(raw);
                return false;
            }
            ExprEngToken tok;
            tok.kind = ExprEngTokKind::Number;
            tok.text = raw;
            tok.number = val;
            out->push_back(tok);
            continue;
        }

        // Identifier (optionally prefixed with '$')
        if (c == QLatin1Char('$') || expr_eng_is_ident_start(c)) {
            bool from_dollar = false;
            if (c == QLatin1Char('$')) {
                from_dollar = true;
                ++i;
                if (i >= n || !expr_eng_is_ident_start(input[i])) {
                    *error = QStringLiteral("expected identifier after '$'");
                    return false;
                }
            }
            const int start = i;
            while (i < n && expr_eng_is_ident_cont(input[i]))
                ++i;
            const QString name = input.mid(start, i - start);
            if (!from_dollar) {
                if (name == QLatin1String("true")) {
                    out->push_back({ExprEngTokKind::Bool, name, 0.0, true, false});
                    continue;
                }
                if (name == QLatin1String("false")) {
                    out->push_back({ExprEngTokKind::Bool, name, 0.0, false, false});
                    continue;
                }
                if (name == QLatin1String("null")) {
                    out->push_back({ExprEngTokKind::Null, name});
                    continue;
                }
            }
            ExprEngToken tok;
            tok.kind = ExprEngTokKind::Ident;
            tok.text = name;
            tok.from_dollar = from_dollar;
            out->push_back(tok);
            continue;
        }

        *error = QStringLiteral("unexpected character '%1'").arg(c);
        return false;
    }

    out->push_back({ExprEngTokKind::End, {}});
    return true;
}

// ── AST ────────────────────────────────────────────────────────────────────

enum class ExprEngNodeKind {
    Literal,
    Root,
    Ident,
    Member,
    Index,
    MethodCall,
    FuncCall,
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
    bool from_dollar = false;
    ExprEngUnaryOp unary_op = ExprEngUnaryOp::Not;
    ExprEngBinaryOp binary_op = ExprEngBinaryOp::Eq;
    ExprEngNodePtr left;
    ExprEngNodePtr right;
    std::vector<ExprEngNodePtr> args;
};

// ── Recursive-descent parser ───────────────────────────────────────────────

class ExprEngParser {
  public:
    explicit ExprEngParser(const std::vector<ExprEngToken>& tokens) : tokens_(tokens) {}

    ExprEngNodePtr parse(QString* error) {
        error_ = error;
        ExprEngNodePtr root = parse_or();
        if (!root)
            return nullptr;
        if (peek().kind != ExprEngTokKind::End) {
            fail(QStringLiteral("unexpected token '%1'").arg(peek().text));
            return nullptr;
        }
        return root;
    }

  private:
    const std::vector<ExprEngToken>& tokens_;
    size_t pos_ = 0;
    int depth_ = 0;
    QString* error_ = nullptr;

    const ExprEngToken& peek(size_t offset = 0) const {
        const size_t idx = pos_ + offset;
        return idx < tokens_.size() ? tokens_[idx] : tokens_.back();
    }

    const ExprEngToken& advance() {
        const ExprEngToken& tok = peek();
        if (pos_ + 1 < tokens_.size())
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
        if (error_ && error_->isEmpty())
            *error_ = msg;
    }

    bool enter_depth() {
        if (++depth_ > kExprEngMaxDepth) {
            fail(QStringLiteral("expression nesting too deep"));
            return false;
        }
        return true;
    }

    void leave_depth() { --depth_; }

    static bool is_comparison_word(const ExprEngToken& tok, ExprEngBinaryOp* op) {
        if (tok.kind != ExprEngTokKind::Ident || tok.from_dollar)
            return false;
        const QString lower = tok.text.toLower();
        if (lower == QLatin1String("contains")) {
            *op = ExprEngBinaryOp::Contains;
            return true;
        }
        if (lower == QLatin1String("startswith")) {
            *op = ExprEngBinaryOp::StartsWith;
            return true;
        }
        if (lower == QLatin1String("endswith")) {
            *op = ExprEngBinaryOp::EndsWith;
            return true;
        }
        return false;
    }

    static bool is_field_token(const ExprEngToken& tok) {
        return tok.kind == ExprEngTokKind::Ident || tok.kind == ExprEngTokKind::Bool ||
               tok.kind == ExprEngTokKind::Null;
    }

    bool parse_arg_list(std::vector<ExprEngNodePtr>* args) {
        if (match(ExprEngTokKind::RParen))
            return true;
        for (;;) {
            ExprEngNodePtr arg = parse_or();
            if (!arg)
                return false;
            args->push_back(std::move(arg));
            if (match(ExprEngTokKind::Comma))
                continue;
            if (match(ExprEngTokKind::RParen))
                return true;
            fail(QStringLiteral("expected ',' or ')' in argument list"));
            return false;
        }
    }

    ExprEngNodePtr parse_or() {
        if (!enter_depth())
            return nullptr;
        ExprEngNodePtr left = parse_and();
        while (left && match(ExprEngTokKind::OrOr)) {
            ExprEngNodePtr right = parse_and();
            if (!right) {
                leave_depth();
                return nullptr;
            }
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Binary;
            node->binary_op = ExprEngBinaryOp::Or;
            node->left = std::move(left);
            node->right = std::move(right);
            left = std::move(node);
        }
        leave_depth();
        return left;
    }

    ExprEngNodePtr parse_and() {
        ExprEngNodePtr left = parse_comparison();
        while (left && match(ExprEngTokKind::AndAnd)) {
            ExprEngNodePtr right = parse_comparison();
            if (!right)
                return nullptr;
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Binary;
            node->binary_op = ExprEngBinaryOp::And;
            node->left = std::move(left);
            node->right = std::move(right);
            left = std::move(node);
        }
        return left;
    }

    ExprEngNodePtr parse_comparison() {
        ExprEngNodePtr left = parse_additive();
        while (left) {
            ExprEngBinaryOp op = ExprEngBinaryOp::Eq;
            bool matched = true;
            switch (peek().kind) {
                case ExprEngTokKind::EqEq:
                    op = ExprEngBinaryOp::Eq;
                    advance();
                    break;
                case ExprEngTokKind::NotEq:
                    op = ExprEngBinaryOp::Ne;
                    advance();
                    break;
                case ExprEngTokKind::Gt:
                    op = ExprEngBinaryOp::Gt;
                    advance();
                    break;
                case ExprEngTokKind::Lt:
                    op = ExprEngBinaryOp::Lt;
                    advance();
                    break;
                case ExprEngTokKind::Ge:
                    op = ExprEngBinaryOp::Ge;
                    advance();
                    break;
                case ExprEngTokKind::Le:
                    op = ExprEngBinaryOp::Le;
                    advance();
                    break;
                default:
                    if (is_comparison_word(peek(), &op))
                        advance();
                    else
                        matched = false;
                    break;
            }
            if (!matched)
                break;

            ExprEngNodePtr right = parse_additive();
            if (!right)
                return nullptr;
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Binary;
            node->binary_op = op;
            node->left = std::move(left);
            node->right = std::move(right);
            left = std::move(node);
        }
        return left;
    }

    ExprEngNodePtr parse_additive() {
        ExprEngNodePtr left = parse_multiplicative();
        while (left && (peek().kind == ExprEngTokKind::Plus || peek().kind == ExprEngTokKind::Minus)) {
            const ExprEngBinaryOp op =
                advance().kind == ExprEngTokKind::Plus ? ExprEngBinaryOp::Add : ExprEngBinaryOp::Sub;
            ExprEngNodePtr right = parse_multiplicative();
            if (!right)
                return nullptr;
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Binary;
            node->binary_op = op;
            node->left = std::move(left);
            node->right = std::move(right);
            left = std::move(node);
        }
        return left;
    }

    ExprEngNodePtr parse_multiplicative() {
        ExprEngNodePtr left = parse_unary();
        while (left && (peek().kind == ExprEngTokKind::Star || peek().kind == ExprEngTokKind::Slash)) {
            const ExprEngBinaryOp op =
                advance().kind == ExprEngTokKind::Star ? ExprEngBinaryOp::Mul : ExprEngBinaryOp::Div;
            ExprEngNodePtr right = parse_unary();
            if (!right)
                return nullptr;
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Binary;
            node->binary_op = op;
            node->left = std::move(left);
            node->right = std::move(right);
            left = std::move(node);
        }
        return left;
    }

    ExprEngNodePtr parse_unary() {
        if (peek().kind == ExprEngTokKind::Bang || peek().kind == ExprEngTokKind::Minus ||
            peek().kind == ExprEngTokKind::Plus) {
            if (!enter_depth())
                return nullptr;
            const ExprEngTokKind kind = advance().kind;
            ExprEngNodePtr operand = parse_unary();
            leave_depth();
            if (!operand)
                return nullptr;
            auto node = std::make_unique<ExprEngNode>();
            node->kind = ExprEngNodeKind::Unary;
            node->unary_op = kind == ExprEngTokKind::Bang    ? ExprEngUnaryOp::Not
                             : kind == ExprEngTokKind::Minus ? ExprEngUnaryOp::Neg
                                                             : ExprEngUnaryOp::Pos;
            node->left = std::move(operand);
            return node;
        }
        return parse_postfix();
    }

    ExprEngNodePtr parse_postfix() {
        ExprEngNodePtr node = parse_primary();
        while (node) {
            if (match(ExprEngTokKind::Dot)) {
                if (!is_field_token(peek()) || peek().from_dollar) {
                    fail(QStringLiteral("expected field or method name after '.'"));
                    return nullptr;
                }
                const QString member = advance().text;
                if (match(ExprEngTokKind::LParen)) {
                    std::vector<ExprEngNodePtr> args;
                    if (!parse_arg_list(&args))
                        return nullptr;
                    auto call = std::make_unique<ExprEngNode>();
                    call->kind = ExprEngNodeKind::MethodCall;
                    call->name = member;
                    call->left = std::move(node);
                    call->args = std::move(args);
                    node = std::move(call);
                } else {
                    auto mem = std::make_unique<ExprEngNode>();
                    mem->kind = ExprEngNodeKind::Member;
                    mem->name = member;
                    mem->left = std::move(node);
                    node = std::move(mem);
                }
                continue;
            }
            if (match(ExprEngTokKind::LBracket)) {
                ExprEngNodePtr idx = parse_or();
                if (!idx)
                    return nullptr;
                if (!match(ExprEngTokKind::RBracket)) {
                    fail(QStringLiteral("expected ']'"));
                    return nullptr;
                }
                auto sub = std::make_unique<ExprEngNode>();
                sub->kind = ExprEngNodeKind::Index;
                sub->left = std::move(node);
                sub->right = std::move(idx);
                node = std::move(sub);
                continue;
            }
            break;
        }
        return node;
    }

    ExprEngNodePtr parse_primary() {
        const ExprEngToken& tok = peek();
        switch (tok.kind) {
            case ExprEngTokKind::Number: {
                advance();
                auto node = std::make_unique<ExprEngNode>();
                node->kind = ExprEngNodeKind::Literal;
                node->literal = tok.number;
                return node;
            }
            case ExprEngTokKind::String: {
                advance();
                auto node = std::make_unique<ExprEngNode>();
                node->kind = ExprEngNodeKind::Literal;
                node->literal = tok.text;
                return node;
            }
            case ExprEngTokKind::Bool: {
                advance();
                auto node = std::make_unique<ExprEngNode>();
                node->kind = ExprEngNodeKind::Literal;
                node->literal = tok.boolean;
                return node;
            }
            case ExprEngTokKind::Null: {
                advance();
                auto node = std::make_unique<ExprEngNode>();
                node->kind = ExprEngNodeKind::Literal;
                node->literal = QJsonValue(QJsonValue::Null);
                return node;
            }
            case ExprEngTokKind::LParen: {
                advance();
                ExprEngNodePtr inner = parse_or();
                if (!inner)
                    return nullptr;
                if (!match(ExprEngTokKind::RParen)) {
                    fail(QStringLiteral("expected ')'"));
                    return nullptr;
                }
                return inner;
            }
            case ExprEngTokKind::OpenBrace2: {
                advance();
                ExprEngNodePtr inner = parse_or();
                if (!inner)
                    return nullptr;
                if (!match(ExprEngTokKind::CloseBrace2)) {
                    fail(QStringLiteral("expected '}}'"));
                    return nullptr;
                }
                return inner;
            }
            case ExprEngTokKind::LBracket: {
                // Leading subscript on root (e.g., [0].price)
                advance();
                ExprEngNodePtr idx = parse_or();
                if (!idx)
                    return nullptr;
                if (!match(ExprEngTokKind::RBracket)) {
                    fail(QStringLiteral("expected ']'"));
                    return nullptr;
                }
                auto root_node = std::make_unique<ExprEngNode>();
                root_node->kind = ExprEngNodeKind::Root;
                auto sub = std::make_unique<ExprEngNode>();
                sub->kind = ExprEngNodeKind::Index;
                sub->left = std::move(root_node);
                sub->right = std::move(idx);
                return sub;
            }
            case ExprEngTokKind::Ident: {
                const ExprEngToken id = advance();
                if (!id.from_dollar && match(ExprEngTokKind::LParen)) {
                    const ExprEngFuncSpec* spec = expr_eng_find_func(id.text);
                    if (!spec) {
                        fail(QStringLiteral("unknown function '%1'").arg(id.text));
                        return nullptr;
                    }
                    std::vector<ExprEngNodePtr> args;
                    if (!parse_arg_list(&args))
                        return nullptr;
                    const int argc = static_cast<int>(args.size());
                    if (argc < spec->min_args || (spec->max_args >= 0 && argc > spec->max_args)) {
                        if (spec->max_args < 0) {
                            fail(QStringLiteral("function '%1' expects at least %2 argument(s), got %3")
                                     .arg(id.text)
                                     .arg(spec->min_args)
                                     .arg(argc));
                        } else if (spec->min_args == spec->max_args) {
                            fail(QStringLiteral("function '%1' expects %2 argument(s), got %3")
                                     .arg(id.text)
                                     .arg(spec->min_args)
                                     .arg(argc));
                        } else {
                            fail(QStringLiteral("function '%1' expects %2-%3 argument(s), got %4")
                                     .arg(id.text)
                                     .arg(spec->min_args)
                                     .arg(spec->max_args)
                                     .arg(argc));
                        }
                        return nullptr;
                    }
                    auto call = std::make_unique<ExprEngNode>();
                    call->kind = ExprEngNodeKind::FuncCall;
                    call->name = id.text;
                    call->args = std::move(args);
                    return call;
                }
                if (id.from_dollar && id.text == QLatin1String("input")) {
                    auto node = std::make_unique<ExprEngNode>();
                    node->kind = ExprEngNodeKind::Root;
                    return node;
                }
                auto node = std::make_unique<ExprEngNode>();
                node->kind = ExprEngNodeKind::Ident;
                node->name = id.text;
                node->from_dollar = id.from_dollar;
                return node;
            }
            case ExprEngTokKind::End:
                fail(QStringLiteral("unexpected end of expression"));
                return nullptr;
            default:
                fail(QStringLiteral("unexpected token '%1'").arg(tok.text));
                return nullptr;
        }
    }
};

ExprEngNodePtr expr_eng_parse(const QString& expr, QString* error) {
    QString err;
    std::vector<ExprEngToken> tokens;
    if (!expr_eng_tokenize(expr, &tokens, &err)) {
        if (error)
            *error = QStringLiteral("Cannot evaluate '%1': %2").arg(expr, err);
        return nullptr;
    }
    ExprEngParser parser(tokens);
    ExprEngNodePtr ast = parser.parse(&err);
    if (!ast) {
        if (error)
            *error = QStringLiteral("Cannot evaluate '%1': %2").arg(expr, err);
        return nullptr;
    }
    return ast;
}

// ── AST Evaluator ──────────────────────────────────────────────────────────

QJsonValue expr_eng_eval_node(const ExprEngNode& node, const QJsonValue& root);

QJsonValue expr_eng_eval_method(const ExprEngNode& node, const QJsonValue& root) {
    const QJsonValue target = expr_eng_eval_node(*node.left, root);
    if (target.isUndefined())
        return expr_eng_undefined();

    const QString& method = node.name;
    std::vector<QJsonValue> args;
    args.reserve(node.args.size());
    const bool field_name_method =
        (method == QLatin1String("sum") || method == QLatin1String("min") || method == QLatin1String("max") ||
         method == QLatin1String("average") || method == QLatin1String("unique") || method == QLatin1String("pluck") ||
         method == QLatin1String("hasField") || method == QLatin1String("filterBy") ||
         method == QLatin1String("sortBy"));

    for (size_t i = 0; i < node.args.size(); ++i) {
        const ExprEngNode& arg_node = *node.args[i];
        if (i == 0 && field_name_method && arg_node.kind == ExprEngNodeKind::Ident && !arg_node.from_dollar) {
            const QJsonValue v = expr_eng_eval_node(arg_node, root);
            args.push_back(v.isString() ? v : QJsonValue(arg_node.name));
        } else if (i == 0 && arg_node.kind == ExprEngNodeKind::Ident && !arg_node.from_dollar &&
                   (method == QLatin1String("contains") || method == QLatin1String("startsWith") ||
                    method == QLatin1String("endsWith") || method == QLatin1String("formatCurrency"))) {
            const QJsonValue v = expr_eng_eval_node(arg_node, root);
            args.push_back(v.isUndefined() ? QJsonValue(arg_node.name) : v);
        } else {
            args.push_back(expr_eng_eval_node(arg_node, root));
        }
    }

    if (target.isArray()) {
        if (method == QLatin1String("filterBy") && args.size() >= 2)
            return QJsonValue(
                ArrayExt::filter_by(target.toArray(), ExpressionEngine::value_to_string(args[0]), args[1]));
        if (method == QLatin1String("sortBy") && !args.empty()) {
            const bool asc = args.size() >= 2 ? expr_eng_truthy(args[1]) : true;
            return QJsonValue(ArrayExt::sort_by(target.toArray(), ExpressionEngine::value_to_string(args[0]), asc));
        }
    }
    if (target.isString()) {
        if (method == QLatin1String("split") && !args.empty())
            return QJsonValue(QJsonArray::fromStringList(
                StringExt::split(target.toString(), ExpressionEngine::value_to_string(args[0]))));
        if (method == QLatin1String("replace") && args.size() >= 2)
            return StringExt::replace(target.toString(), ExpressionEngine::value_to_string(args[0]),
                                      ExpressionEngine::value_to_string(args[1]));
    }
    if (target.isDouble() && method == QLatin1String("clamp") && args.size() >= 2) {
        double lo = 0.0;
        double hi = 0.0;
        if (!expr_eng_to_number(args[0], &lo) || !expr_eng_to_number(args[1], &hi))
            return expr_eng_undefined();
        return expr_eng_finite_or_undefined(NumberExt::clamp(target.toDouble(), lo, hi));
    }

    return call_extension(method, target, args.empty() ? QJsonValue() : args[0]);
}

QJsonValue expr_eng_eval_rhs(const ExprEngNode& node, const QJsonValue& root) {
    if (node.kind == ExprEngNodeKind::Ident && !node.from_dollar) {
        const QJsonValue resolved = expr_eng_lookup(root, node.name);
        return resolved.isUndefined() ? QJsonValue(node.name) : resolved; // bare word (`status == active`)
    }
    return expr_eng_eval_node(node, root);
}

QString expr_eng_op_string(ExprEngBinaryOp op) {
    switch (op) {
        case ExprEngBinaryOp::Eq:
            return QStringLiteral("==");
        case ExprEngBinaryOp::Ne:
            return QStringLiteral("!=");
        case ExprEngBinaryOp::Gt:
            return QStringLiteral(">");
        case ExprEngBinaryOp::Lt:
            return QStringLiteral("<");
        case ExprEngBinaryOp::Ge:
            return QStringLiteral(">=");
        case ExprEngBinaryOp::Le:
            return QStringLiteral("<=");
        case ExprEngBinaryOp::Contains:
            return QStringLiteral("contains");
        case ExprEngBinaryOp::StartsWith:
            return QStringLiteral("startsWith");
        case ExprEngBinaryOp::EndsWith:
            return QStringLiteral("endsWith");
        default:
            return {};
    }
}

QJsonValue expr_eng_eval_node(const ExprEngNode& node, const QJsonValue& root) {
    switch (node.kind) {
        case ExprEngNodeKind::Literal:
            return node.literal;
        case ExprEngNodeKind::Root:
            return root;
        case ExprEngNodeKind::Ident:
            return expr_eng_lookup(root, node.name);
        case ExprEngNodeKind::Member: {
            const QJsonValue target = expr_eng_eval_node(*node.left, root);
            if (node.name == QLatin1String("length") && target.isArray())
                return static_cast<int>(target.toArray().size());
            if (node.name == QLatin1String("length") && target.isString())
                return static_cast<int>(target.toString().size());
            return expr_eng_lookup(target, node.name);
        }
        case ExprEngNodeKind::Index:
            return expr_eng_lookup_value(expr_eng_eval_node(*node.left, root), expr_eng_eval_node(*node.right, root));
        case ExprEngNodeKind::MethodCall:
            return expr_eng_eval_method(node, root);
        case ExprEngNodeKind::FuncCall: {
            std::vector<QJsonValue> args;
            args.reserve(node.args.size());
            for (const auto& arg : node.args)
                args.push_back(expr_eng_eval_node(*arg, root));
            return expr_eng_eval_func(node.name, args);
        }
        case ExprEngNodeKind::Unary: {
            const QJsonValue v = expr_eng_eval_node(*node.left, root);
            if (node.unary_op == ExprEngUnaryOp::Not)
                return !expr_eng_truthy(v);
            double n = 0.0;
            if (!expr_eng_to_number(v, &n))
                return expr_eng_undefined();
            if (node.unary_op == ExprEngUnaryOp::Neg)
                return expr_eng_finite_or_undefined(-n);
            return expr_eng_finite_or_undefined(n);
        }
        case ExprEngNodeKind::Binary: {
            if (node.binary_op == ExprEngBinaryOp::Or)
                return expr_eng_truthy(expr_eng_eval_node(*node.left, root)) ||
                       expr_eng_truthy(expr_eng_eval_node(*node.right, root));
            if (node.binary_op == ExprEngBinaryOp::And)
                return expr_eng_truthy(expr_eng_eval_node(*node.left, root)) &&
                       expr_eng_truthy(expr_eng_eval_node(*node.right, root));

            const QJsonValue l = expr_eng_eval_node(*node.left, root);

            if (node.binary_op == ExprEngBinaryOp::Add || node.binary_op == ExprEngBinaryOp::Sub ||
                node.binary_op == ExprEngBinaryOp::Mul || node.binary_op == ExprEngBinaryOp::Div) {
                const QJsonValue r = expr_eng_eval_node(*node.right, root);
                double a = 0.0;
                double b = 0.0;
                const bool a_num = expr_eng_to_number(l, &a);
                const bool b_num = expr_eng_to_number(r, &b);
                if (node.binary_op == ExprEngBinaryOp::Add) {
                    if (a_num && b_num)
                        return expr_eng_finite_or_undefined(a + b);
                    if (!l.isNull() && !l.isUndefined() && !l.isObject() && !l.isArray() && !r.isNull() &&
                        !r.isUndefined() && !r.isObject() && !r.isArray()) {
                        return ExpressionEngine::value_to_string(l) + ExpressionEngine::value_to_string(r);
                    }
                    return expr_eng_undefined();
                }
                if (!a_num || !b_num)
                    return expr_eng_undefined();
                if (node.binary_op == ExprEngBinaryOp::Sub)
                    return expr_eng_finite_or_undefined(a - b);
                if (node.binary_op == ExprEngBinaryOp::Mul)
                    return expr_eng_finite_or_undefined(a * b);
                if (b == 0.0)
                    return expr_eng_undefined();
                return expr_eng_finite_or_undefined(a / b);
            }

            const QJsonValue r = expr_eng_eval_rhs(*node.right, root);
            return expr_eng_compare(l, expr_eng_op_string(node.binary_op), r);
        }
    }
    return expr_eng_undefined();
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

bool ExpressionEngine::evaluate_condition(const QString& expression, const QJsonValue& data) {
    return evaluate_condition(expression, data, nullptr);
}

bool ExpressionEngine::evaluate_condition(const QString& expression, const QJsonValue& data, QString* error) {
    const QString expr = expr_eng_strip_wrapper(expression);
    if (expr.isEmpty())
        return false;

    QString parse_err;
    ExprEngNodePtr ast = expr_eng_parse(expr, &parse_err);
    if (!ast) {
        if (error)
            *error = parse_err;
        return false;
    }

    const QJsonObject context = data.isObject() ? data.toObject() : QJsonObject{{QStringLiteral("value"), data}};
    return expr_eng_truthy(expr_eng_eval_node(*ast, QJsonValue(context)));
}

QString ExpressionEngine::condition_syntax_error(const QString& expression) {
    const QString expr = expr_eng_strip_wrapper(expression);
    if (expr.isEmpty())
        return {};
    QString err;
    expr_eng_parse(expr, &err);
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
    static const QRegularExpression re(QStringLiteral("\\{\\{(.+?)\\}\\}"));
    auto it = re.globalMatch(str);
    if (!it.hasNext())
        return param_value; // no templates

    QString result = str;
    while (it.hasNext()) {
        auto match = it.next();
        QString expr = match.captured(1).trimmed();
        QJsonValue resolved = resolve_expression(expr, context);

        QString replacement;
        if (resolved.isNull() || resolved.isUndefined()) {
            if (missing && !missing->contains(expr))
                missing->append(expr);
        } else {
            replacement = value_to_string(resolved);
        }

        result.replace(match.captured(0), replacement);
    }

    return QJsonValue(result);
}

QJsonObject ExpressionEngine::resolve_params(const QJsonObject& params, const QJsonObject& context) {
    QJsonObject resolved;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
        resolved[it.key()] = evaluate(it.value(), context);
    }
    return resolved;
}

QJsonValue ExpressionEngine::resolve_expression(const QString& expr, const QJsonObject& context) {
    const QString trimmed = expr.trimmed();
    if (trimmed.isEmpty())
        return expr_eng_undefined();
    const QJsonValue root(context);
    ExprEngNodePtr ast = expr_eng_parse(trimmed, nullptr);
    if (ast)
        return expr_eng_eval_node(*ast, root);
    return resolve_path(root, trimmed);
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

    static const QRegularExpression call_re(QStringLiteral(R"(^([A-Za-z_]\w*)\((.*)\)$)"),
                                            QRegularExpression::DotMatchesEverythingOption);

    QJsonValue current = root;
    for (const QString& raw_segment : expr_eng_split_top(path, QLatin1Char('.'))) {
        const QString seg = raw_segment.trimmed();
        if (seg.isEmpty())
            continue;

        // Helper call: sum(), toUpper(), round(2), contains("x"), ...
        const QRegularExpressionMatch call = call_re.match(seg);
        if (call.hasMatch()) {
            current = call_extension(call.captured(1), current, expr_eng_parse_arg(call.captured(2)));
            if (current.isUndefined())
                return expr_eng_undefined(); // unknown helper for this value type
            continue;
        }

        // key, key[0], key["a"][1], [0]
        const int bracket = static_cast<int>(seg.indexOf(QLatin1Char('[')));
        const QString name = bracket < 0 ? seg : seg.left(bracket);
        if (!name.isEmpty()) {
            if (name == QLatin1String("length") && current.isArray())
                current = static_cast<int>(current.toArray().size());
            else if (name == QLatin1String("length") && current.isString())
                current = static_cast<int>(current.toString().size());
            else
                current = expr_eng_lookup(current, name);
        }
        int open = bracket;
        while (open >= 0) {
            const int close = static_cast<int>(seg.indexOf(QLatin1Char(']'), open));
            if (close < 0)
                return expr_eng_undefined(); // unbalanced subscript
            QString key = seg.mid(open + 1, close - open - 1).trimmed();
            if (expr_eng_is_quoted(key))
                key = key.mid(1, key.size() - 2);
            current = expr_eng_lookup(current, key);
            open = static_cast<int>(seg.indexOf(QLatin1Char('['), close));
        }

        if (current.isUndefined())
            return expr_eng_undefined(); // path not found
    }

    return current;
}

} // namespace fincept::workflow
