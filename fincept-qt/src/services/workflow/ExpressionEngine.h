#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace fincept::workflow {

/// Evaluates template and conditional expressions in node parameters using a
/// lexer + recursive-descent AST parser.
/// Supports ={{$input.key}} variable substitution, dotted paths with [n] / [expr]
/// subscripts (items[0].price, items[-1]), parentheses, unary (!, -, +),
/// arithmetic (+, -, *, /), comparisons, logical && / ||, free function calls
/// backed by Extensions, and dot-method helpers ($input.prices.sum(),
/// $input.name.toUpper(), $input.price.round(2)).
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

    /// Evaluate a boolean condition against `data` (an object, or any value which is
    /// exposed to the expression as `value`). Accepts an optional "={{ ... }}" wrapper.
    ///
    /// Supported: parentheses `( )`; unary `!`, `-`, `+`; arithmetic `+ - * /`;
    /// comparisons (> < >= <= == != and lone `=`) with numeric comparison when both
    /// sides are numbers (or numeric strings) and exact string comparison otherwise;
    /// `contains` / `startsWith` / `endsWith` (case-insensitive); `&&` / `||`
    /// (short-circuiting); free function calls; dot-method helpers; and bare paths
    /// tested for truthiness. A bare-identifier right-hand side that is not a keyword
    /// or resolvable path is taken as a bare word (`status == active`).
    /// Never throws; a malformed expression evaluates to false.
    static bool evaluate_condition(const QString& expression, const QJsonValue& data);
    /// Same, but sets `*error` and returns false when the expression fails to parse or
    /// calls an unknown function / passes the wrong number of arguments.
    static bool evaluate_condition(const QString& expression, const QJsonValue& data, QString* error);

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
