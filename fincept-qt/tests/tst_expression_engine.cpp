// Unit tests for ExpressionEngine's lexer + recursive-descent AST parser/evaluator.
// Covers legacy path/condition compatibility alongside parentheses, unary (!, -, +),
// arithmetic (+, -, *, /), precedence, short-circuiting, free function calls backed
// by Extensions, dot-method helpers, template interpolation, and syntax errors.

#include "services/workflow/ExpressionEngine.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

#include <cmath>

using fincept::workflow::ExpressionEngine;

namespace {

bool close_to(double a, double b, double tol = 1e-9) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= tol;
}

QJsonObject sample_ctx() {
    QJsonObject item0{{QStringLiteral("price"), 10.0}, {QStringLiteral("side"), QStringLiteral("buy")}};
    QJsonObject item1{{QStringLiteral("price"), 25.0}, {QStringLiteral("side"), QStringLiteral("sell")}};
    return QJsonObject{
        {QStringLiteral("price"), 100.0},
        {QStringLiteral("target"), 104.0},
        {QStringLiteral("discount"), 0.1},
        {QStringLiteral("change"), -7.5},
        {QStringLiteral("status"), QStringLiteral("active")},
        {QStringLiteral("name"), QStringLiteral("AAPL")},
        {QStringLiteral("headline"), QStringLiteral("FED holds rates steady")},
        {QStringLiteral("flag"), true},
        {QStringLiteral("off"), false},
        {QStringLiteral("prices"), QJsonArray{10.0, 20.0, 30.0}},
        {QStringLiteral("items"), QJsonArray{item0, item1}},
        {QStringLiteral("tags"), QJsonArray{QStringLiteral("ETH"), QStringLiteral("BTC")}},
        {QStringLiteral("a"), QJsonObject{{QStringLiteral("b"), 42.0}}},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Content-Type"), QStringLiteral("application/json")}}},
    };
}

} // namespace

class TestExpressionEngine : public QObject {
    Q_OBJECT

