// The way from a DBnomics series to the one the IN CONTEXT page analyses
// (src/screens/dbnomics/DbnSeriesContext.h).

#include "screens/dbnomics/DbnSeriesContext.h"

#include <QtTest>

using namespace fincept::services;
using namespace fincept::services::analytics;
namespace dbn = fincept::screens::dbn;

namespace {

DbnDataPoint yearly(const QString& id, int from, int to) {
    DbnDataPoint d;
    d.series_id = id;
    d.series_name = QStringLiteral("Brazil – Gross domestic product");
    for (int y = from; y <= to; ++y) {
        DbnObservation o;
        o.period = QString::number(y);
        o.value = y - from + 1;
        o.start = QDate(y, 1, 1);
        d.observations.append(o);
    }
    return d;
}

const QDate kToday(2026, 12, 28);

} // namespace

class TstDbnSeriesContext : public QObject {
    Q_OBJECT
  private slots:
    void takes_over_values_and_labels() {
        DbnDataPoint d = yearly(QStringLiteral("AMECO/ZUTN/BRA"), 2000, 2010);
        d.observations[3].valid = false; // not available
        d.observations[4].start = QDate();
        d.unit = QStringLiteral("Percentage of active population");
        d.seasonal = QStringLiteral("Seasonally adjusted data, not calendar adjusted data");
        const auto s = dbn::context_series({d}, kToday);
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].id, d.series_id);
        QCOMPARE(s[0].name, d.series_name);
        QCOMPARE(s[0].points.size(), 9);
        QCOMPARE(series_date(s[0].points.first().x()), QDate(2000, 1, 1));
        QCOMPARE(s[0].kind, SeriesKind::Percent);
        QCOMPARE(s[0].adjustment, SeasonAdjustment::Adjusted);
        QVERIFY(std::isnan(s[0].projected_from));
        QVERIFY(dbn::context_series({}, kToday).isEmpty());
    }

    void the_name_speaks_where_there_is_no_label() {
        DbnDataPoint d = yearly(QStringLiteral("BLS/ln/LNS14000000"), 2000, 2010);
        d.series_name = QStringLiteral("(Seas) Unemployment Rate");
        QCOMPARE(dbn::context_series({d}, kToday)[0].kind, SeriesKind::Percent);
        QCOMPARE(dbn::context_series({d}, kToday)[0].adjustment, SeasonAdjustment::Adjusted);
        d.series_name = QStringLiteral("(Unadj) Employment Level");
        QCOMPARE(dbn::context_series({d}, kToday)[0].kind, SeriesKind::Level);
        QCOMPARE(dbn::context_series({d}, kToday)[0].adjustment, SeasonAdjustment::NotAdjusted);
        d.series_name = QStringLiteral("Euro foreign exchange rate");
        QCOMPARE(dbn::context_series({d}, kToday)[0].kind, SeriesKind::Level);
        d.series_name.clear();
        QCOMPARE(dbn::context_series({d}, kToday)[0].name, d.series_id);
        d.unit = QStringLiteral("Basis points");
        QCOMPARE(dbn::context_series({d}, kToday)[0].kind, SeriesKind::BasisPoints);
    }

    void the_outlook_does_not_pass_for_history() {
        // The default example of the tab: growth up to 2031.
        const auto s = dbn::context_series({yearly(QStringLiteral("IMF/WEO:latest/BRA.NGDP_RPCH.pcent_change"), 1980, 2031)}, kToday);
        const SeriesContext c = series_context(s[0], series_ms(kToday));
        const int first = fincept::screens::econ_table::weo_first_projection_year(kToday);
        QCOMPARE(series_date(s[0].projected_from), QDate(first, 1, 1));
        QCOMPARE(series_date(c.latest_x), QDate(first - 1, 1, 1));
        QCOMPARE(c.ahead.size(), 2031 - first + 1);
        // An old edition projected from its own year on.
        QCOMPARE(dbn::first_projected_year(QStringLiteral("IMF/WEO:2019-04/BRA.NGDP_RPCH.pcent_change"), kToday), 2019);
        QCOMPARE(dbn::first_projected_year(QStringLiteral("IMF/WEOAGG:2024-10/001.NGDP_RPCH.pcent_change"), kToday), 2024);
        QCOMPARE(dbn::first_projected_year(QStringLiteral("IMF/WEO/BRA.NGDP"), kToday), first);
        QCOMPARE(dbn::first_projected_year(QStringLiteral("IMF/CPI/M.BR.PCPI_IX"), kToday), 0);
        QCOMPARE(dbn::first_projected_year(QStringLiteral("ECB/WEO:latest/X"), kToday), 0);
    }
};

QTEST_APPLESS_MAIN(TstDbnSeriesContext)
#include "tst_dbn_series_context.moc"
