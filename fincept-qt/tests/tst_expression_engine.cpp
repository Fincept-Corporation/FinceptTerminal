// Unit tests for ExpressionEngine's lexer + recursive-descent AST parser/evaluator.
// Covers legacy path/condition compatibility alongside parentheses, unary (!, -, +),
// arithmetic (+, -, *, /), precedence, short-circuiting, free function calls backed
// by Extensions, dot-method helpers, template interpolation, and syntax errors; the plain
// text and field names of saved workflows (BTC-USD, day-high, rate cut); and conditions the
// data does not decide, which are neither a yes nor a no.

#include "services/workflow/ExpressionEngine.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <limits>

using fincept::workflow::ExpressionEngine;
using Truth = ExpressionEngine::Truth;

Q_DECLARE_METATYPE(ExpressionEngine::Truth)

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

QJsonObject market() {
    return QJsonObject{{"symbol", "BTC-USD"},
                       {"in", "RELIANCE.NS"},
                       {"fx", "EURUSD=X"},
                       {"idx", "^NSEI"},
                       {"asof", "2026-12-28"},
                       {"clock", "09:45"},
                       {"headline", "Fed signals rate cut"},
                       {"status", "in progress"},
                       {"day-high", 10},
                       {"Adj Close", 12},
                       {"price", 100},
                       {"headers", QJsonObject{{"Content-Type", "json"}}},
                       {"items", QJsonArray{QJsonObject{{"price", 9}}}}};
}

// The same with the field names and values that have a second reading: BTC and USD are fields too, "10-5" is text.
QJsonObject table() {
    const QJsonObject more{{"BTC", 97000},
                           {"USD", 1},
                           {"future", "CL=F"},
                           {"GC=F", 2650.5},
                           {"^NSEI", 24000},
                           {"code", "0700.HK"},
                           {"rating", "AA-"},
                           {"outlook", "BBB+"},
                           {"series", "10-5"},
                           {"company", "McDonald's"},
                           {"Moody's", "Aaa"},
                           {"sector", "Food & Beverages"},
                           {"folder", "C:\\temp"},
                           {"note", "a, b"},
                           {"name", "x && y"},
                           {"payload", "{\"a\":1}"},
                           {"text_price", "99.5"},
                           {"empty", ""},
                           {"false_text", "false"},
                           {"day", 7},
                           {"high", 4},
                           {"low", 3},
                           {"tenth", 0.1},
                           {"zero", 0},
                           {"flag", true},
                           {"off", false},
                           {"nothing", QJsonValue::Null},
                           {"nan", std::numeric_limits<double>::quiet_NaN()},
                           {"local_time", "2026-12-28 09:31"},
                           {"S&P 500", 5000},
                           {"R&D", 3},
                           {"P/E", 21.5},
                           {"Change %", 1.5},
                           {"52 Week High", 120},
                           {"Property, plant and equipment", 40},
                           {"Price - USD", 8},
                           {"2024", 12},
                           {QString::fromUtf8("\xe6\x94\xb6\xe7\x9b\x98\xe4\xbb\xb7"), 6},
                           {"bands", QJsonObject{{"upper", 130}, {"day-low", 8}}},
                           {"prices", QJsonArray{10, 20, 30}},
                           {"gaps", QJsonArray{10, QJsonValue::Null, 30}},
                           {"none", QJsonArray{}},
                           {"tags", QJsonArray{"tech", "BTC-USD", 5}},
                           {"rows", QJsonArray{QJsonObject{{"side", "buy"}, {"Adj Close", 5}},
                                               QJsonObject{{"side", "sell"}, {"Adj Close", 7}}}}};
    QJsonObject row = market();
    for (auto it = more.begin(); it != more.end(); ++it)
        row.insert(it.key(), it.value());
    return row;
}

} // namespace

class TestExpressionEngine : public QObject {
    Q_OBJECT

  private slots:
    void volatility_knows_how_many_periods_a_year_has() {
        // 10, 20, 30: returns of 100 % and 50 %, a deviation of sqrt(0.125).
        const QJsonObject ctx = sample_ctx();
        const auto value = [&](const char* text) {
            return ExpressionEngine::evaluate(QString::fromLatin1(text), ctx).toDouble(-1);
        };
        QVERIFY(close_to(value("={{volatility(prices)}}"), std::sqrt(0.125 * 252)));
        QVERIFY(close_to(value("={{volatility(prices, 52)}}"), std::sqrt(0.125 * 52)));
        QVERIFY(close_to(value("={{prices.volatility(365)}}"), std::sqrt(0.125 * 365)));
        QVERIFY(close_to(value("={{prices.volatility()}}"), std::sqrt(0.125 * 252)));
    }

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

