// The way from an economics answer to the series the IN CONTEXT page analyses
// (src/screens/economics/panels/EconSeriesContext.h): the real econ_table::analyse() on small tables.

#include "screens/economics/panels/EconSeriesContext.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

namespace et = fincept::screens::econ_table;
using namespace fincept::services::analytics;

namespace {

QJsonObject table(const QJsonArray& rows, const QJsonObject& meta, const QString& title = QStringLiteral("Title")) {
    return {{QStringLiteral("rows"), rows}, {QStringLiteral("title"), title}, {QStringLiteral("order"), QJsonArray()},
            {QStringLiteral("keep"), false}, {QStringLiteral("meta"), meta}};
}

QJsonArray monthly(int n, const QString& column = QStringLiteral("value")) {
    QJsonArray rows;
    for (int i = 0; i < n; ++i)
        rows.append(QJsonObject{{QStringLiteral("date"), QDate(2020, 1, 1).addMonths(i).toString(Qt::ISODate)}, {column, 100.0 + i}});
    return rows;
}

const QDate kToday(2026, 12, 28);

} // namespace

class TstEconSeriesContext : public QObject {
    Q_OBJECT
  private slots:
    void one_series_with_its_description() {
        const auto s = et::context_series(et::analyse(
            table(monthly(24), {{QStringLiteral("units"), QStringLiteral("Index 2015=100")},
                                {QStringLiteral("seasonal_adj"), QStringLiteral("Seasonally adjusted")}}),
            kToday));
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].name, QStringLiteral("Title")); // "value" is no name
        QCOMPARE(s[0].id, QStringLiteral("value"));
        QCOMPARE(s[0].unit, QStringLiteral("Index 2015=100"));
        QCOMPARE(s[0].kind, SeriesKind::Level);
        QCOMPARE(s[0].adjustment, SeasonAdjustment::Adjusted);
        QCOMPARE(s[0].points.size(), 24);
        QCOMPARE(series_date(s[0].points.first().x()), QDate(2020, 1, 1));
        QVERIFY(std::isnan(s[0].projected_from));
    }

    void units_decide_the_kind() {
        const auto kind = [](const QJsonObject& meta) {
            return et::context_series(et::analyse(table(monthly(12), meta), kToday)).first().kind;
        };
        QCOMPARE(kind({{QStringLiteral("percent"), 1}}), SeriesKind::Percent);
        QCOMPARE(kind({{QStringLiteral("units"), QStringLiteral("Percent")}}), SeriesKind::Percent);
        QCOMPARE(kind({{QStringLiteral("units"), QStringLiteral("bp")}}), SeriesKind::BasisPoints);
        QCOMPARE(kind({{QStringLiteral("percent"), 2}}), SeriesKind::Points);
        QCOMPARE(kind({{QStringLiteral("percent"), 0}, {QStringLiteral("units"), QStringLiteral("Billions of dollars")}}),
                 SeriesKind::Level);
    }

    void projections_start_after_the_cutoff() {
        const auto s = et::context_series(
            et::analyse(table(monthly(24), {{QStringLiteral("stats_cutoff"), QStringLiteral("2021-06-30")}}), kToday));
        QCOMPARE(series_date(s[0].projected_from), QDate(2021, 7, 1));
        const SeriesContext c = series_context(s[0], series_ms(kToday));
        QCOMPARE(c.observations, 18);
        QCOMPARE(c.ahead.size(), 6);
        QCOMPARE(c.latest, 117.0);
    }

    void several_columns_are_several_series() {
        QJsonArray rows;
        for (int i = 0; i < 30; ++i)
            rows.append(QJsonObject{{QStringLiteral("date"), QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate)},
                                    {QStringLiteral("month_3"), 4.0 + i * 0.01},
                                    {QStringLiteral("year_10"), 4.5 - i * 0.01}});
        auto s = et::context_series(et::analyse(table(rows, {{QStringLiteral("units"), QStringLiteral("Percent")}}), kToday));
        QCOMPARE(s.size(), 2);
        QStringList names{s[0].name, s[1].name};
        names.sort();
        QCOMPARE(names, (QStringList{QStringLiteral("month_3"), QStringLiteral("year_10")}));
        QCOMPARE(s[0].kind, SeriesKind::Percent);
        // Columns of different units: only their names can tell.
        rows = QJsonArray();
        for (int i = 0; i < 30; ++i)
            rows.append(QJsonObject{{QStringLiteral("date"), QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate)},
                                    {QStringLiteral("rate_percent"), 4.0}, {QStringLiteral("volume"), 900.0 + i}});
        const QJsonObject mixed{{QStringLiteral("mixed_units"), true},
                                {QStringLiteral("chart_columns"), QJsonArray{QStringLiteral("rate_percent"), QStringLiteral("volume")}}};
        s = et::context_series(et::analyse(table(rows, mixed), kToday));
        QCOMPARE(s.size(), 2);
        for (const ContextSeries& one : std::as_const(s)) {
            QVERIFY(one.unit.isEmpty());
            QCOMPARE(one.kind, one.id == QLatin1String("volume") ? SeriesKind::Level : SeriesKind::Percent);
        }
    }

    void a_cross_section_is_no_series() {
        QJsonArray rows;
        for (const char* country : {"Brazil", "India", "Mexico"})
            rows.append(QJsonObject{{QStringLiteral("country"), QString::fromLatin1(country)}, {QStringLiteral("value"), 3.0}});
        QVERIFY(et::context_series(et::analyse(table(rows, {}), kToday)).isEmpty());
        QVERIFY(et::context_series(et::Analysis()).isEmpty());
    }

    void the_panel_names_the_column() {
        const auto s = et::context_series(
            et::analyse(table(monthly(12, QStringLiteral("net_long")), {{QStringLiteral("value_column"), QStringLiteral("net_long")},
                                                                       {QStringLiteral("value_label"), QStringLiteral("Net long, contracts")}}),
                        kToday));
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].name, QStringLiteral("Net long, contracts"));
    }
};

QTEST_APPLESS_MAIN(TstEconSeriesContext)
#include "tst_econ_series_context.moc"
