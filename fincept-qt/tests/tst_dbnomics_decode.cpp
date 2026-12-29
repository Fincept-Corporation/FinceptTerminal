// tst_dbnomics_decode — DBnomics answers into the model types (src/services/dbnomics/DBnomicsDecode.cpp):
// gaps stay gaps, periods go by their first day, labels are found, and an outlook's projections are told
// from what was reported by the data's own date.

#include "services/dbnomics/DBnomicsDecode.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

namespace dbn = fincept::services::dbnomics;
using fincept::services::DbnDataPoint;
using fincept::services::DbnObservation;

namespace {

const QDate kTstDbnToday(2026, 12, 28);

/// JSON with single quotes (moc does not read raw string literals).
QJsonDocument tst_dbn_json(const char* text) {
    QByteArray json(text);
    json.replace('\'', '"');
    return QJsonDocument::fromJson(json);
}

/// A series of the years [from, to], or of the quarters of those years.
DbnDataPoint tst_dbn_years(int from, int to, const QString& dataset, const QString& indexed, bool quarters = false) {
    DbnDataPoint p;
    p.dataset_code = dataset;
    p.indexed_at = indexed;
    for (int y = from; y <= to; ++y) {
        for (int q = 1; q <= (quarters ? 4 : 1); ++q) {
            DbnObservation o;
            o.period = quarters ? QStringLiteral("%1-Q%2").arg(y).arg(q) : QString::number(y);
            o.start = QDate(y, 3 * q - 2, 1);
            o.value = 1.0;
            p.observations.append(o);
        }
    }
    return p;
}

} // namespace

class TstDbnomicsDecode : public QObject {
    Q_OBJECT
  private slots:
    void the_outlook_as_dbnomics_sends_it() {
        // December 2026: "WEO:latest" is answered with the edition of April 2025.
        const dbn::DbnObservationsResult r = dbn::decode_observations(
            tst_dbn_json("{'provider': {'name': 'International Monetary Fund'},"
                         "'dataset': {'dimensions_values_labels': {'unit': {'pcent_change': 'Percent change'}}},"
                         "'series': {'docs': [{'@frequency': 'annual', 'dataset_code': 'WEO:2025-04',"
                         "'dimensions': {'unit': 'pcent_change', 'weo-country': 'USA'},"
                         "'indexed_at': '2025-05-15T11:13:27.379Z', 'series_code': 'USA.NGDP_RPCH.pcent_change',"
                         "'series_name': 'United States – Gross domestic product, constant prices',"
                         "'period': ['2023', '2024', '2025', '2026', '2030'],"
                         "'period_start_day': ['2023-01-01', '2024-01-01', '2025-01-01', '2026-01-01', '2030-01-01'],"
                         "'value': [2.887, 'NA', 1.826, 1.744, 2.122]}]}}"),
            QStringLiteral("IMF/WEO:latest/USA.NGDP_RPCH.pcent_change"), QStringLiteral("USA.NGDP_RPCH.pcent_change"),
            kTstDbnToday);
        QVERIFY(r.ok);
        QCOMPARE(r.point.series_id, QStringLiteral("IMF/WEO:latest/USA.NGDP_RPCH.pcent_change"));
        QCOMPARE(r.point.dataset_code, QStringLiteral("WEO:2025-04"));
        QCOMPARE(r.point.unit, QStringLiteral("Percent change"));
        QCOMPARE(r.point.frequency, QStringLiteral("annual"));
        QCOMPARE(r.point.provider_name, QStringLiteral("International Monetary Fund"));
        QCOMPARE(r.point.observations.size(), 5);
        QVERIFY(!r.point.observations[1].valid); // "NA" is a gap, not 0
        QCOMPARE(r.point.projected_from, QDate(2025, 1, 1));
    }

