// tst_result_tables.cpp
//
// Results of the quant modules as figures and tables for a CSV file or a report
// (services/ai_quant_lab/ResultTables.h).

#include "services/ai_quant_lab/ResultTables.h"

#include <QObject>
#include <QTest>

using namespace fincept::services::quant;

namespace {

ResultTables of(const char* json) {
    QJsonParseError e;
    const QJsonDocument d = QJsonDocument::fromJson(json, &e);
    if (e.error != QJsonParseError::NoError)
        QTest::qFail(qPrintable(e.errorString()), __FILE__, __LINE__);
    return result_tables(d.isArray() ? QJsonValue(d.array()) : QJsonValue(d.object()));
}

QStringList names(const ResultTables& r) {
    QStringList out;
    for (const ResultTable& t : r.tables)
        out << t.name;
    return out;
}

} // namespace

class TstResultTables : public QObject {
    Q_OBJECT

  private slots:
    void figures_keep_their_precision() {
        const auto r = of("{\"success\":true,\"sharpe\":1.2345678901234,\"risk\":{\"var\":-0.02,\"ok\":false},"
                          "\"model\":\"ARIMA\",\"p\":null,\"tiny\":1e-300}");
        QVERIFY(r.tables.isEmpty());
        const QVector<QPair<QString, QString>> want{
            {"model", "ARIMA"}, {"p", ""}, {"risk.ok", "false"}, {"risk.var", "-0.02"}, {"sharpe", "1.2345678901234"},
            {"tiny", "1e-300"}};
        QCOMPARE(r.figures, want);
    }

    void lists_side_by_side() {
        const auto r =
            of("{\"holdout\":{\"predicted\":[3,4],\"actual\":[1,2],\"dates\":[\"a\",\"b\"],\"loss\":[9,8,7]}}");
        QCOMPARE(names(r), QStringList({"holdout", "holdout.loss"}));
        QCOMPARE(r.tables[0].columns, QStringList({"dates", "actual", "predicted"}));
        QCOMPARE(r.tables[0].rows, QVector<QStringList>({{"a", "1", "3"}, {"b", "2", "4"}}));
        QCOMPARE(r.tables[1].columns, QStringList({"loss"}));
        QCOMPARE(r.tables[1].rows.size(), 3);
    }

    void rows_of_records() {
        const auto r =
            of("{\"curve\":[{\"value\":1,\"date\":\"d1\"},{\"date\":\"d2\",\"value\":2,\"extra\":{\"x\":5}}]}");
        QCOMPARE(names(r), QStringList({"curve"}));
        QCOMPARE(r.tables[0].columns, QStringList({"date", "value", "extra.x"}));
        QCOMPARE(r.tables[0].rows, QVector<QStringList>({{"d1", "1", ""}, {"d2", "2", "5"}}));
    }

    void records_under_a_name() {
        const auto r = of("{\"results\":{\"ridge\":{\"trained\":true,\"metrics\":{\"mse\":0.1}},"
                          "\"svr\":{\"trained\":false,\"error\":\"no\"}}}");
        QCOMPARE(r.tables.size(), 1);
        QCOMPARE(r.tables[0].columns, QStringList({"name", "metrics.mse", "trained", "error"}));
        QCOMPARE(r.tables[0].rows, QVector<QStringList>({{"ridge", "0.1", "true", ""}, {"svr", "", "false", "no"}}));
        // Two groups of figures that share nothing are no table.
        QCOMPARE(of("{\"a\":{\"x\":1},\"b\":{\"y\":2}}").figures.size(), 2);
        QVERIFY(of("{\"m\":{\"a\":{\"x\":1},\"b\":{\"y\":2}}}").tables.isEmpty());
    }

    void a_matrix_and_odd_values() {
        const auto r = of("{\"corr\":[[1,0.5],[0.5]],\"mixed\":[1,[2],{\"a\":3}],\"none\":[]}");
        QCOMPARE(names(r), QStringList({"corr", "mixed"}));
        QCOMPARE(r.tables[0].rows, QVector<QStringList>({{"1", "0.5"}, {"0.5", ""}}));
        QCOMPARE(r.tables[1].rows, QVector<QStringList>({{"1"}, {"[2]"}, {"{\"a\":3}"}}));
    }

    void other_answers() {
        QCOMPARE(of("[1,2]").tables[0].name, QStringLiteral("result"));
        QCOMPARE(result_tables(QJsonValue(4.5)).figures.first().second, QStringLiteral("4.5"));
        QVERIFY(result_tables(QJsonValue()).figures.isEmpty());
        QVERIFY(of("{}").figures.isEmpty() && of("{}").tables.isEmpty());
        QVERIFY(of("[]").tables.isEmpty());
    }

    void one_sheet() {
        const auto rows = result_sheet({{"analysis", "ARIMA"}}, of("{\"aic\":5,\"path\":[1,2]}"));
        const QVector<QStringList> want{
            {"analysis", "ARIMA"}, {}, {"figure", "value"}, {"aic", "5"}, {}, {"path"}, {"path"}, {"1"}, {"2"}};
        QCOMPARE(rows, want);
    }
};

QTEST_APPLESS_MAIN(TstResultTables)
#include "tst_result_tables.moc"
