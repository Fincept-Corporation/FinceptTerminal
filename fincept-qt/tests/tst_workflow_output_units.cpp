// tst_workflow_output_units — what the run log of the workflow editor prints for a node's numbers
// (services/workflow/OutputUnits.h, screens/node_editor/properties/ResultPresentation.h). A backtest
// trade of +3.04 % was shown as +0.03%, the optimiser's 14.2 % expected return as 0.1420, and the
// only line above a list of trades joined their entry prices.

#include "screens/node_editor/properties/ResultPresentation.h"
#include "ui/formatting/FormatSettings.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QTest>

using namespace fincept::workflow;

namespace {

QJsonArray rows_of(const char* json) {
    return QJsonDocument::fromJson(json).array();
}

double day_ms(int y, int m, int d) {
    return static_cast<double>(QDate(y, m, d).startOfDay().toMSecsSinceEpoch());
}

} // namespace

class TstWorkflowOutputUnits : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        namespace fmt = fincept::ui::formatting;
        auto& settings = fmt::FormatSettings::instance();
        settings.reset_to_defaults();
        settings.set_values(fmt::FormatSettings::Values{});
        settings.set_locale(QLocale(QLocale::English, QLocale::UnitedStates));
        settings.set_compact_scheme(fmt::Compact::Auto);
        settings.set_timezone_mode(fmt::TimeZoneMode::UTC);
        settings.set_hour_cycle(fmt::HourCycle::H24);
    }

    void numbers_are_printed_in_their_unit_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("table");
        QTest::addColumn<double>("value");
        QTest::addColumn<QString>("text");
        const auto row = [](const char* key, double value, const char* text, const char* table = "") {
            QTest::addRow("%s%s%s = %s", table, *table ? "." : "", key, text)
                << QString::fromLatin1(key) << QString::fromLatin1(table) << value << QString::fromUtf8(text);
        };
        // Backtest: its fractions, counts, amounts and prices.
        row("pnlPercent", 0.0304, "+3.04%");
        row("pnlPercent", -0.125, "-12.50%");
        row("totalReturn", 0.4567, "+45.67%");
        row("annualizedReturn", 0.12, "+12.00%");
        row("maxDrawdown", 0.2134, "21.34%");
        row("winRate", 0.55, "55.00%");
        row("volatility", 0.178, "17.80%");
        row("averageTradeReturn", 0.0081, "+0.81%");
        row("expectancy", 0.0021, "+0.21%");
        row("exposureTime", 0.75, "75.00%");
        row("alpha", 0.03, "3.00%");
        row("avgWinPct", 0.031, "3.10%");
        row("beta", 1.1234, "1.12");
        row("sharpeRatio", 1.456, "1.46");
        row("profitFactor", 1.8, "1.80");
        row("totalTrades", 34, "34");
        row("holdingPeriod", 12, "12");
        row("pnl", 304.0, "+304.00");
        row("avgWin", 120.5, "120.50");
        row("finalCapital", 101234.5, "101,234.50");
        row("entryPrice", 101.2345, "101.23");
        // Portfolio Optimization
        row("expected_annual_return", 0.142, "+14.20%");
        row("annual_volatility", 0.178, "17.80%");
        row("risk_free_rate", 0.05, "5.00%");
        row("return", 0.142, "+14.20%");
        row("sharpe_ratio", 0.517, "0.52");
        row("sharpe", 0.517, "0.52");
        row("AAPL", 0.4, "40.00%", "weights");
        row("AAPL", 0.1, "+10.00%", "implied_returns");
        row("AAPL", 0.25, "25.00%", "asset_volatility");
        row("AAPL", 41.5, "41.50%", "risk_contributions");
        // Performance Metrics, Risk Analysis, Drawdown, Market Regime, Monte Carlo
        row("annualized_volatility", 0.21, "21.00%");
        row("mean_daily_return", 0.00012, "+0.0120%");
        row("avg_daily_return", 0.0005, "+0.0500%");
        row("var", 0.0312, "3.12%");
        row("current_drawdown", 0.05, "5.00%");
        row("current_drawdown_pct", 5.0, "5.00%");
        row("max_drawdown_pct", 21.34, "21.34%");
        row("confidence", 0.95, "95.00%");
        row("confidence", 95.0, "95.00%");
        row("win_rate", 0.55, "55.00%");
        row("prob_profit", 0.61, "61.00%");
        row("p5", 91.239, "91.24");
        row("0.95", 12.345, "12.35", "value_at_risk");
        row("horizon_days", 10, "10");
        // Quotes, positions, funds
        row("change_percent", 3.04, "+3.04%");
        row("change_percent", -0.004, "-0.0040%");
        row("change_percent", 0.0, "0.00%");
        row("vix_change_percent", -4.5, "-4.50%");
        row("pnl_pct", 3.04, "+3.04%");
        row("volume", 1500, "1.5K");
        row("used_margin", 2500.0, "2,500.00");
        row("available_balance", 10000.0, "10,000.00");
        row("collateral", 10000.0, "10,000.00");
        row("quantity", 12, "12");
        // Options Chain, Ticker Stats and Stock Screener: "gross_margins" and "gross_margin" differ.
        row("implied_volatility", 0.2345, "23.45%");
        row("iv30", 23.45, "23.45%");
        row("gross_margins", 0.451, "45.10%");
        row("gross_margin", 45.1, "45.10%");
        row("return_on_equity", 0.31, "31.00%");
        row("roe", 31.0, "31.00%");
        row("earnings_growth", -0.05, "-5.00%");
        row("held_percent_insiders", 0.02, "2.00%");
        row("dividend_yield", 0.45, "0.45%");
        row("debt_equity_pct", 150.0, "150.00%");
        // No unit, and no figure that looks like nothing.
        row("value", 71.234, "71.23");
        row("value", 0.0042, "0.00420");
        row("value", 0.00001234, "0.0000123");
        row("value", 3.0, "3");
        row("gamma", 0.000123, "0.000123");
        row("recovery_time", 12, "12"); // bars, not 1970
    }
    void numbers_are_printed_in_their_unit() {
        QFETCH(QString, key);
        QFETCH(QString, table);
        QFETCH(double, value);
        QFETCH(QString, text);
        QCOMPARE(result_number(key, value, table), text);
    }

    // The two spellings of one word are two different keys: the old rule folded them into one.
    void a_trades_percent_is_a_fraction_whatever_its_sign() {
        QCOMPARE(output_unit("pnlPercent"), OutputUnit::Fraction);
        QCOMPARE(output_unit("pnl_percent"), OutputUnit::Percent);
        QCOMPARE(output_unit("change_percent"), OutputUnit::Percent);
        QVERIFY(result_is_signed("pnlPercent"));
        QVERIFY(result_is_signed("change"));
        QVERIFY(!result_is_signed("exchange_fee"));
        QVERIFY(!result_is_signed("returnBars"));
        QVERIFY(!result_is_signed("return_on_equity"));
    }

    // The screener script declares a unit for each of its fields; the list must agree with it.
    void the_screeners_percent_fields_are_known() {
        QFile script(QStringLiteral(FINCEPT_SOURCE_DIR "/scripts/screener_data.py"));
        QVERIFY(script.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString text = QString::fromUtf8(script.readAll());
        // ("roe", "ROE %", "returnonequity...", "returnOnEquity...", "Profitability", "pct", ...
        // (An ordinary literal: moc loses the class after a raw one inside a macro.)
        const QString text_item = QStringLiteral("\"[^\"]*\",\\s*");
        const QRegularExpression field(QStringLiteral("\\(\\s*\"([a-z0-9_]+)\",\\s*%1%1(?:%1%1)?"
                                                      "\"(pct|ratio|price|days|years|score)\"")
                                           .arg(text_item));
        int percent = 0;
        for (auto it = field.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const OutputUnit unit = output_unit(m.captured(1));
            if (m.captured(2) == QLatin1String("pct")) {
                ++percent;
                QVERIFY2(unit == OutputUnit::Percent, qPrintable(m.captured(1)));
            } else {
                QVERIFY2(unit != OutputUnit::Percent && unit != OutputUnit::Fraction && unit != OutputUnit::Share,
                         qPrintable(m.captured(1)));
            }
        }
        QVERIFY2(percent >= 30, qPrintable(QString::number(percent)));
    }

    void prices_have_the_decimals_of_their_instrument() {
        const ResultRow fx = result_row(QJsonObject{{"symbol", "EURUSD=X"}, {"price", 1.0834}, {"change", 0.0012}});
        QCOMPARE(result_number("price", 1.0834, {}, fx), QString("1.0834"));
        QCOMPARE(result_number("change", 0.0012, {}, fx), QString("+0.0012"));
        const ResultRow share = result_row(QJsonObject{{"symbol", "AAPL"}, {"price", 231.5}, {"change", -1.25}});
        QCOMPARE(result_number("price", 231.5, {}, share), QString("231.50"));
        QCOMPARE(result_number("change", -1.25, {}, share), QString("-1.25"));
        // A change without its price keeps enough digits to be seen.
        QCOMPARE(result_number("change", 0.0012), QString("+0.00120"));
    }

    void moments_and_durations() {
        QVERIFY(is_time_key("timestamp"));
        QVERIFY(is_time_key("entryDate"));
        QVERIFY(is_time_key("market_time"));
        QVERIFY(!is_time_key("holdingPeriod"));
        QCOMPARE(output_time_ms("market_time", 1734998400.0), 1734998400000.0);
        QCOMPARE(output_time_ms("timestamp", 1734998400000.0), 1734998400000.0);
        QCOMPARE(output_time_ms("timestamp", 86400.0), 86400000.0); // the second day of 1970 is a day
        QVERIFY(std::isnan(output_time_ms("recovery_time", 12.0)));
        QCOMPARE(result_time_ms("entryDate", QJsonValue("2024-03-01")), day_ms(2024, 3, 1));
        QCOMPARE(result_time_ms("entryDate", QJsonValue("2024-03-01 (Friday)")), day_ms(2024, 3, 1));
        QCOMPARE(result_time_ms("entryDate", QJsonValue("2024-03-01T09:30:00Z")), 1709285400000.0);
        QVERIFY(std::isnan(result_time_ms("exitDate", QJsonValue())));
        QVERIFY(std::isnan(result_time_ms("exitDate", QJsonValue("open"))));
        QCOMPARE(result_number("timestamp", 0.0), fincept::ui::formatting::placeholder());
        QCOMPARE(result_number("timestamp", 1734998400.0), QString("12/24/24 00:00"));
        QCOMPARE(result_number("market_time", 1734998400000.0), QString("12/24/24 00:00"));
    }

    void an_object_is_written_out_with_the_units_of_its_fields() {
        const QJsonObject portfolio{{"return", 0.142}, {"volatility", 0.178}, {"sharpe", 0.517}};
        QCOMPARE(result_text("max_sharpe", portfolio), QString("RETURN +14.20%, SHARPE 0.52, VOLATILITY 17.80%"));
        const QJsonObject with_weights{{"weights", QJsonObject{{"AAPL", 0.4}, {"MSFT", 0.6}}}};
        QCOMPARE(result_text("max_sharpe", with_weights), QString("WEIGHTS (AAPL 40.00%, MSFT 60.00%)"));
        QCOMPARE(result_text("x", QJsonValue(QJsonObject{{"_skipped", true}, {"reason", "closed"}})),
                 QString("REASON closed"));
        QCOMPARE(result_text("x", QJsonValue()), fincept::ui::formatting::placeholder());
        QCOMPARE(result_text("x", QJsonArray{1, 2}), QString("[1,2]"));
        QJsonObject wide;
        for (int i = 0; i < 60; ++i)
            wide.insert(QStringLiteral("field_%1").arg(i), 1.5);
        QVERIFY(result_text("x", wide).size() <= 161);
        QVERIFY(result_text("x", wide).endsWith(QStringLiteral("…")));
    }

    void trades_are_drawn_as_what_they_made_together() {
        // In entry order; the second closes before the first, the last is still open.
        const QJsonArray trades = rows_of(R"([
            {"symbol":"A","side":"long","entryDate":"2024-01-02","exitDate":"2024-02-10","entryPrice":100,"exitPrice":110,"pnl":100,"pnlPercent":0.1},
            {"symbol":"B","side":"long","entryDate":"2024-01-05","exitDate":"2024-01-20","entryPrice":50,"exitPrice":45,"pnl":-50,"pnlPercent":-0.1},
            {"symbol":"A","side":"long","entryDate":"2024-02-12","exitDate":"2024-02-20","entryPrice":108,"exitPrice":120,"pnl":25,"pnlPercent":0.11},
            {"symbol":"B","side":"long","entryDate":"2024-02-15","exitDate":null,"entryPrice":44,"exitPrice":60,"pnl":999,"pnlPercent":0.36,"exitReason":"open"}])");
        const QVector<QPointF> curve = closed_trades_curve(trades);
        QCOMPARE(curve.size(), 4);
        QCOMPARE(curve[0], QPointF(day_ms(2024, 1, 2), 0.0));
        QCOMPARE(curve[1], QPointF(day_ms(2024, 1, 20), -50.0));
        QCOMPARE(curve[2], QPointF(day_ms(2024, 2, 10), 50.0));
        QCOMPARE(curve[3], QPointF(day_ms(2024, 2, 20), 75.0));

        // Two trades closed on one day are one step.
        const QVector<QPointF> same_day = closed_trades_curve(rows_of(R"([
            {"entryDate":"2024-01-02","exitDate":"2024-01-09","pnl":10},
            {"entryDate":"2024-01-03","exitDate":"2024-01-09","pnl":5}])"));
        QCOMPARE(same_day.size(), 2);
        QCOMPARE(same_day.last().y(), 15.0);

        QVERIFY(
            closed_trades_curve(rows_of(R"([{"entryDate":"2024-01-02","exitDate":"2024-01-09","pnl":10}])")).isEmpty());
        QVERIFY(closed_trades_curve(rows_of(R"([{"date":"2024-01-02","close":10},{"date":"2024-01-03","close":11}])"))
                    .isEmpty());
        QVERIFY(closed_trades_curve({}).isEmpty());
    }

    void only_a_history_makes_a_line_of_one_column_data() {
        QTest::addColumn<QByteArray>("rows");
        QTest::addColumn<QString>("time_key");
        QTest::addColumn<QString>("column");
        QTest::newRow("closes")
            << QByteArray(R"([{"date":"2024-01-01","close":1,"rsi":50},{"date":"2024-01-02","close":2,"rsi":51}])")
            << "date" << "close";
        QTest::newRow("values, newest first")
            << QByteArray(R"([{"date":"2024-01-02","value":2},{"date":"2024-01-01","value":1}])") << "date" << "value";
        QTest::newRow("first number")
            << QByteArray(R"([{"date":"2024-01-01","drawdown":0.1},{"date":"2024-01-02","drawdown":0.2}])") << "date"
            << "drawdown";
        QTest::newRow("trades: two moments")
            << QByteArray(
                   R"([{"entryDate":"2024-01-01","exitDate":"2024-01-05","entryPrice":100},{"entryDate":"2024-01-02","exitDate":"2024-01-06","entryPrice":101}])")
            << "entryDate" << "";
        QTest::newRow("orders have a side")
            << QByteArray(
                   R"([{"timestamp":1704067200,"side":"buy","price":100},{"timestamp":1704153600,"side":"sell","price":101}])")
            << "timestamp" << "";
        QTest::newRow("orders have an id")
            << QByteArray(
                   R"([{"timestamp":1704067200,"order_id":"1","price":100},{"timestamp":1704153600,"order_id":"2","price":101}])")
            << "timestamp" << "";
        QTest::newRow("two series in one list")
            << QByteArray(
                   R"([{"date":"2024-01-01","symbol":"A","close":1},{"date":"2024-01-02","symbol":"A","close":2},{"date":"2024-01-01","symbol":"B","close":9}])")
            << "date" << "";
        QTest::newRow("quotes of one moment")
            << QByteArray(
                   R"([{"timestamp":1704067200,"symbol":"A","price":1},{"timestamp":1704067200,"symbol":"B","price":9}])")
            << "timestamp" << "";
        QTest::newRow("no moment") << QByteArray(R"([{"symbol":"A","price":1},{"symbol":"B","price":9}])") << "" << "";
        QTest::newRow("no number") << QByteArray(
                                          R"([{"date":"2024-01-01","title":"a"},{"date":"2024-01-02","title":"b"}])")
                                   << "date" << "";
    }
    void only_a_history_makes_a_line_of_one_column() {
        QFETCH(QByteArray, rows);
        QFETCH(QString, time_key);
        QFETCH(QString, column);
        const QJsonArray list = rows_of(rows.constData());
        QCOMPARE(series_column(list, list.first().toObject().keys(), time_key), column);
    }

    void headings() {
        QCOMPARE(result_heading("change_percent"), QString("CHANGE %"));
        QCOMPARE(result_heading("pnlPercent"), QString("PNL %"));
        QCOMPARE(result_heading("sharpeRatio"), QString("SHARPE RATIO"));
        QVERIFY(result_key_is_hidden("_skipped"));
        QVERIFY(!result_key_is_hidden("status"));
    }
};

QTEST_GUILESS_MAIN(TstWorkflowOutputUnits)
#include "tst_workflow_output_units.moc"
