// tst_report_workbook.cpp — the Excel export of the Report Builder (services/report_builder/
// ReportWorkbook): figures become numbers in a format that prints them as the page does, every table
// and chart gets a sheet, the marks stand on every sheet.

#include "core/report/ReportDocument.h"
#include "core/report/ReportExportAssets.h"
#include "services/report_builder/ReportWorkbook.h"
#include "services/report_builder/SheetNames.h"

#include <QtTest>

#include <cmath>

using namespace fincept;
using report::ReportComponent;
using report::ReportDocument;
namespace wb = services::report_workbook;

namespace {

ReportComponent tsw_block(int id, const char* type, const QString& content = {},
                          const QMap<QString, QString>& config = {}) {
    ReportComponent c;
    c.id = id;
    c.type = QLatin1String(type);
    c.content = content;
    c.config = config;
    return c;
}

const wb::Sheet* tsw_sheet(const QVector<wb::Sheet>& all, const char* name) {
    for (const auto& s : all)
        if (s.name == QLatin1String(name))
            return &s;
    return nullptr;
}

/// The row whose first cell reads `first`; empty when there is none.
QVector<wb::Cell> tsw_row(const wb::Sheet& s, const char* first) {
    for (const auto& row : s.rows)
        if (!row.isEmpty() && row.first().text == QString::fromUtf8(first))
            return row;
    return {};
}

bool tsw_near(double a, double b) {
    return std::fabs(a - b) <= 1e-9 * std::max(1.0, std::fabs(b));
}

} // namespace

class TstReportWorkbook : public QObject {
    Q_OBJECT
  private slots:
    void a_figure_keeps_its_number_and_its_look_data() {
        QTest::addColumn<QString>("printed");
        QTest::addColumn<double>("value");
        QTest::addColumn<double>("number");
        QTest::addColumn<QString>("format");
        QTest::newRow("plain") << "1,234.50" << 1234.5 << 1234.5 << "#,##0.00";
        QTest::newRow("whole") << "12" << 12.0 << 12.0 << "0";
        QTest::newRow("grouped whole") << "1,234" << 1234.0 << 1234.0 << "#,##0";
        QTest::newRow("a year") << "2025" << 2025.0 << 2025.0 << "0";
        QTest::newRow("percent") << "12.5%" << 12.5 << 0.125 << "0.0%";
        QTest::newRow("signed percent") << "+2.1%" << 2.1 << 0.021 << "+0.0%;-0.0%;0.0%";
        QTest::newRow("negative percent") << "-2.1%" << -2.1 << -0.021 << "0.0%";
        QTest::newRow("dollars") << "$1,234" << 1234.0 << 1234.0 << "\"$\"#,##0";
        QTest::newRow("less dollars") << "-$1,234" << -1234.0 << -1234.0 << "\"$\"#,##0";
        QTest::newRow("a code before") << "SEK 12.50" << 12.5 << 12.5 << "\"SEK \"0.00";
        QTest::newRow("a unit behind") << "3.0 USD" << 3.0 << 3.0 << "0.0\" USD\"";
        QTest::newRow("billions") << "$1.2B" << 1.2e9 << 1.2e9 << "\"$\"0.0,,,\"B\"";
        QTest::newRow("thousands") << "15K" << 15000.0 << 15000.0 << "0,\"K\"";
        QTest::newRow("a multiple") << "12.3x" << 12.3 << 12.3 << "0.0\"x\"";
        QTest::newRow("brackets") << "(1,234)" << -1234.0 << -1234.0 << "#,##0;(#,##0)";
        QTest::newRow("a real minus") << QStringLiteral("\u22121.5") << -1.5 << -1.5 << "0.0";
        QTest::newRow("a decimal comma") << "1,5" << 1.5 << 1.5 << "0.0";
    }
    void a_figure_keeps_its_number_and_its_look() {
        QFETCH(QString, printed);
        QFETCH(double, value);
        QFETCH(double, number);
        QFETCH(QString, format);
        const auto c = wb::number_cell(printed, value);
        QVERIFY(tsw_near(c.number, number));
        QCOMPARE(c.format, format);
        QVERIFY(c.text.isEmpty());
    }