    void an_answer_without_a_series() {
        const auto r = dbn::decode_observations(tst_dbn_json("{'series': {'docs': []}}"), QStringLiteral("A/B/C"),
                                                QStringLiteral("C"), kTstDbnToday);
        QVERIFY(!r.ok);
        QVERIFY(!r.error.isEmpty());
        QVERIFY(!dbn::decode_series(tst_dbn_json("{'message': 'Too many requests'}")).ok);
    }

    void periods_go_by_their_first_day() {
        const auto r = dbn::decode_observations(
            tst_dbn_json("{'series': {'docs': [{'period': ['2024-Q4', '2024-02', '2024-12'],"
                         "'period_start_day': ['2024-10-01', '2024-02-01', '2024-12-01'], 'value': [4, 2, 12]}]}}"),
            QStringLiteral("A/B/C"), QStringLiteral("C"), kTstDbnToday);
        QVERIFY(r.ok);
        QCOMPARE(r.point.series_name, QStringLiteral("C"));
        QCOMPARE(r.point.observations[0].value, 2.0);
        QCOMPARE(r.point.observations[1].value, 4.0);
        QCOMPARE(r.point.observations[2].value, 12.0);
        QVERIFY(!r.point.projected_from.isValid());
    }

    void projections_start_where_the_edition_ends() {
        const auto from = [](const DbnDataPoint& p) { return dbn::projected_from(p, kTstDbnToday); };
        // An old edition that was indexed again in October 2024.
        QCOMPARE(
            from(tst_dbn_years(1980, 2028, QStringLiteral("WEO:2023-04"), QStringLiteral("2024-10-31T02:17:18.509Z"))),
            QDate(2023, 1, 1));
        QCOMPARE(
            from(tst_dbn_years(1980, 2029, QStringLiteral("WEOAGG:2024-10"), QStringLiteral("2024-10-31T02:17:18Z"))),
            QDate(2024, 1, 1));
        // No edition in the code: the day the data were fetched.
        QCOMPARE(from(tst_dbn_years(1960, 2028, QStringLiteral("OVGD"), QStringLiteral("2026-11-18T01:14:25.884Z"))),
                 QDate(2026, 1, 1));
        QCOMPARE(from(tst_dbn_years(1960, 2027, QStringLiteral("DSD_EO@DF_EO"), QStringLiteral("2026-06-04T20:22:07Z"),
                                    true)),
                 QDate(2026, 4, 1));
        // Neither: today.
        QCOMPARE(from(tst_dbn_years(2020, 2028, QString(), QString())), QDate(2026, 1, 1));
        // Nothing ahead of the data's date: all of it was reported, the running year's figure too.
        QVERIFY(
            !from(tst_dbn_years(1960, 2023, QStringLiteral("WDI"), QStringLiteral("2024-06-29T07:30:16Z"))).isValid());
        QVERIFY(
            !from(tst_dbn_years(1960, 2026, QStringLiteral("X"), QStringLiteral("2026-11-18T00:00:00Z"))).isValid());
        QVERIFY(!from({}).isValid());
        // A month in the code that is none: ignored.
        QCOMPARE(from(tst_dbn_years(2020, 2028, QStringLiteral("X:2024-99"), QStringLiteral("2025-05-15T00:00:00Z"))),
                 QDate(2025, 1, 1));
    }

    void units_that_differ() {
        const auto with_unit = [](const char* unit) {
            DbnDataPoint p;
            p.unit = QLatin1String(unit);
            return p;
        };
        QCOMPARE(
            fincept::services::dbn_units({with_unit("Percent"), with_unit(" percent "), with_unit("USD  million")}),
            (QStringList{QStringLiteral("Percent"), QStringLiteral("USD million")}));
        QCOMPARE(fincept::services::dbn_units({with_unit(""), with_unit("")}).size(), 1);
        QCOMPARE(fincept::services::dbn_units({with_unit(""), with_unit("Percent")}).size(), 2);
        QVERIFY(fincept::services::dbn_units({}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstDbnomicsDecode)
#include "tst_dbnomics_decode.moc"
