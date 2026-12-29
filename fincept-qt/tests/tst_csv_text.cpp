// tst_csv_text — src/screens/excel/CsvText.{h,cpp}: reading a .csv into fields and writing it back.
// A record nobody changed must come back with its exact bytes: quotes, encoding, line ends and all.
//
// Pure Qt Core.

#include "screens/excel/CsvText.h"

#include <QtTest/QtTest>

using namespace fincept::screens;

namespace {

using Rows = QVector<QVector<QString>>;

Rows rows_of(const CsvFile& f) {
    Rows out;
    for (const CsvRecord& r : f.records)
        out.append(r.fields);
    return out;
}

/// The grid pads every row to the widest one and forgets blank rows at the end.
Rows as_grid(const CsvFile& f) {
    Rows rows = rows_of(f);
    qsizetype width = 0;
    for (const auto& r : rows)
        width = std::max(width, r.size());
    for (auto& r : rows)
        r.resize(width);
    while (!rows.isEmpty() && std::all_of(rows.last().cbegin(), rows.last().cend(), [](const QString& v) { return v.isEmpty(); }))
        rows.removeLast();
    return rows;
}

QByteArray saved(const CsvFile& f, const Rows& rows, bool same_columns = true) {
    QByteArray out;
    const CsvFile now = csv_with_rows(f, rows, same_columns);
    if (!encode_csv(f.encoding, csv_text(now), &out))
        return "cannot be encoded";
    return out;
}

} // namespace

class TstCsvText : public QObject {
    Q_OBJECT