    void what_is_not_a_figure_stays_text() {
        const double nan = report::tablefmt::nan_value();
        for (const char* s : {"n/a", "—", "", "Q3 2025", "10 - 12"}) {
            const QString text = QString::fromUtf8(s);
            const auto c = wb::number_cell(text, report::tablefmt::parse_number(text));
            QVERIFY2(!std::isfinite(c.number), s);
            QCOMPARE(c.text, text);
        }
        QCOMPARE(wb::number_cell(QStringLiteral("000001"), 1.0).text, QStringLiteral("000001")); // a ticker of Shenzhen
        QCOMPARE(wb::number_cell(QStringLiteral("1234567890123456"), 1234567890123456.0).text,
                 QStringLiteral("1234567890123456"));
        QCOMPARE(wb::number_cell(QStringLiteral("0.5"), 0.5).format, QStringLiteral("0.0"));
        QCOMPARE(wb::number_cell(QStringLiteral("12"), nan).text, QStringLiteral("12"));
    }

    void a_report_and_its_sheets() {
        ReportDocument d;
        d.metadata.title = QStringLiteral("Results of {{ticker}}");
        d.metadata.author = QStringLiteral("A. Analyst");
        d.metadata.confidentiality = QStringLiteral("Confidential");
        d.metadata.variables.insert(QStringLiteral("ticker"), QStringLiteral("ACME"));
        d.metadata.number_headings = true;
        QString many = QStringLiteral("Day,Close");
        for (int i = 1; i <= 250; ++i)
            many += QStringLiteral("\n%1,%2").arg(i).arg(i * 2);
        d.components = {
            tsw_block(1, "toc"),
            tsw_block(2, "heading", QStringLiteral("Overview")),
            tsw_block(3, "text", QStringLiteral("Sales **rose** at {{ticker}}.\n\n- one\n- two\n\n1. first")),
            tsw_block(4, "stats_block", {},
                      {{QStringLiteral("title"), QStringLiteral("Key figures")},
                       {QStringLiteral("data"), QStringLiteral("Price: $12.40\nChange: -2.1%\nRating: Buy")}}),
            tsw_block(5, "table", {},
                      {{QStringLiteral("title"), QStringLiteral("Income: 2025/26")},
                       {QStringLiteral("csv"),
                        QStringLiteral(
                            "Line,Date,Amount,Share\nSales,2026-11-17,1234567,12.5\nCosts,2026-11-18,-1000000,-3")},
                       {QStringLiteral("col_fmt"),
                        QStringLiteral("[{},{\"type\":\"date\"},{\"type\":\"number\",\"dec\":1,\"div\":1000,\"neg\":"
                                       "\"brackets\"},{\"type\":\"percent\",\"dec\":1}]")},
                       {QStringLiteral("table_style"), QStringLiteral("{\"totals\":\"sum\"}")},
                       {QStringLiteral("note"), QStringLiteral("Thousands of dollars")},
                       {QStringLiteral("source_label"), QStringLiteral("Accounts")}}),
            tsw_block(6, "table", {},
                      {{QStringLiteral("title"), QStringLiteral("Income: 2025/26")}, {QStringLiteral("csv"), many}}),
            tsw_block(7, "chart", {},
                      {{QStringLiteral("title"), QStringLiteral("Prices")},
                       {QStringLiteral("dates"), QStringLiteral("2026-01-02,2026-01-05")},
                       {QStringLiteral("series"),
                        QStringLiteral(
                            "[{\"name\":\"ACME\",\"values\":[50,55]},{\"name\":\"Index\",\"values\":[200,null]}]")},
                       {QStringLiteral("transform"), QStringLiteral("rebased")},
                       {QStringLiteral("sample"), QStringLiteral("1")}}),
            tsw_block(8, "chart", {}, {{QStringLiteral("title"), QStringLiteral("No numbers")}}),
            tsw_block(
                9, "chart", {},
                {{QStringLiteral("chart_type"), QStringLiteral("scatter")},
                 {QStringLiteral("title"), QStringLiteral("Cloud")},
                 {QStringLiteral("series"), QStringLiteral("[{\"name\":\"P\",\"values\":[1,2],\"x\":[10,20]}]")}}),
        };
        const auto all = wb::sheets(d, {}, {});
        QStringList names;
        for (const auto& s : all)
            names << s.name;
        QCOMPARE(names,
                 (QStringList{QStringLiteral("Report"), QStringLiteral("Income 2025 26"),
                              QStringLiteral("Income 2025 26 2"), QStringLiteral("Prices"), QStringLiteral("Cloud")}));

        // The report itself, in its reading order.
        const auto& first = all.first();
        QCOMPARE(first.rows.first().first().text, QStringLiteral("Results of ACME"));
        QVERIFY(!tsw_row(first, "Confidential").isEmpty());
        QVERIFY(!tsw_row(first, "1  Overview").isEmpty());
        QVERIFY(!tsw_row(first, "Sales rose at ACME.").isEmpty());
        QVERIFY(!tsw_row(first, "• two").isEmpty() && !tsw_row(first, "1. first").isEmpty());
        QVERIFY(tsw_near(tsw_row(first, "Price").at(1).number, 12.4));
        QCOMPARE(tsw_row(first, "Change").at(1).format, QStringLiteral("0.0%"));
        QCOMPARE(tsw_row(first, "Rating").at(1).text, QStringLiteral("Buy"));
        QVERIFY(!tsw_row(first, "Table: Income: 2025/26 (sheet \"Income 2025 26\")").isEmpty());

        // A table: its unit and source on top, numbers below, the total too.
        const auto& income = *tsw_sheet(all, "Income 2025 26");
        QVERIFY(!tsw_row(income, "Thousands of dollars").isEmpty());
        QVERIFY(!tsw_row(income, "Source: Accounts").isEmpty());
        QVERIFY(!tsw_row(income, "Confidential").isEmpty());
        const auto sales = tsw_row(income, "Sales"), costs = tsw_row(income, "Costs"), total = tsw_row(income, "Total");
        QCOMPARE(sales.size(), 4);
        QCOMPARE(sales.at(1).number, 46343.0); // 17 November 2026
        QCOMPARE(sales.at(1).format, QStringLiteral("d mmm yyyy"));
        QVERIFY(tsw_near(sales.at(2).number, 1234.567) && sales.at(2).format == QStringLiteral("#,##0.0"));
        QVERIFY(tsw_near(sales.at(3).number, 0.125));
        QVERIFY(tsw_near(costs.at(2).number, -1000.0) && costs.at(2).format == QStringLiteral("#,##0.0;(#,##0.0)"));
        QVERIFY(tsw_near(total.at(2).number, 234.567) && total.at(2).strong);

        // More rows than a page prints.
        QVERIFY(tsw_sheet(all, "Income 2025 26 2")->rows.size() > 250);

        // A chart: its numbers as drawn, a gap as an empty cell, and the warning about sample data.
        const auto& prices = *tsw_sheet(all, "Prices");
        QVERIFY(prices.rows.at(1).first().text.startsWith(QStringLiteral("SAMPLE DATA")));
        const auto heads = tsw_row(prices, "Date");
        QCOMPARE(heads.size(), 3);
        QCOMPARE(heads.at(2).text, QStringLiteral("Index"));
        const auto& last = prices.rows.last();
        QCOMPARE(last.at(0).number, 46027.0); // 5 January 2026
        QVERIFY(tsw_near(last.at(1).number, 110.0));
        QVERIFY(std::isnan(last.at(2).number) && last.at(2).text.isEmpty());
        const auto& cloud = *tsw_sheet(all, "Cloud");
        QCOMPARE(cloud.rows.last().size(), 2);
        QCOMPARE(cloud.rows.last().at(0).number, 20.0);

        QVERIFY(wb::sheets(d, {}, [] { return true; }).isEmpty());
    }

    void names_excel_accepts() {
        QCOMPARE(services::sheet_name(QStringLiteral("a/b\\c[1]*'"), {}, QStringLiteral("x")),
                 QStringLiteral("a b c 1"));
        QCOMPARE(services::sheet_name(QStringLiteral(" ?"), {}, QStringLiteral("Table")), QStringLiteral("Table"));
        const QString longest(40, QLatin1Char('y'));
        const QString one = services::sheet_name(longest, {}, {});
        QCOMPARE(one.size(), 31);
        const QString two = services::sheet_name(longest, {one.toUpper()}, {});
        QVERIFY(two.size() <= 31 && two.endsWith(QStringLiteral(" 2")));
    }
};

QTEST_MAIN(TstReportWorkbook)
#include "tst_report_workbook.moc"
