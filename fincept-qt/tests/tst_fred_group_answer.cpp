// tst_fred_group_answer — FRED Analytics groups as one table
// (src/screens/economics/panels/FredGroupAnswer.h): a column per series with its unit, the series the cards
// describe, and no common axis for dollars and an index.

#include "screens/economics/panels/FredGroupAnswer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

namespace fg = fincept::screens::fred_groups;

namespace {

/// JSON with single quotes (moc does not read raw string literals).
QJsonObject tst_fga_json(const char* text) {
    QByteArray json(text);
    json.replace('\'', '"');
    return QJsonDocument::fromJson(json).object();
}

} // namespace

class TstFredGroupAnswer : public QObject {
    Q_OBJECT
  private slots:
    void one_unit_for_all_needs_no_unit_in_the_name() {
        const fg::Answer a = fg::shape(
            QStringLiteral("yield_curve"),
            tst_fga_json(
                "{'yield_curve': {"
                "'2y': {'units': 'Percent', 'frequency': 'Daily', 'seasonal_adjustment': 'Not Seasonally Adjusted',"
                " 'observations': [{'date': '2026-12-23', 'value': 4.82}, {'date': '2026-12-24', 'value': 4.85}]},"
                "'10y': {'units': 'Percent', 'frequency': 'Daily', 'seasonal_adjustment': 'Not Seasonally Adjusted',"
                " 'observations': [{'date': '2026-12-24', 'value': 5.04}, {'date': '2026-12-25', 'value': null}]}},"
                "'spreads': {'10y_2y_spread': {'units': 'Percent',"
                " 'observations': [{'date': '2026-12-24', 'value': 0.19}]}},"
                "'timestamp': '2026-12-28T00:00:00'}"));
        QVERIFY(!a.mixed_units);
        QCOMPARE(a.value_column, QStringLiteral("10 years"));
        QCOMPARE(a.order, (QStringList{QStringLiteral("date"), QStringLiteral("10 years"), QStringLiteral("2 years"),
                                       QStringLiteral("10 years minus 2 years")}));
        QCOMPARE(a.chart_columns, (QStringList{QStringLiteral("2 years"), QStringLiteral("10 years")}));
        QCOMPARE(a.units, QStringLiteral("Percent"));
        QCOMPARE(a.frequency, QStringLiteral("Daily"));
        QCOMPARE(a.percent, 1);
        // Oldest first, a date without a figure is not a row.
        QCOMPARE(a.rows.size(), 2);
        QCOMPARE(a.rows[0].toObject(), (QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-12-23")},
                                                    {QStringLiteral("2 years"), 4.82}}));
        QCOMPARE(a.rows[1].toObject(), (QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-12-24")},
                                                    {QStringLiteral("2 years"), 4.85},
                                                    {QStringLiteral("10 years"), 5.04},
                                                    {QStringLiteral("10 years minus 2 years"), 0.19}}));
    }

    void dollars_and_indices_carry_their_units() {
        const fg::Answer a = fg::shape(
            QStringLiteral("pce"),
            tst_fga_json(
                "{'pce': {"
                "'pce': {'units': 'Billions of Dollars', 'observations': [{'date': '2026-11-01', 'value': 22632.8}]},"
                "'pce_price_index': {'units': 'Index 2017=100', 'frequency': 'Monthly',"
                " 'observations': [{'date': '2026-11-01', 'value': 132.847}]},"
                "'core_pce_price_index': {'units': 'Index 2017=100',"
                " 'observations': [{'date': '2026-11-01', 'value': 131.71}]}}}"));
        QVERIFY(a.mixed_units);
        QCOMPARE(a.value_column, QStringLiteral("PCE price index (Index 2017=100)"));
        QCOMPARE(a.chart_columns, (QStringList{QStringLiteral("PCE price index (Index 2017=100)"),
                                               QStringLiteral("Core PCE price index (Index 2017=100)")}));
        QVERIFY(a.order.contains(QStringLiteral("Consumer spending (Billions of Dollars)")));
        QCOMPARE(a.units, QStringLiteral("Index 2017=100"));
        QVERIFY(a.missing.isEmpty());
    }

    void a_series_that_failed_is_named() {
        const fg::Answer a =
            fg::shape(QStringLiteral("sentiment"),
                      tst_fga_json("{'sentiment': {'umich_sentiment': {'error': 'FRED answered HTTP 500'},"
                                   "'oecd_consumer_confidence': {'units': 'Percentage balance',"
                                   " 'observations': [{'date': '2026-11-01', 'value': 55.41}]}}}"));
        QCOMPARE(a.missing, QStringList{QStringLiteral("University of Michigan sentiment")});
        QVERIFY(a.value_column.isEmpty()); // no other series takes the headline's place
        QCOMPARE(a.rows.size(), 1);
        QVERIFY(!a.mixed_units);
    }

    void series_and_groups_the_list_does_not_know() {
        const char* body = "{'%': {'NEW': {'title': 'A new series', 'units': 'Percent',"
                           " 'observations': [{'date': '2026-11-01', 'value': 1.5}]}}}";
        const fg::Answer added = fg::shape(QStringLiteral("stress"), tst_fga_json(body));
        QCOMPARE(added.order, (QStringList{QStringLiteral("date"), QStringLiteral("A new series")}));
        QVERIFY(added.value_column.isEmpty());
        const fg::Answer other = fg::shape(QStringLiteral("unknown"), tst_fga_json(body));
        QCOMPARE(other.rows.size(), 1);
        QCOMPARE(other.percent, -1);
        QVERIFY(fg::shape(QStringLiteral("pce"), {}).rows.isEmpty());
        QCOMPARE(fg::shape(QStringLiteral("pce"), {}).order, QStringList{QStringLiteral("date")});
    }
};

QTEST_GUILESS_MAIN(TstFredGroupAnswer)
#include "tst_fred_group_answer.moc"