  private slots:
    void test_legacy_conditions() {
        const QJsonObject ctx = sample_ctx();
        QString err;

        // Numeric and string comparisons, bare RHS word, lone '='
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("price > 90"), ctx, &err));
        QVERIFY(err.isEmpty());
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("price >= 100 && target <= 104"), ctx, &err));
        QVERIFY(err.isEmpty());
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("status == active"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("status = 'active'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("status != paused"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("status == paused"), ctx, &err));

        // Numeric string coercion
        QVERIFY(ExpressionEngine::evaluate_condition(
            QStringLiteral("price_str > 90"), QJsonObject{{QStringLiteral("price_str"), QStringLiteral("105.5")}},
            &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(
            QStringLiteral("price_str > 90"), QJsonObject{{QStringLiteral("price_str"), QStringLiteral("20.0")}},
            &err));

        // Word operators (case-insensitive) and array contains
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("headline contains \"fed\""), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("name startsWith 'aa'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("name endsWith 'pl'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("tags contains 'BTC'"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("tags contains 'SOL'"), ctx, &err));

        // Wrappers, scalar data exposed as `value`, nested paths, subscripts, .length
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("={{$input.a.b == 42}}"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("{{price == 100}}"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("value > 0"), QJsonValue(5.0), &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("items[0].price == 10"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("items[-1].price == 25"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("items.length == 2"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("name.length == 4"), ctx, &err));

        // Null / undefined and truthiness
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("missing_key == null"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("price != null"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("flag"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("off"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(
            QStringLiteral("s"), QJsonObject{{QStringLiteral("s"), QStringLiteral("false")}}, &err));
    }

    void test_parentheses_and_logical_precedence() {
        const QJsonObject ctx = sample_ctx();
        QString err;

        // && binds tighter than ||
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("flag || off && off"), ctx, &err));
        QVERIFY(err.isEmpty());
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("(flag || off) && off"), ctx, &err));
        QVERIFY(err.isEmpty());
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("(off || flag) && (price >= 100)"), ctx, &err));
        QVERIFY(err.isEmpty());

        // Unary !
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("!off"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("!flag"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("!(status == 'paused')"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("!!flag"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("!isEmpty(items)"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("!missing_key"), ctx, &err));
        QVERIFY(err.isEmpty());

        // Short-circuit prevents evaluating unsafe RHS (missing/div-by-zero)
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("off && (10 / 0 > 1)"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("flag || (items[99].price > 1)"), ctx, &err));
        QVERIFY(err.isEmpty());
    }

    void test_arithmetic_and_unary_signs() {
        const QJsonObject ctx = sample_ctx();
        QString err;

        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("2 + 3 * 4 == 14"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("(2 + 3) * 4 == 20"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("10 - 3 - 2 == 5"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("20 / 4 / 2 == 2.5"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("price * 1.05 > target"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("price * (1 - discount) <= 90"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("-5 + 3 == -2"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("--5 == 5 && +7 == 7"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral(".5 + .5 == 1 && 1e2 == 100"), ctx, &err));
        QVERIFY(err.isEmpty());

        // Division by zero yields undefined (never inf/nan comparisons turning true)
        QVERIFY(ExpressionEngine::evaluate(QStringLiteral("={{10 / 0}}"), ctx).isUndefined());
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("10 / 0 > 5"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("10 / 0 < 5"), ctx, &err));
        QVERIFY(err.isEmpty());

        // Full expression evaluation returns numeric / string values
        QCOMPARE(
            ExpressionEngine::evaluate(QStringLiteral("={{$input.prices[0] + $input.prices[-1]}}"), ctx).toDouble(),
            40.0);
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.items[1 - 1].price}}"), ctx).toDouble(), 10.0);
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{'AAPL' + ': ' + price}}"), ctx).toString(),
                 QStringLiteral("AAPL: 100"));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{\"say \\\"hi\\\"\"}}"), ctx).toString(),
                 QStringLiteral("say \"hi\""));
    }

    void test_function_calls_and_dot_methods() {
        const QJsonObject ctx = sample_ctx();
        QString err;

        // Math / number free functions
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("abs(change) > 5"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("round(10.1234, 2) == 10.12"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("round(10.5678, 2) == 10.57"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("floor(3.9) == 3 && ceil(3.1) == 4"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("clamp(15, 0, 10) == 10"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("clamp(-3, 0, 10) == 0"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("sqrt(9) == 3 && pow(2, 3) == 8"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate(QStringLiteral("={{sqrt(-1)}}"), ctx).isUndefined());
        QVERIFY(
            ExpressionEngine::evaluate_condition(QStringLiteral("min(3, 1, 2) == 1 && max(3, 1, 2) == 3"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("sum(1, 2, 3, 4) == 10"), ctx, &err));
        QVERIFY(close_to(ExpressionEngine::evaluate(QStringLiteral("={{calculateReturn(100, 110)}}"), ctx).toDouble(),
                         0.1));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{formatPercent(0.1234, 1)}}"), ctx).toString(),
                 QStringLiteral("12.3%"));
        QVERIFY(err.isEmpty());

        // Array free functions
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("sum(prices) == 60"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("avg(prices) == 20 && average(prices) == 20"), ctx,
                                                     &err));
        QVERIFY(
            ExpressionEngine::evaluate_condition(QStringLiteral("min(prices) == 10 && max(prices) == 30"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("first(prices) == 10 && last(prices) == 30"), ctx,
                                                     &err));
        QVERIFY(
            ExpressionEngine::evaluate_condition(QStringLiteral("length(prices) == 3 && len('abcd') == 4"), ctx, &err));
        QVERIFY(err.isEmpty());

        // String / object free functions (note: StringExt::contains is case-sensitive)
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("toUpper(trim('  aapl  ')) == 'AAPL'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("toLower('NVDA') == 'nvda'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("isTicker('AAPL') && !isTicker('not a ticker')"),
                                                     ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("contains(headline, 'FED')"), ctx, &err));
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("contains(headline, 'fed')"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("startsWith('Hello', 'He')"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("endsWith('Hello', 'lo')"), ctx, &err));
        QVERIFY(
            ExpressionEngine::evaluate_condition(QStringLiteral("replace('a-b-c', '-', '_') == 'a_b_c'"), ctx, &err));
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("hasField($input, 'price')"), ctx, &err));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{split('a,b,c', ',')}}"), ctx).toArray(),
                 (QJsonArray{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}));
        QVERIFY(err.isEmpty());

        // Nested call + arithmetic
        QVERIFY(ExpressionEngine::evaluate_condition(QStringLiteral("round(abs(change) * 2 + 0.123, 2) == 15.12"), ctx,
                                                     &err));
        QVERIFY(err.isEmpty());

        // Dot-method helpers (including bare field names)
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.prices.sum()}}"), ctx).toDouble(), 60.0);
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.name.toLower()}}"), ctx).toString(),
                 QStringLiteral("aapl"));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.items.sum(price)}}"), ctx).toDouble(), 35.0);
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.price.clamp(0, 50)}}"), ctx).toDouble(), 50.0);
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.name.replace('A', 'B')}}"), ctx).toString(),
                 QStringLiteral("BBPL"));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{$input.items.filterBy('side', 'buy')}}"), ctx)
                     .toArray()
                     .size(),
                 1);
    }

    void test_templates_missing_and_legacy_resolve_path() {
        const QJsonObject ctx = sample_ctx();

        QStringList missing;
        const QJsonValue rendered = ExpressionEngine::evaluate(
            QStringLiteral("Price: {{round(price * 1.055, 1)}}, Missing: {{nope}}"), ctx, &missing);
        QCOMPARE(rendered.toString(), QStringLiteral("Price: 105.5, Missing: "));
        QCOMPARE(missing, QStringList{QStringLiteral("nope")});

        // Multi-placeholder leading '='
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{name}}={{price}}"), ctx).toString(),
                 QStringLiteral("AAPL=100"));

        // Non-string passthrough & number_to_string full precision
        QCOMPARE(ExpressionEngine::evaluate(QJsonValue(42.0), ctx).toDouble(), 42.0);
        QCOMPARE(ExpressionEngine::number_to_string(1234567.0), QStringLiteral("1234567"));
        QCOMPARE(ExpressionEngine::value_to_string(QJsonValue::Null), QString());

        // Hyphenated keys via resolve_path() and bracket syntax in AST mode
        QCOMPARE(ExpressionEngine::resolve_path(ctx, QStringLiteral("headers.Content-Type")).toString(),
                 QStringLiteral("application/json"));
        QCOMPARE(ExpressionEngine::evaluate(QStringLiteral("={{headers['Content-Type']}}"), ctx).toString(),
                 QStringLiteral("application/json"));
    }

    void test_syntax_errors() {
        // Previously rejected constructs are now valid
        QVERIFY(ExpressionEngine::condition_syntax_error(QStringLiteral("")).isEmpty());
        QVERIFY(ExpressionEngine::condition_syntax_error(QStringLiteral("!(status == 'paused') && (price + 1) > 10"))
                    .isEmpty());
        QVERIFY(ExpressionEngine::condition_syntax_error(QStringLiteral("abs(change) > 5")).isEmpty());
        QVERIFY(
            ExpressionEngine::condition_syntax_error(QStringLiteral("={{ (price * 2) >= min(10, 20) }}")).isEmpty());

        // Malformed expressions and bad function calls report errors
        const QStringList bad = {
            QStringLiteral("(price > 1"),     QStringLiteral("price > 1 )"),    QStringLiteral("unknownFn(1)"),
            QStringLiteral("abs(1, 2)"),      QStringLiteral("clamp(1, 2)"),    QStringLiteral("price & target"),
            QStringLiteral("price | target"), QStringLiteral("\"unterminated"), QStringLiteral("price && "),
            QStringLiteral("{{price > 1"),
        };
        for (const QString& expr : bad) {
            QString err;
            QVERIFY2(!ExpressionEngine::condition_syntax_error(expr).isEmpty(), qPrintable(expr));
            QVERIFY2(!ExpressionEngine::evaluate_condition(expr, sample_ctx(), &err), qPrintable(expr));
            QVERIFY2(!err.isEmpty(), qPrintable(expr));
        }

        // Nesting depth guard
        const QString deep = QString(70, QLatin1Char('(')) + QStringLiteral("1") + QString(70, QLatin1Char(')'));
        QVERIFY(!ExpressionEngine::condition_syntax_error(deep).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestExpressionEngine)
#include "tst_expression_engine.moc"
