#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <optional>

namespace fincept::workflow {

/// Evaluates template and conditional expressions in node parameters using a
/// lexer + recursive-descent AST parser.
/// Supports ={{$input.key}} variable substitution, dotted paths with [n] / [expr]
/// subscripts (items[0].price, items[-1]), parentheses, unary (!, -, +),
/// arithmetic (+, -, *, /), comparisons, logical && / ||, free function calls
/// backed by Extensions, and dot-method helpers ($input.prices.sum(),
/// $input.name.toUpper(), $input.price.round(2)).
///
/// Names and text are read as people write them. A field may be called `Adj Close`,
/// `day-high`, `P/E` or `^NSEI`: what the data has under the name as written counts before
/// anything is calculated. On the right of == != contains startsWith endsWith, text that is
/// neither a field nor an expression stands for itself: `symbol == BTC-USD`,
/// `headline contains rate cut`.
class ExpressionEngine {
  public:
    /// Evaluate a parameter value. If it starts with "={{" and ends with "}}",
    /// evaluate the expression against the input data context. Otherwise return as-is
    /// (interpolating any embedded {{...}} placeholders).
    static QJsonValue evaluate(const QJsonValue& param_value, const QJsonObject& context);
    /// Same; a {{placeholder}} inside text whose path/expression has no value is replaced
    /// by an empty string and its expression is appended to `missing` (when given), so a
    /// caller can refuse to send "AAPL is at ".
    static QJsonValue evaluate(const QJsonValue& param_value, const QJsonObject& context, QStringList* missing);

    /// Resolve all string values in a parameters object.
    static QJsonObject resolve_params(const QJsonObject& params, const QJsonObject& context);

    /// Resolve a path expression ("$input.a.b[0].c", "a.b", "prices.sum()") against
    /// `root`. Missing keys / out-of-range indices yield an undefined QJsonValue.
    static QJsonValue resolve_path(const QJsonValue& root, const QString& path);

    /// What a condition says about the data. Unknown: the data does not decide it.
    enum class Truth { False, True, Unknown };

    /// Evaluate a condition against `data` (an object, or any value which is exposed to
    /// the expression as `value`). Accepts an optional "={{ ... }}" wrapper. Never throws.
    ///
    /// Supported: parentheses `( )`; unary `!`, `-`, `+`; arithmetic `+ - * /`; == != (and
    /// lone `=`), numeric when both sides are numbers or numeric text, exact text otherwise;
    /// > < >= <= on two numbers, two dates or two times of day, never on other text;
    /// `contains` / `startsWith` / `endsWith` (case-insensitive); `&&` / `||`; free function
    /// calls; dot-method helpers; and a bare path, tested for truthiness (a missing one is
    /// false).
    ///
    /// A comparison with a missing (or null) value, and a calculation or call that has no
    /// result, is Unknown and `*why` says what is missing; only a comparison with the word
    /// null (`price != null`) asks about that. `!`, && and || are three-valued: not unknown is
    /// unknown, a false clause settles an AND, a true one an OR, whatever else is missing.
    static Truth evaluate_truth(const QString& expression, const QJsonValue& data, QString* why = nullptr);

    /// True only when the condition is definitely true.
    static bool evaluate_condition(const QString& expression, const QJsonValue& data);
    /// Same, for a node that branches on the answer: `*error` is set — and the result is
    /// false — when the expression fails to parse, calls an unknown function / passes the
    /// wrong number of arguments, or when the data does not decide it. The last used to take
    /// a branch silently (`price < lower_band` was true with no lower_band in the data).
    static bool evaluate_condition(const QString& expression, const QJsonValue& data, QString* error);

    /// -1, 0 or 1 for two numbers (or numeric strings), two dates or two times of day;
    /// nullopt when their order is not defined. Never plain text: "123.45" sorts before
    /// "lower_band", so `price < lower_band` was true whenever the field was missing.
    static std::optional<int> compare_order(const QJsonValue& a, const QJsonValue& b);

    /// Empty when `expression` parses and passes validation; otherwise a diagnostic
    /// naming the expression and the parse/validation error. Used by workflow nodes
    /// and pre-run validation.
    static QString condition_syntax_error(const QString& expression);

    /// Number -> text without Qt's default 6-significant-digit truncation
    /// (QString::number(1234567.0) is "1.23457e+06"; this gives "1234567").
    static QString number_to_string(double value);

    /// Scalar / container -> display text (objects and arrays as compact JSON,
    /// null/undefined as an empty string).
    static QString value_to_string(const QJsonValue& value);

  private:
    /// Parse and evaluate a single expression string against `context`.
    static QJsonValue resolve_expression(const QString& expr, const QJsonObject& context);
};

} // namespace fincept::workflow
