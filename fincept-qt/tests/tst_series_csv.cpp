// tst_series_csv.cpp
//
// The user's CSV files as series for the Quant Lab (services/ai_quant_lab/SeriesCsv.h): files as
// brokers and spreadsheets write them, and a message that names the line for those that cannot be
// read.

#include "services/ai_quant_lab/SeriesCsv.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTest>

#include <cmath>
#include <functional>

using namespace fincept::services::quant;

namespace {

QDate day(int y, int m, int d) {
    return QDate(y, m, d);
}

/// `rows` rows "date,value" from 2026-01-01 on.
QByteArray daily(int rows, const QString& header, const std::function<QString(int)>& cells) {
    QString s = header + QLatin1Char('\n');
    for (int i = 0; i < rows; ++i)
        s += QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate) + QLatin1Char(',') + cells(i) + QLatin1Char('\n');
    return s.toUtf8();
}

} // namespace

class TstSeriesCsv : public QObject {
    Q_OBJECT

  private slots:
    void a_plain_file() {
        const CsvSeries f = parse_series_csv("Date,Close,Volume\n2026-01-05,101.5,1000\n2026-01-06,102,\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.dates, QVector<QDate>({day(2026, 1, 5), day(2026, 1, 6)}));
        QCOMPARE(f.names(), QStringList({"Close", "Volume"}));
        QCOMPARE(f.columns[0].values, QVector<double>({101.5, 102.0}));
        QVERIFY(std::isnan(f.columns[1].values[1]));
        QCOMPARE(f.find("close"), 0);
        QVERIFY(f.notes.isEmpty());
    }

    void newest_first_quotes_and_thousands() {
        // As a broker writes it: byte order mark, everything quoted, newest first, a rupee sign.
        const CsvSeries f = parse_series_csv("\xEF\xBB\xBF\"Date\",\"Close\"\r\n\"06-Jan-2026\",\"₹1,23,456.75\"\r\n"
                                             "\"05-Jan-2026\",\"1,022.50\"\r\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.dates, QVector<QDate>({day(2026, 1, 5), day(2026, 1, 6)}));
        QCOMPARE(f.columns[0].values, QVector<double>({1022.5, 123456.75}));
    }

    void decimal_comma() {
        const CsvSeries f = parse_series_csv("Datum;Kurs;Stück\n05.01.2026;1.234,50;1.000\n06.01.2026;998,75;2.500\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.dates.first(), day(2026, 1, 5));
        QCOMPARE(f.columns[0].values, QVector<double>({1234.5, 998.75}));
        QCOMPARE(f.columns[1].values, QVector<double>({1000.0, 2500.0})); // points are thousands in this file
        // The same separator with decimal points.
        QCOMPARE(parse_series_csv("d;v\n2026-01-05;1,234.50\n2026-01-06;0.75\n").columns[0].values,
                 QVector<double>({1234.5, 0.75}));
    }

    void numbers_in_every_dress() {
        const CsvSeries f = parse_series_csv("Date\tA\tB\n2026-01-05\t(12.5)\t-0.80%\n2026-01-06\t$ 1 000\t1.25 %\n"
                                             "2026-01-07\t−3e2\tN/A\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.columns[0].values, QVector<double>({-12.5, 1000.0, -300.0}));
        QVERIFY(f.columns[1].percent && !f.columns[0].percent);
        QCOMPARE(f.columns[1].values[1], 1.25);
        QVERIFY(std::isnan(f.columns[1].values[2]));
    }

    void excel_and_a_second_header() {
        const CsvSeries a = parse_series_csv("sep=;\nDate;Close\n2026-01-05;10,5\n");
        QVERIFY2(a.ok(), qPrintable(a.error));
        QCOMPARE(a.columns[0].values.first(), 10.5);
        // yfinance writes three header lines.
        const CsvSeries b =
            parse_series_csv("Price,Close,Volume\nTicker,XYZ,XYZ\nDate,,\n2026-01-05,10,7\n2026-01-06,11,8\n");
        QVERIFY2(b.ok(), qPrintable(b.error));
        QCOMPARE(b.rows, 2);
        QCOMPARE(b.dates.first(), day(2026, 1, 5));
        QCOMPARE(b.columns[0].values, QVector<double>({10.0, 11.0}));
    }

    void without_names_or_dates() {
        const CsvSeries f = parse_series_csv("1.5\n2.5\n-3\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QVERIFY(f.dates.isEmpty());
        QCOMPARE(f.names(), QStringList({"Column 1"}));
        QCOMPARE(f.columns[0].values, QVector<double>({1.5, 2.5, -3.0}));
    }

    void day_or_month_first_data() {
        QTest::addColumn<QByteArray>("rows");
        QTest::addColumn<QDate>("first");
        QTest::newRow("a day above 12") << QByteArray("03/01/2026,1\n13/01/2026,2\n") << day(2026, 1, 3);
        QTest::newRow("month first") << QByteArray("01/03/2026,1\n01/13/2026,2\n") << day(2026, 1, 3);
        QTest::newRow("only one way is in order")
            << QByteArray("01/02/2026,1\n02/02/2026,2\n03/02/2026,3\n01/03/2026,4\n") << day(2026, 2, 1);
        QTest::newRow("two-digit year") << QByteArray("28-12-25,1\n29-12-25,2\n") << day(2025, 12, 28);
        QTest::newRow("with a time") << QByteArray("2026-01-05T16:00:00+05:30,1\n2026-01-06 16:00,2\n")
                                     << day(2026, 1, 5);
        QTest::newRow("in words") << QByteArray("\"Jan 5, 2026\",1\n\"January 6, 2026\",2\n") << day(2026, 1, 5);
        QTest::newRow("no separators") << QByteArray("20260105,1\n20260106,2\n") << day(2026, 1, 5);
    }
    void day_or_month_first() {
        QFETCH(QByteArray, rows);
        QFETCH(QDate, first);
        const CsvSeries f = parse_series_csv("Date,V\n" + rows);
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.dates.value(0), first);
    }

    void seconds_since_1970() {
        const CsvSeries f = parse_series_csv("timestamp,close\n1767571200,5\n1767657600,6\n");
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.dates, QVector<QDate>({day(2026, 1, 5), day(2026, 1, 6)}));
        QCOMPARE(parse_series_csv("time,close\n1767571200000,5\n").dates.value(0), day(2026, 1, 5));
        // Large numbers without such a name are numbers.
        QVERIFY(parse_series_csv("volume,close\n1767571200,5\n1767657600,6\n").dates.isEmpty());
    }

    void what_the_file_leaves_open_is_asked() {
        const CsvSeries f = parse_series_csv("Date,V\n01/02/2026,1\n02/02/2026,2\n");
        QVERIFY(!f.ok());
        QVERIFY2(f.error.contains("01/02/2026") && f.error.contains("2026-03-04"), qPrintable(f.error));
        const CsvSeries mixed = parse_series_csv("Date,V\n25/01/2026,1\n01/26/2026,2\n");
        QVERIFY2(mixed.error.contains("line 2") && mixed.error.contains("line 3"), qPrintable(mixed.error));
    }

    void bad_files_data() {
        QTest::addColumn<QByteArray>("raw");
        QTest::addColumn<QString>("says");
        QTest::newRow("empty") << QByteArray("") << "empty";
        QTest::newRow("blank") << QByteArray(" \n\n") << "empty";
        QTest::newRow("a workbook") << QByteArray("PK\x03\x04 rest", 9) << "Excel";
        QTest::newRow("an old workbook") << QByteArray("\xD0\xCF\x11\xE0 rest") << "Excel";
        QTest::newRow("a picture") << QByteArray("\x89PNG\r\n\x1a\n\0\0\0", 11) << "not a text file";
        QTest::newRow("only names") << QByteArray("Date,Close\n") << "no rows";
        QTest::newRow("only words") << QByteArray("Name,City\nAnna,Rome\nBen,Oslo\n") << "holds numbers";
    }
    void bad_files() {
        QFETCH(QByteArray, raw);
        QFETCH(QString, says);
        const CsvSeries f = parse_series_csv(raw);
        QVERIFY(!f.ok() && f.columns.isEmpty());
        QVERIFY2(f.error.contains(says), qPrintable(f.error));
    }

    void a_bad_cell_names_its_line() {
        const CsvSeries f = parse_series_csv("Date,Close,Note\n2026-01-05,10,a\n2026-01-06,abc,b\n2026-01-07,12,c\n");
        QVERIFY(f.ok());
        QCOMPARE(f.names(), QStringList({"Close"})); // words are no series
        QVERIFY2(f.columns[0].error.contains("Line 3") && f.columns[0].error.contains("abc"),
                 qPrintable(f.columns[0].error));
        QCOMPARE(pick_series(f, {"Close"}, CsvValues::Prices, 1).error, f.columns[0].error);
    }

    void totals_and_several_rows_a_day() {
        QByteArray raw = daily(12, "Date,V", [](int i) { return QString::number(i + 1); });
        raw += "Total,78\n2026-01-12,99\n";
        const CsvSeries f = parse_series_csv(raw);
        QVERIFY2(f.ok(), qPrintable(f.error));
        QCOMPARE(f.rows, 12);
        QCOMPARE(f.columns[0].values.last(), 99.0); // the last row of 12 January
        QCOMPARE(f.notes.size(), 2);
        QVERIFY2(f.notes[0].contains("line 14") && f.notes[0].contains("Total"), qPrintable(f.notes[0]));
        // Newest first: the last row of a day is the first in the file.
        QCOMPARE(
            parse_series_csv("Date,V\n2026-01-06 16:00,3\n2026-01-06 09:30,2\n2026-01-05 16:00,1\n").columns[0].values,
            QVector<double>({1.0, 3.0}));
    }

    void the_likely_column_and_kind() {
        const auto file = [](const char* header, const char* row) {
            return parse_series_csv(QByteArray(header) + "\n" + row + "\n");
        };
        CsvSeries f = file("Date,Open,High,Low,Close,Adj Close,Volume", "2026-01-05,1,2,1,2,2,100");
        QCOMPARE(f.columns[default_column(f)].name, QStringLiteral("Adj Close"));
        f = file("Date,Volume,NAV", "2026-01-05,100,12");
        QCOMPARE(f.columns[default_column(f)].name, QStringLiteral("NAV"));
        f = file("Date,Volume,Fund A", "2026-01-05,100,12");
        QCOMPARE(f.columns[default_column(f)].name, QStringLiteral("Fund A"));
        QCOMPARE(default_column({}), -1);

        const auto kind = [](std::initializer_list<double> v, bool percent = false) {
            return guess_values({QStringLiteral("x"), QVector<double>(v), percent, {}});
        };
        QCOMPARE(kind({100, 101, 99}), CsvValues::Prices);
        QCOMPARE(kind({0.01, -0.02, 0.005}), CsvValues::Returns);
        QCOMPARE(kind({1.2, -0.7, 0.4}), CsvValues::ReturnsPercent);
        QCOMPARE(kind({0.5, 0.6}, true), CsvValues::ReturnsPercent);
        QCOMPARE(kind({}), CsvValues::Prices);
    }

    void prices() {
        const CsvSeries f = parse_series_csv(daily(40, "Date,A,B", [](int i) {
            return QStringLiteral("%1,%2").arg(100 + i).arg(i == 5 ? QString() : QString::number(50 - i));
        }));
        const CsvPick p = pick_series(f, {"A", "B"}, CsvValues::Prices, 30);
        QVERIFY2(p.error.isEmpty(), qPrintable(p.error));
        QCOMPARE(p.names, QStringList({"A", "B"}));
        QCOMPARE(p.dates.size(), 39); // the gap in B is a gap for both
        QCOMPARE(p.close[0].size(), 39);
        QCOMPARE(p.close[0][5], 106.0);
        QCOMPARE(p.notes.size(), 1);
        QVERIFY(p.volume.isEmpty() && p.high.isEmpty());

        QVERIFY(pick_series(f, {"A"}, CsvValues::Prices, 41).error.contains("40"));
        const CsvPick none = pick_series(f, {"C"}, CsvValues::Prices, 30);
        QVERIFY2(none.error.contains("C") && none.error.contains("A, B"), qPrintable(none.error));
        QVERIFY(!pick_series(f, {}, CsvValues::Prices, 30).error.isEmpty());
        QCOMPARE(pick_series(f, {"A", "a"}, CsvValues::Prices, 30).names, QStringList({"A"}));
    }

    void returns_become_an_index() {
        const CsvSeries f = parse_series_csv("Date,R\n2026-01-05,1%\n2026-01-06,-2%\n2026-01-07,3%\n");
        const CsvPick p = pick_series(f, {"R"}, CsvValues::ReturnsPercent, 3);
        QVERIFY2(p.error.isEmpty(), qPrintable(p.error));
        QCOMPARE(p.close[0].size(), 4);
        QCOMPARE(p.dates.first(), day(2026, 1, 2)); // the Friday before the first return
        // The same returns come out again.
        for (int i = 0; i < 3; ++i)
            QVERIFY(std::abs(p.close[0][i + 1] / p.close[0][i] - 1 - f.columns[0].values[i] / 100) < 1e-12);
    }

    void the_wrong_kind_is_noticed() {
        const CsvSeries f = parse_series_csv("Date,R\n2026-01-05,1.2\n2026-01-06,-0.7\n2026-01-07,0.9\n");
        QVERIFY(pick_series(f, {"R"}, CsvValues::Prices, 1).error.contains("2026-01-06"));
        QVERIFY2(pick_series(f, {"R"}, CsvValues::Returns, 1).error.contains("percentages"),
                 qPrintable(pick_series(f, {"R"}, CsvValues::Returns, 1).error));
        QVERIFY(pick_series(f, {"R"}, CsvValues::ReturnsPercent, 1).error.isEmpty());
        const CsvSeries gone = parse_series_csv("Date,R\n2026-01-05,1\n2026-01-06,-100\n2026-01-07,2\n");
        QVERIFY(pick_series(gone, {"R"}, CsvValues::ReturnsPercent, 1).error.contains("100%"));
    }

    void open_high_low_follow_an_adjusted_close() {
        const CsvSeries f =
            parse_series_csv("Date,Open,High,Low,Close,Adj Close,Volume\n2026-01-05,98,104,96,100,50,10\n"
                             "2026-01-06,101,103,99,102,102,20\n");
        const CsvPick raw = pick_series(f, {"Close"}, CsvValues::Prices, 2);
        QCOMPARE(raw.high, QVector<double>({104.0, 103.0}));
        QCOMPARE(raw.volume, QVector<double>({10.0, 20.0}));
        const CsvPick adjusted = pick_series(f, {"Adj Close"}, CsvValues::Prices, 2);
        QCOMPARE(adjusted.high, QVector<double>({52.0, 103.0}));
        QCOMPARE(adjusted.open.first(), 49.0);
        // The opening prices are not the range of the opening price.
        QVERIFY(pick_series(f, {"Open"}, CsvValues::Prices, 2).high.isEmpty());
    }

    void a_large_file() {
        const QByteArray raw = daily(20000, "Date,A,B,C", [](int i) { return QStringLiteral("%1,2,3").arg(i + 1); });
        QElapsedTimer t;
        t.start();
        const CsvSeries f = parse_series_csv(raw);
        QVERIFY(f.ok());
        QCOMPARE(f.rows, 20000);
        QVERIFY2(t.elapsed() < 5000, qPrintable(QString::number(t.elapsed())));
        QVERIFY(!parse_series_csv(QByteArray(kSeriesCsvMaxBytes + 1, '1')).ok());
    }
};

QTEST_APPLESS_MAIN(TstSeriesCsv)
#include "tst_series_csv.moc"
