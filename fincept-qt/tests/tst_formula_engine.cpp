// Dates in spreadsheet formulas (src/screens/excel/FormulaEngine). A date cell holds its date as text, as the
// grid shows it; a calculation with one gives the serial number Excel has in the cell. Beside a number the two
// have to mean the same day. Expected values: Excel's own (serial 45306 = 2024-01-15).

#include "screens/excel/FormulaEngine.h"

#include <QHash>
#include <QTest>

namespace fe = fincept::screens::formula;

namespace {

struct Sheet : fe::EvalContext {
    QHash<QPair<int, int>, fe::Value> cells;
    fe::Value cell(const QString&, int row, int col) override { return cells.value({row, col}); }
    int row_count(const QString&) override { return 20; }
    int col_count(const QString&) override { return 8; }
    /// `texts` down column `col`, from row 1.
    void column(int col, const QStringList& texts) {
        for (int r = 0; r < texts.size(); ++r) {
            bool number = false;
            const double d = texts[r].toDouble(&number);
            cells[{r, col}] = number ? fe::Value::num(d) : fe::Value::str(texts[r]);
        }
    }
};

} // namespace

class TstFormulaEngine : public QObject {
    Q_OBJECT

    Sheet sheet_;
    fe::Value of(const char* text) { return fe::evaluate(fe::compile(QString::fromLatin1(text)), sheet_); }
    bool truth(const char* text) {
        const fe::Value v = of(text);
        return v.is_bool() && v.boolean;
    }
    double number(const char* text) {
        const fe::Value v = of(text);
        return v.is_number() ? v.number : qQNaN();
    }

  private slots:
    void init() {
        sheet_.cells.clear();
        sheet_.column(0, {"2024-01-15", "2024-01-20", "2024-02-14", "2024-03-01"}); // A1:A4
        sheet_.column(1, {"10", "20", "30", "40"});                                 // B1:B4
        sheet_.column(2, {"apple", "2024-01-20 note", "Zoo", "7"});                 // C1:C4
    }

    void a_date_against_a_calculated_one() {
        QVERIFY(!truth("=A2>A1+30")); // 20 January is not after 14 February
        QVERIFY(truth("=A3=A1+30"));
        QVERIFY(truth("=A4>A1+30"));
        QVERIFY(truth("=A1+30<A4"));
        QVERIFY(truth("=A4=MAX(A1:A4)"));
        QVERIFY(truth("=A1>45305"));
        QVERIFY(truth("=A1<A2")); // two cells
        QVERIFY(truth("=A2=\"2024-01-20\""));
    }

    void text_stays_text() {
        QVERIFY(truth("=C1>999999")); // Excel ranks any text above any number
        QVERIFY(truth("=C2>999999")); // a note that starts with a date is one
        QVERIFY(truth("=C1<C3"));
        QVERIFY(!truth("=C1=0"));
    }

    void counting_and_adding_by_date() {
        QCOMPARE(number("=COUNTIF(A1:A4,\">\"&A1+30)"), 1.0);
        QCOMPARE(number("=COUNTIF(A1:A4,\">=\"&A1+30)"), 2.0);
        QCOMPARE(number("=COUNTIF(A1:A4,A1+30)"), 1.0);
        QCOMPARE(number("=COUNTIF(A1:A4,\"<>\"&A1+30)"), 3.0);
        QCOMPARE(number("=SUMIF(A1:A4,\">\"&A1+4,B1:B4)"), 90.0);
        QCOMPARE(number("=COUNTIF(C1:C4,\">5\")"), 1.0); // texts are not numbers
    }

    void looking_up_a_calculated_date() {
        QCOMPARE(number("=MATCH(A1+30,A1:A4,0)"), 3.0);
        QCOMPARE(number("=MATCH(A1+29,A1:A4,1)"), 2.0);
        QCOMPARE(number("=VLOOKUP(A1+5,A1:B4,2,FALSE)"), 20.0);
    }

    void dates_in_sums() {
        QCOMPARE(number("=SUMPRODUCT(A1:A2,B1:B2)"), 45306.0 * 10 + 45311.0 * 20);
        QCOMPARE(number("=AVERAGEIF(B1:B4,\"<25\",A1:A4)"), (45306.0 + 45311.0) / 2);
        // 15 Jan, 20 Jan, 14 Feb, 1 Mar against 10, 20, 30, 40.
        const double x[] = {0, 5, 30, 46}, mean = 81.0 / 4;
        double sxy = 0, sxx = 0;
        for (int i = 0; i < 4; ++i) {
            sxy += (x[i] - mean) * (10.0 * i - 15.0);
            sxx += (x[i] - mean) * (x[i] - mean);
        }
        QVERIFY(qAbs(number("=CORREL(A1:A4,B1:B4)") - sxy / std::sqrt(sxx * 500.0)) < 1e-9);
    }
};

QTEST_APPLESS_MAIN(TstFormulaEngine)
#include "tst_formula_engine.moc"