        // Division by zero yields undefined (never inf/nan comparisons turning true). A comparison without two numbers
        // is no answer, so it is reported: a "no" would send the run down the other branch.
        QVERIFY(ExpressionEngine::evaluate(QStringLiteral("={{10 / 0}}"), ctx).isUndefined());
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("10 / 0 > 5"), ctx, &err));
        QVERIFY(!err.isEmpty());
        err.clear();
        QVERIFY(!ExpressionEngine::evaluate_condition(QStringLiteral("10 / 0 < 5"), ctx, &err));
        QVERIFY(!err.isEmpty());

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

    // Conditions of saved workflows that a plain expression parser reads as arithmetic, as a member of something, or
    // not at all.
    void test_saved_workflow_conditions() {
        const QJsonObject data = market();
        const char* const conditions[] = {
            "symbol == BTC-USD",     "in == RELIANCE.NS", "fx == EURUSD=X",
            "asof == 2026-12-28",    "day-high > 5",      "headers.Content-Type == json",
            "idx == ^NSEI",          "clock > 09:31",     "headline contains rate cut",
            "status == in progress", "Adj Close > 5",     "items.0.price > 5",
        };
        for (const char* condition : conditions) {
            QString error;
            QVERIFY2(ExpressionEngine::evaluate_condition(QString::fromUtf8(condition), data, &error), condition);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QVERIFY2(ExpressionEngine::condition_syntax_error(QString::fromUtf8(condition)).isEmpty(), condition);
        }

        QStringList missing;
        QCOMPARE(ExpressionEngine::evaluate("{{$input.headers.Content-Type}}", data, &missing), QJsonValue("json"));
        QVERIFY(missing.isEmpty());

        // "100" sorts before "lower_band": as text the comparison with a field that is not there was a yes.
        QString error;
        QVERIFY(!ExpressionEngine::evaluate_condition("price < lower_band", data, &error));
        QVERIFY2(error.contains("'lower_band'"), qPrintable(error));
    }

    void test_conditions_data() {
        QTest::addColumn<QString>("expr");
        QTest::addColumn<Truth>("expected");
        const auto rows = [](Truth expected, std::initializer_list<const char*> exprs) {
            for (const char* expr : exprs)
                QTest::newRow(expr) << QString::fromUtf8(expr) << expected;
        };

        // Plain comparisons.
        rows(Truth::True,
             {"price < 200", "text_price < 100", "price < bands.upper", "price>5", "price != 5", "status = in progress",
              "status==in progress", "status != closed", "off == false", "={{ price > 50 }}", "{{price}} > {{low}}",
              "={{price}} > {{low}}", "price > $input.low", "$input['day-high'] == 10", "$.price == 100"});
        rows(Truth::False, {"price < 50", "price < bands.day-low", "status == \"closed\"", "status == inprogress",
                            "price == 5", "off == true"});

        // The right side of == != contains startsWith endsWith is text unless the data has it.
        rows(Truth::True, {"symbol == BTC-USD",
                           "symbol != ETH-USD",
                           "symbol == 'BTC-USD'",
                           "symbol contains tc-us",
                           "future == CL=F",
                           "rating == AA-",
                           "outlook == BBB+",
                           "outlook != AA+",
                           "series == 10-5",
                           "code == 0700.HK",
                           "code startsWith 0700",
                           "code != 0700",
                           "company == McDonald's",
                           "company == 'McDonald's'",
                           "company contains donald's",
                           "sector == Food & Beverages",
                           "note == a, b",
                           "payload == {\"a\":1}",
                           "headline contains RATE CUT",
                           "price contains 10",
                           "headline endsWith \"rate cut\"",
                           "headline contains cut || price < 5",
                           "name contains \"x && y\"",
                           "tags contains BTC-USD",
                           "tags contains 5",
                           R"(folder == C:\temp)",
                           R"(folder == "C:\temp")",
                           R"(folder startsWith "C:\")"});
        rows(Truth::False, {"symbol != BTC-USD", "symbol == ETH-USD", "code startsWith 700", "headline contains 5",
                            "tags contains ETH-USD", "tags contains value", "series == 5", "name contains \"x || y\""});

        // Names of fields, as they are written.
        rows(Truth::True,
             {"GC=F > 2000", "^NSEI > 20000", "S&P 500 > 4000", "S&P 500", "R&D", "P/E > 20", "Change % > 1",
              "52 Week High > price", "Property, plant and equipment > 5", "Price - USD == 8", "Moody's == Aaa",
              "\xe6\x94\xb6\xe7\x9b\x98\xe4\xbb\xb7 > 5", "bands.day-low < 10", "items[0].price == 9",
              "items[-1]['price'] == 9", "prices.1 == 20", "prices.length == 3", "headers[\"Content-Type\"] == json"});
        // An unspaced a-b is the field of that name, and a subtraction where there is none.
        rows(Truth::True, {"day-high == 10", "day - high == 3", "day-low == 4", "day == 10-3"});
        rows(Truth::False, {"day-high == 3"});

        // Arithmetic: on paper, not in binary.
        rows(Truth::True, {"price * 1.1 == 110", "tenth + 0.2 == 0.3", "tenth * 3 == 0.3", "0.3 - tenth == 0.2",
                           "tenth * 3 - 0.3 == 0", "price / 3 * 3 == price", "(price / 3) * 3 == price", "-price < 0",
                           "price - -5 == 105", "2 - 3 - 4 == -5", "(price - 5) / 5 == 19", "text_price * 2 == 199",
                           "price - 5 > low * 2 && !off"});

        // Functions and helpers.
        rows(Truth::True, {"abs(day - price) > 90",
                           "average(gaps) == 20",
                           "gaps.average() == 20",
                           "gaps.min() == 10",
                           "gaps.sum() == 40",
                           "max(rows, Adj Close) == 7",
                           "rows.max(Adj Close) == 7",
                           "filterBy(rows, side, buy).length == 1",
                           "rows.filterBy(side, buy)[0].Adj Close == 5",
                           "rows.sortBy(Adj Close, false)[0].side == sell",
                           "rows.unique(side).length == 2",
                           "prices.unique().length == 3",
                           "headline.contains(rate cut)",
                           "none.isEmpty()",
                           "headline.toUpper().contains(\"FED\")",
                           "isEmpty(none)",
                           "isEmpty(missing)",
                           "!isEmpty(rows)",
                           "contains(headline, 'Fed') && !contains(headline, 'fed')",
                           "startsWith(symbol, 'BTC')"});
        rows(Truth::False, {"headline.contains(5)", "isEmpty(rows)", "none.length > 0"});

        // Dates and times have an order; other text does not.
        rows(Truth::True, {"asof > 2026-12-01", "asof <= 2026-12-28", "clock < 9:50", "local_time >= 2026-12-28 09:30",
                           "local_time < \"2026-12-28 09:32\""});
        rows(Truth::False, {"asof < \"2026-12-01\"", "clock < 9:30"});
        rows(Truth::Unknown, {"status > aaa", "off < 1", "empty < 5", "asof > 5", "price > 09:30", "asof > 09:30",
                              "asof > 2026-13-45", "price == 2026-12-28"});

        // A value the data does not have is neither smaller, larger, equal nor different.
        rows(Truth::Unknown, {"price < lower_band", "price > lower_band", "price <= bands.middle", "volume >= 0",
                              "price == lower_band", "price != lower_band", "nothing < 5", "nothing != 5", "nan < 5",
                              "nan != 5", "missing != closed", "missing == halted", "missing contains merger",
                              "items[9].price > 5", "status == {{missing}}", "status != {{missing}}", "price > null"});
        rows(Truth::True, {"price != \"lower_band\""});
        // Nor does anything worked out from it, or something without a result, decide.
        rows(Truth::Unknown,
             {"price + missing > 5", "missing * 0 == 0", "price / zero > 5", "price / zero < 5", "price % 5 > 1",
              "sqrt(-1) < 5", "symbol != base + '-USD'", "symbol contains base + 'USD'", "abs(missing) < 5",
              "sum(missing) == 0", "none.min() < 5", "none.average() == 0", "contains(missing, 'x')",
              "missing.contains(x)", "missing.toUpper() == X"});

        // Asking about the value itself is a definite answer.
        rows(Truth::True, {"price != null", "missing == null", "null == missing", "nothing == null", "nan == null"});
        rows(Truth::False, {"price == null", "missing != null", "nothing != null", "null != missing", "null == price",
                            "null == 'missing'"});

        // A bare path asks for a value: none is a plain "no".
        rows(Truth::True, {"status", "flag", "!missing", "!off", "!!flag"});
        rows(Truth::False, {"missing", "missing.deep", "off", "zero", "nothing", "empty", "false_text", "none.0"});

        // Three-valued AND / OR.
        rows(Truth::False, {"price < 50 && volume > 0", "volume > 0 && price < 50", "volume != null && volume > 0"});
        rows(Truth::True, {"price > 50 || volume > 0", "volume > 0 || price > 50", "off && volume > 0 || flag"});
        rows(Truth::Unknown, {"price > 50 && volume > 0", "volume > 0 && price > 50", "price < 50 || volume > 0",
                              "volume > 0 || price < 50", "(volume > 0 || off) && flag"});
    }

    void test_conditions() {
        QFETCH(QString, expr);
        QFETCH(Truth, expected);
        const QJsonObject data = table();
        const auto truth = [&](const QString& e) { return int(ExpressionEngine::evaluate_truth(e, data)); };

        QString why;
        QCOMPARE(int(ExpressionEngine::evaluate_truth(expr, data, &why)), int(expected));
        QCOMPARE(why.isEmpty(), expected != Truth::Unknown); // a reason exactly when there is no answer
        QCOMPARE(ExpressionEngine::condition_syntax_error(expr), QString());

        // The branching overload: true only for a definite yes; no answer is an error, not a "no".
        QString error;
        QCOMPARE(ExpressionEngine::evaluate_condition(expr, data, &error), expected == Truth::True);
        QCOMPARE(error, why);
        QCOMPARE(ExpressionEngine::evaluate_condition(expr, data), expected == Truth::True);

        // The same clause inside a larger condition.
        if (expr.startsWith(QLatin1String("={{")))
            return;
        const int reversed =
            expected == Truth::Unknown ? int(expected) : int(expected == Truth::True ? Truth::False : Truth::True);
        QCOMPARE(truth("!(" + expr + ")"), reversed);
        QCOMPARE(truth("(" + expr + ")"), int(expected));
        QCOMPARE(truth("(" + expr + ") && flag"), int(expected));
        QCOMPARE(truth("off || " + expr), int(expected));
        if (!expr.contains(QLatin1String("}}")))
            QCOMPARE(truth("={{ " + expr + " }}"), int(expected));
    }

    void test_reasons() {
        const auto why = [](const char* expr) {
            QString reason;
            ExpressionEngine::evaluate_truth(QString::fromUtf8(expr), table(), &reason);
            return reason;
        };
        // The clause and the field, not only that something is missing.
        QCOMPARE(why("price > 1 && price < lower_band"),
                 QString("Cannot evaluate 'price < lower_band': the data has no value for 'lower_band'"));
        QCOMPARE(why("price * 2 > bands.middle + 1"),
                 QString("Cannot evaluate 'price * 2 > bands.middle + 1': the data has no value for 'bands.middle'"));
        QCOMPARE(why("price / zero > 5"), QString("Cannot evaluate 'price / zero > 5': 'price / zero' has no result"));
        QCOMPARE(why("status > 5"),
                 QString("Cannot evaluate 'status > 5': '>' compares numbers and 'in progress' is not a number"));
        QCOMPARE(why("price > 5 &&"), QString("Cannot evaluate 'price > 5 &&': something is missing at the end"));
        QCOMPARE(why("price & target"),
                 QString("Cannot evaluate 'price & target': unexpected '&' (did you mean '&&'?)"));
    }

    // Slips that must be found before a run, instead of being taken for a "no".
    void test_more_syntax_errors_data() {
        QTest::addColumn<QString>("expr");
        for (const char* expr : {"price >",
                                 "> 5",
                                 "== 5",
                                 "price >> 5",
                                 "status === active",
                                 "price => 5",
                                 "price <> 5",
                                 "1 < price < 5",
                                 "price > 5 volume > 3",
                                 "price > 5, volume > 3",
                                 "price > 1,000",
                                 "100 200",
                                 "!status == active",
                                 "flag & off",
                                 "flag &off",
                                 "|| flag",
                                 "flag ||",
                                 "flag && && flag",
                                 "(price > 5",
                                 "price > 5)",
                                 "()",
                                 "price * > 5",
                                 "price > * 5",
                                 "price == target *",
                                 "foo(price) > 5",
                                 "price.foo() > 5",
                                 "prices[0 > 5",
                                 "status == \"in progress",
                                 "abs()",
                                 "round(1, 2, 3)",
                                 "{{price} > 5",
                                 "price + > 5"})
            QTest::newRow(expr) << QString::fromUtf8(expr);
    }

    void test_more_syntax_errors() {
        QFETCH(QString, expr);
        const QString syntax = ExpressionEngine::condition_syntax_error(expr);
        QVERIFY(!syntax.isEmpty());
        QString error;
        QVERIFY(!ExpressionEngine::evaluate_condition(expr, table(), &error));
        QCOMPARE(error, syntax);
        QCOMPARE(int(ExpressionEngine::evaluate_truth(expr, table())), int(Truth::Unknown));
    }

    void test_template_values_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QJsonValue>("expected");
        const auto row = [](const char* text, const QJsonValue& expected) {
            QTest::newRow(text) << QString::fromUtf8(text) << expected;
        };
        row("no placeholder", "no placeholder");
        row("={{price * 2}}", 200);
        row("{{price * 2}}", "200");
        row("{{tenth + 0.2}} and {{1 / 4}}", "0.3 and 0.25");
        row("={{price > 5}}", true);
        row("={{headline.contains(rate cut)}}", true);
        row("={{$input}}", table());
        // The key as it is written, before any calculation.
        row("={{day-high}}", 10);
        row("={{day-low}}", 4);
        row("={{Adj Close}}", 12);
        row("={{Price - USD}}", 8);
        row("{{$input.GC=F}}", "2650.5");
        row("={{2024}}", 12);
        row("={{2025}}", 2025);
        row("={{rows.0.Adj Close}}", 5);
        // Never the word null, never a number that stands for nothing.
        row("at {{nothing}}{{missing}}{{price / zero}}", "at ");
        row("={{missing}}", QJsonValue(QJsonValue::Undefined));
        row("={{none.min()}}", QJsonValue(QJsonValue::Undefined));
    }

    void test_template_values() {
        QFETCH(QString, text);
        QFETCH(QJsonValue, expected);
        QCOMPARE(ExpressionEngine::evaluate(QJsonValue(text), table()), expected);
    }

    void test_inserted_text_is_not_a_template() {
        const QJsonObject data{{"note", "{{price}}"}, {"price", 5}};
        QCOMPARE(ExpressionEngine::evaluate("{{note}} at {{price}}", data), QJsonValue("{{price}} at 5"));
    }

    void test_order_of_two_values() {
        const auto order = [](const QJsonValue& a, const QJsonValue& b) {
            return ExpressionEngine::compare_order(a, b).value_or(99);
        };
        QCOMPARE(order(1, 2), -1);
        QCOMPARE(order("10", 9), 1); // numeric text is a number, not text
        QCOMPARE(order(2, "2.0"), 0);
        QCOMPARE(order("2024-01-05", "2024-01-31"), -1);
        QCOMPARE(order("2024-01-05T10:00:00Z", "2024-01-05 10:00"), 0); // no offset reads as UTC on both sides
        QCOMPARE(order("9:30", "10:00"), -1);
        QCOMPARE(order("apple", "pear"), 99);
        QCOMPARE(order(QJsonValue(), 5), 99);
        QCOMPARE(order(5, "2024-01-05"), 99);
    }

    void test_payload_that_is_no_object() {
        QCOMPARE(int(ExpressionEngine::evaluate_truth("value > 5", QJsonValue(6))), int(Truth::True));
        QCOMPARE(int(ExpressionEngine::evaluate_truth("value > 5", QJsonValue())), int(Truth::Unknown));
        QCOMPARE(int(ExpressionEngine::evaluate_truth("price > 5", QJsonValue(6))), int(Truth::Unknown));
        QCOMPARE(int(ExpressionEngine::evaluate_truth("", QJsonValue(6))), int(Truth::False));
    }

    void test_long_input_is_refused_not_a_crash() {
        QString sum = "1";
        for (int i = 0; i < 200000; ++i)
            sum += " + 1";
        QVERIFY(!ExpressionEngine::condition_syntax_error(sum + " > 5").isEmpty());
        QVERIFY(!ExpressionEngine::condition_syntax_error(QString(200000, QLatin1Char('!')) + "flag").isEmpty());
        QVERIFY(!ExpressionEngine::condition_syntax_error(QString(200000, QLatin1Char('['))).isEmpty());
        // A long text in quotes is one token.
        QVERIFY(ExpressionEngine::evaluate_condition("price != '" + QString(200000, QLatin1Char('+')) + "'", market()));
    }
};

QTEST_GUILESS_MAIN(TestExpressionEngine)
#include "tst_expression_engine.moc"