  private slots:
    void an_unchanged_file_comes_back_byte_for_byte_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<int>("records");
        QTest::newRow("plain") << QByteArray("a,b\r\n1,2\r\n") << 2;
        QTest::newRow("no final line end") << QByteArray("a,b\n1,2") << 2;
        QTest::newRow("quotes nobody needed") << QByteArray("\"a\",\"b\"\n\"1\",2\n") << 2;
        QTest::newRow("semicolons") << QByteArray("a;b;c\n1,5;2;\n") << 2;
        QTest::newRow("tabs") << QByteArray("a\tb\n1\t2\n") << 2;
        QTest::newRow("line break in a field") << QByteArray("a,b\r\n\"two\r\nlines\",x\r\n") << 2;
        QTest::newRow("mixed line ends") << QByteArray("a,b\r\n1,2\n3,4\r5,6\r\n") << 4;
        QTest::newRow("rows of different length") << QByteArray("title\na,b,c\n1,2\n\n3,,,\n") << 5;
        QTest::newRow("blank lines at the end") << QByteArray("a,b\n1,2\n\n\n") << 4;
        QTest::newRow("byte-order mark") << QByteArray("\xEF\xBB\xBF" "a,\xE2\x82\xB9\n") << 1;
        QTest::newRow("utf-16") << QByteArray("\xFF\xFE" "a\0,\0b\0\n\0", 10) << 1;
        QTest::newRow("8-bit letters") << QByteArray("caf\xE9,\x80 5\n") << 1;
        QTest::newRow("a stray quote") << QByteArray("size,\"5 inch\n1,2\n") << 2;
        QTest::newRow("a quote inside") << QByteArray("5\" pipe,x\n\"a \"\"b\"\" c\",y\n") << 2;
        QTest::newRow("empty") << QByteArray() << 0;
        QTest::newRow("one line end") << QByteArray("\n") << 1;
    }
    void an_unchanged_file_comes_back_byte_for_byte() {
        QFETCH(QByteArray, bytes);
        const CsvFile f = read_csv(bytes, 1000);
        QTEST(static_cast<int>(f.records.size()), "records");
        QCOMPARE(saved(f, as_grid(f)), bytes);
    }

    void fields() {
        QCOMPARE(rows_of(read_csv("a,\"b,\"\"c\"\"\"\n\"x\ny\",\n", 10)),
                 Rows({{QStringLiteral("a"), QStringLiteral("b,\"c\"")}, {QStringLiteral("x\ny"), QString()}}));
        QCOMPARE(rows_of(read_csv("5\" pipe,\"open\n1,2\n", 10)),
                 Rows({{QStringLiteral("5\" pipe"), QStringLiteral("\"open")}, {QStringLiteral("1"), QStringLiteral("2")}}));
        // The heading alone would suggest a comma.
        QCOMPARE(read_csv("Report, all desks\na;b;c\n1;2;3\n", 10).separator, QChar(u';'));
        QCOMPARE(read_csv("caf\xE9\n", 10).records[0].fields[0], QString::fromUtf8("caf\u00E9"));
    }

    void only_the_changed_record_is_written_anew() {
        const CsvFile f = read_csv("\"id\";name;note\r\n1;\"Ann\";\r\n2;\"Bob\";x\r\n", 10);
        Rows rows = as_grid(f);
        rows[1][1] = QStringLiteral("Ann; \"A\"");
        QCOMPARE(saved(f, rows), QByteArray("\"id\";name;note\r\n1;\"Ann; \"\"A\"\"\";\r\n2;\"Bob\";x\r\n"));
    }

    void inserted_and_deleted_rows_leave_the_others_alone() {
        const CsvFile f = read_csv("\"a\",b\n\"1\",2\n\"3\",4", 10);
        Rows rows = as_grid(f);
        rows.insert(1, {QStringLiteral("new"), QString()});
        QCOMPARE(saved(f, rows), QByteArray("\"a\",b\nnew,\n\"1\",2\n\"3\",4"));
        rows.append({QStringLiteral("last"), QStringLiteral("5")});
        QCOMPARE(saved(f, rows), QByteArray("\"a\",b\nnew,\n\"1\",2\n\"3\",4\nlast,5"));
        rows.remove(1, 2);
        QCOMPARE(saved(f, rows), QByteArray("\"a\",b\n\"3\",4\nlast,5"));
    }

    void a_deleted_column_leaves_no_empty_field() {
        const CsvFile f = read_csv("a,b,c\n1,2,3\n", 10);
        QCOMPARE(saved(f, {{QStringLiteral("a"), QStringLiteral("b")}, {QStringLiteral("1"), QStringLiteral("2")}}, false),
                 QByteArray("a,b\n1,2\n"));
    }

    void rows_that_were_not_loaded_follow() {
        const CsvFile f = read_csv("a\n1\n2\n\"3\"\n4", 3);
        QCOMPARE(f.records.size(), 3);
        QCOMPARE(f.rest, QStringLiteral("\"3\"\n4"));
        Rows rows = as_grid(f);
        rows[2][0] = QStringLiteral("two");
        rows.append({QStringLiteral("added")});
        QCOMPARE(saved(f, rows), QByteArray("a\n1\ntwo\nadded\n\"3\"\n4"));
    }

    void the_new_file_is_known_without_reading_it_again() {
        const CsvFile f = read_csv("\"a\",b\r\n\"1\",2\r\n3,4", 10);
        Rows rows = as_grid(f);
        rows[1][1] = QStringLiteral("x,y");
        rows.append({QStringLiteral("5"), QString()});
        const CsvFile now = csv_with_rows(f, rows, true);
        const CsvFile read = read_csv(csv_text(now).toUtf8(), 10);
        QCOMPARE(read.records.size(), now.records.size());
        for (qsizetype i = 0; i < read.records.size(); ++i) {
            QCOMPARE(now.records[i].fields, read.records[i].fields);
            QCOMPARE(now.records[i].raw, read.records[i].raw);
            QCOMPARE(now.records[i].line_end, read.records[i].line_end);
        }
        QCOMPARE(read.final_line_end, now.final_line_end);
        // Saving once more changes nothing.
        QCOMPARE(csv_text(csv_with_rows(now, rows, true)), csv_text(now));
    }

    void very_wide_files_are_cut_by_fields() {
        const CsvFile f = read_csv("a,b,c\n1,2,3\n4,5,6\n7,8,9\n", 100, 5);
        QCOMPARE(f.records.size(), 2);
        QCOMPARE(f.rest, QStringLiteral("4,5,6\n7,8,9\n"));
    }

    void characters_the_encoding_does_not_have() {
        const CsvFile f = read_csv("caf\xE9\n", 10);
        Rows rows = as_grid(f);
        rows[0][0] = QString::fromUtf8("\u4E2D\u6587 \U0001F4C8");
        QCOMPARE(saved(f, rows), QByteArray("cannot be encoded"));
        QByteArray utf8;
        QVERIFY(encode_csv(CsvFile::Encoding::Utf8, csv_text(csv_with_rows(f, rows, true)), &utf8));
        QCOMPARE(read_csv(utf8, 10).records[0].fields[0], rows[0][0]);
        QByteArray out;
        QVERIFY(encode_csv(CsvFile::Encoding::Windows1252, QString::fromUtf8("\u20AC \u2019 \u00FF"), &out));
        QCOMPARE(out, QByteArray("\x80 \x92 \xFF"));
        QVERIFY(!encode_csv(CsvFile::Encoding::Windows1252, QString::fromUtf8("\u20B9"), &out));
    }

    void a_new_file_is_rectangular() {
        CsvFile f;
        f.line_end = QStringLiteral("\n");
        QCOMPARE(saved(f, {{QStringLiteral("a"), QStringLiteral("b"), QString()}, {QStringLiteral("1")}, {}}),
                 QByteArray("a,b\n1,\n,\n"));
        QCOMPARE(saved(f, {}), QByteArray());
    }

    void fields_stay_text_in_the_grid() {
        QCOMPARE(csv_field_to_cell(QStringLiteral("=cmd()")), QStringLiteral("'=cmd()"));
        QCOMPARE(csv_field_to_cell(QStringLiteral("'quoted'")), QStringLiteral("''quoted'"));
        QCOMPARE(csv_field_to_cell(QStringLiteral("00123")), QStringLiteral("00123"));
    }

    void large_files_are_quick() {
        QByteArray bytes = "id,name,value\n";
        for (int i = 0; i < 200000; ++i)
            bytes += QByteArray::number(i) + ",\"name " + QByteArray::number(i) + "\",1.5\n";
        QElapsedTimer t;
        t.start();
        const CsvFile f = read_csv(bytes, 20000);
        QCOMPARE(f.records.size(), 20000);
        Rows rows = as_grid(f);
        rows.removeAt(1);
        QCOMPARE(saved(f, rows).size(), bytes.size() - f.records[1].raw.size() - 1);
        QVERIFY2(t.elapsed() < 5000, qPrintable(QString::number(t.elapsed())));
    }
};

QTEST_APPLESS_MAIN(TstCsvText)
#include "tst_csv_text.moc"
