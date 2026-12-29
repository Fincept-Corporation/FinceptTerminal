// TableCells: one cell of somebody's table, read the way it is written. Dates are checked against
// pandas, the rest by hand.

#include "services/analytics/TableCells.h"

#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QVariantList>
#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;
using Kind = CellReading::Kind;

namespace {
const double kNone = qQNaN();
constexpr double kMarch4 = 1772582400000.0; // 2026-03-04
constexpr double kDay = 86400000.0;

bool same(double a, double b) {
    return (std::isnan(a) && std::isnan(b)) || std::abs(a - b) <= 1e-12 * std::max(1.0, std::abs(b));
}
} // namespace

class TstTableCells : public QObject {
    Q_OBJECT
  private slots:
    void numbers_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("point"); // read with a decimal point
        QTest::addColumn<double>("comma"); // read with a decimal comma
        const auto row = [](const char* text, double point, double comma) {
            QTest::newRow(text) << QString::fromUtf8(text) << point << comma;
        };
        row("5", 5, 5);
        row("0", 0, 0);
        row("-17", -17, -17);
        row("+3", 3, 3);
        row("1.5", 1.5, kNone);
        row("1,5", kNone, 1.5);
        row(".5", 0.5, kNone);
        row("1,234", 1234, 1.234); // nobody can tell
        row("1.234", 1.234, 1234);
        row("10,500", 10500, 10.5);
        row("0,123", kNone, 0.123); // no thousands begin with 0
        row("0.123", 0.123, kNone);
        row("1234.567", 1234.567, kNone);
        row("1,234.5", 1234.5, kNone);
        row("1.234,5", kNone, 1234.5);
        row("1,234,567", 1234567, kNone);
        row("1.234.567", kNone, 1234567);
        row("12,34,567.25", 1234567.25, kNone); // India
        row("1 234 567", 1234567, 1234567);
        row("1 234,50", kNone, 1234.5);
        row("1\u202F234,50", kNone, 1234.5); // France: a narrow no-break space
        row("1'234.50", 1234.5, kNone);
        row("1\u2019234.50", 1234.5, kNone); // Switzerland
        row("(1,200.50)", -1200.5, kNone);
        row("1,234.50-", -1234.5, kNone); // ledgers
        row("\u2212" "3.25", -3.25, kNone);
        row("1e5", 1e5, 1e5);
        row("1.5E-3", 0.0015, kNone);
        row("  42  ", 42, 42);
        row("123456789012345", 123456789012345.0, 123456789012345.0);
        row("0.1234567890123456789", 0.1234567890123456789, kNone);
    }
    void numbers() {
        QFETCH(QString, text);
        QFETCH(double, point);
        QFETCH(double, comma);
        const CellReading r = read_cell_text(text);
        QCOMPARE(r.kind, Kind::Number);
        QVERIFY2(same(r.value, point), qPrintable(QString::number(r.value, 'g', 17)));
        QVERIFY2(same(r.other, comma), qPrintable(QString::number(r.other, 'g', 17)));
        QCOMPARE(r.unclear(), !std::isnan(point) && !std::isnan(comma) && point != comma);
    }

    void units() {
        const auto unit = [](const char* text) { return currency_text(read_cell_text(QString::fromUtf8(text)).currency); };
        QCOMPARE(unit("$1,234.50"), QStringLiteral("$"));
        QCOMPARE(unit("-$5"), QStringLiteral("$"));
        QCOMPARE(unit("$-5"), QStringLiteral("$"));
        QCOMPARE(unit("1.234,56 \u20AC"), QStringLiteral("\u20AC"));
        QCOMPARE(unit("\u20B912,34,567"), QStringLiteral("\u20B9"));
        QCOMPARE(unit("US$5"), QStringLiteral("US$"));
        QCOMPARE(unit("R$ 5,00"), QStringLiteral("R$"));
        QCOMPARE(unit("USD 1,234.50"), QStringLiteral("USD"));
        QCOMPARE(unit("5EUR"), QStringLiteral("EUR")); // no exponent
        QCOMPARE(unit("5"), QString());
        QCOMPARE(read_cell_text(u"($5.00)").value, -5.0);
        const CellReading r = read_cell_text(u"-12.5 %");
        QCOMPARE(r.kind, Kind::Number);
        QVERIFY(r.percent);
        QCOMPARE(r.value, -12.5); // the figure as written
    }

    void what_only_looks_like_a_number() {
        for (const char* text : {"00123", "007", "12345678901234567890", "1.2.3", "12:30", "5-3", "3M", "A12", "1,2,3", "555 123 4567",
                                 "1,234 567", "--5", "5 6", "$", "%", "1e", "12abc", "US0378331005", "BRK.B", "1/2", "(5"}) {
            const CellReading r = read_cell_text(QString::fromUtf8(text));
            QVERIFY2(r.kind == Kind::Text, text);
        }
    }

    void dates_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("day_first");
        QTest::addColumn<double>("month_first");
        const auto row = [](const char* text, double day, double month) {
            QTest::newRow(text) << QString::fromUtf8(text) << day << month;
        };
        const auto once = [&row](const char* text, double day) { row(text, day, day); };
        const double april3 = kMarch4 + 30 * kDay;
        once("2026-03-04", kMarch4);
        once("2026/3/4", kMarch4);
        once("2026.03.04", kMarch4);
        row("04/03/2026", kMarch4, april3); // nobody can tell
        row("4-3-26", kMarch4, april3);
        row("25/03/2026", kMarch4 + 21 * kDay, kNone);
        row("03/25/2026", kNone, kMarch4 + 21 * kDay);
        once("4.3.2026", kMarch4); // dots: always the day first
        once("4 Mar 2026", kMarch4);
        once("04-Mar-26", kMarch4);
        once("Mar 4, 2026", kMarch4);
        once("March 4 2026", kMarch4);
        once("4 March 2026", kMarch4);
        once("2026-03", kMarch4 - 3 * kDay);
        once("Mar 2026", kMarch4 - 3 * kDay);
        once("Mar-26", kMarch4 - 3 * kDay);
        once("Q1 2026", kMarch4 - 62 * kDay);
        once("2026-Q1", kMarch4 - 62 * kDay);
        once("2026Q2", kMarch4 + 28 * kDay);
        once("2026-03-04T10:15:30.250+05:30", 1772599530250.0);
        once("2026-03-04 10:15", kMarch4 + 10.25 * 3600000);
        once("2026-03-04T10:15:00Z", kMarch4 + 10.25 * 3600000);
        once("2026-03-04 10:15:00 GMT", kMarch4 + 10.25 * 3600000);
        once("2026-03-04 10:15 PM", kMarch4 + 22.25 * 3600000);
        once("4 Mar 2026, 12:05 AM", kMarch4 + 5 * 60000);
        once("29/02/2024", 1709164800000.0);
        once("31-Dec-70", 31449600000.0);
    }
    void dates() {
        QFETCH(QString, text);
        QFETCH(double, day_first);
        QFETCH(double, month_first);
        const CellReading r = read_cell_text(text);
        QCOMPARE(r.kind, Kind::Date);
        if (text == QLatin1String("29/02/2024"))
            month_first = kNone; // there is no month 29
        QVERIFY2(same(r.value, day_first), qPrintable(QString::number(r.value, 'f', 0)));
        QVERIFY2(same(r.other, month_first), qPrintable(QString::number(r.other, 'f', 0)));
    }

    void days_that_do_not_exist() {
        for (const char* text : {"2026-02-29", "2026-13-01", "31/04/2026", "2026-00-10", "2026-03-04 25:00", "2026-7",
                                 "Mar 4", "May", "Q5 2026", "0/0/2026"})
            QVERIFY2(read_cell_text(QString::fromUtf8(text)).kind == Kind::Text, text);
        QCOMPARE(day_start_ms(1970, 1, 1), 0.0);
        QCOMPARE(day_start_ms(2024, 2, 29), 1709164800000.0);
        QCOMPARE(day_start_ms(1900, 1, 1), -2208988800000.0);
        QCOMPARE(day_start_ms(2100, 12, 31), 4133894400000.0);
        QVERIFY(std::isnan(day_start_ms(1900, 2, 29)));
        QVERIFY(std::isnan(day_start_ms(2026, 6, 31)));
    }

    void words_for_nothing_and_yes_and_no() {
        for (const char* text : {"N/A", "n/a", "null", "NaN", "-", "--", "\u2013", "#N/A", "(null)", "<NA>"}) {
            const CellReading r = read_cell_text(QString::fromUtf8(text));
            QVERIFY2(r.kind == Kind::Blank && r.surely, text);
        }
        for (const char* text : {"NA", "none", "?", "..", "."}) { // may be a name
            const CellReading r = read_cell_text(QString::fromUtf8(text));
            QVERIFY2(r.kind == Kind::Blank && !r.surely, text);
        }
        QCOMPARE(read_cell_text(QStringView()).kind, Kind::Empty);
        QCOMPARE(read_cell_text(u" \t\u00A0 ").kind, Kind::Empty);
        QCOMPARE(read_cell_text(u"TRUE").value, 1.0);
        QCOMPARE(read_cell_text(u"no").value, 0.0);
        QCOMPARE(read_cell_text(u"no").kind, Kind::YesNo);
        for (const char* text : {"#DIV/0!", "#NAME?", "#REF!", "#VALUE!"})
            QVERIFY2(read_cell_text(QString::fromUtf8(text)).kind == Kind::Error, text);
        QCOMPARE(read_cell_text(u"#1").kind, Kind::Text);
        QCOMPARE(read_cell_text(QString(500, QLatin1Char('9'))).kind, Kind::Text);
    }

    void typed_cells() {
        QCOMPARE(read_cell(QVariant()).kind, Kind::Empty);
        QCOMPARE(read_cell(QVariant(QMetaType(QMetaType::Nullptr))).kind, Kind::Empty);
        QCOMPARE(read_cell(2.5).value, 2.5);
        QCOMPARE(read_cell(7).other, 7.0);
        QCOMPARE(read_cell(qint64(1) << 40).value, 1099511627776.0);
        QCOMPARE(read_cell(qQNaN()).kind, Kind::Empty);
        QCOMPARE(read_cell(qInf()).kind, Kind::Empty);
        QCOMPARE(read_cell(true).kind, Kind::YesNo);
        QCOMPARE(read_cell(QDate(2026, 3, 4)).value, kMarch4);
        QCOMPARE(read_cell(QDateTime(QDate(2026, 3, 4), QTime(1, 0), QTimeZone::UTC)).value, kMarch4 + 3600000);
        QCOMPARE(read_cell(QStringLiteral("1.5")).value, 1.5);
        QCOMPARE(read_cell(QVariantList{1, 2}).kind, Kind::Text);
    }
};

QTEST_APPLESS_MAIN(TstTableCells)
#include "tst_table_cells.moc"
