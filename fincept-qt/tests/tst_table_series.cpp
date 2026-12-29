// TableSeries: the dated series of a result table.

#include "screens/data_sources/TableSeries.h"

#include <QtTest>

#include <cmath>

using namespace fincept::screens::datasources;
namespace an = fincept::services::analytics;
using fincept::services::datasources::ColumnType;
using fincept::services::datasources::DataTable;

namespace {

DataTable table(const QStringList& columns, const QVector<ColumnType>& types, const QVector<QJsonArray>& rows) {
    DataTable t;
    t.columns = columns;
    t.types = types;
    t.rows = rows;
    return t;
}

QVector<int> all(const DataTable& t) {
    QVector<int> out;
    for (int r = 0; r < t.row_count(); ++r)
        out.append(r);
    return out;
}

} // namespace

class TstTableSeries : public QObject {
    Q_OBJECT
  private slots:
    void one_column_keeps_its_calendar_days() {
        const DataTable t = table({"date", "rate %"}, {ColumnType::Date, ColumnType::Number},
                                  {{"2024-03-01", 4.5}, {"2024-01-01", 4.0}, {"2024-02-01", 4.25}});
        const auto f = table_series::find(t, all(t));
        QCOMPARE(f.series.size(), 1);
        const an::ContextSeries& s = f.series.first();
        QCOMPARE(s.name, QStringLiteral("rate %"));
        QCOMPARE(s.kind, an::SeriesKind::Percent);
        QCOMPARE(s.points.size(), 3);
        // The first of January, whatever the time zone of this machine.
        QCOMPARE(an::series_date(s.points.at(0).x()), QDate(2024, 1, 1));
        QCOMPARE(s.points.at(0).y(), 4.0);
        QCOMPARE(an::series_date(s.points.at(2).x()), QDate(2024, 3, 1));
    }

    void countries_become_series() {
        const DataTable t =
            table({"country", "year", "value"}, {ColumnType::String, ColumnType::Integer, ColumnType::Number},
                  {{"India", 2022, 6.7}, {"Brazil", 2022, 9.3}, {"India", 2023, 5.4}, {"Brazil", 2023, 4.6}});
        const auto f = table_series::find(t, all(t));
        QCOMPARE(f.series.size(), 2);
        QCOMPARE(f.series.at(0).name, QStringLiteral("India"));
        QCOMPARE(f.series.at(1).points.at(1).y(), 4.6);
        // Only the rows asked for.
        const auto one = table_series::find(t, {0, 2});
        QCOMPARE(one.series.size(), 1);
    }

    void price_bars_give_close_and_volume() {
        const DataTable t = table({"date", "open", "high", "low", "close", "volume"},
                                  {ColumnType::Date, ColumnType::Number, ColumnType::Number, ColumnType::Number,
                                   ColumnType::Number, ColumnType::Integer},
                                  {{"2024-01-02", 10, 12, 9, 11, 1000}, {"2024-01-03", 11, 13, 10, 12, 1500}});
        const auto f = table_series::find(t, all(t));
        QCOMPARE(f.series.size(), 2);
        QCOMPARE(f.series.at(0).name, QStringLiteral("close"));
        QCOMPARE(f.series.at(1).name, QStringLiteral("volume"));
    }

    void hours_are_not_looked_at() {
        QVector<QJsonArray> rows;
        for (int h = 0; h < 48; ++h)
            rows.append(
                {QDateTime(QDate(2024, 1, 1).addDays(h / 24), QTime(h % 24, 0)).toString(Qt::ISODate), h * 1.0});
        const DataTable t = table({"time", "price"}, {ColumnType::DateTime, ColumnType::Number}, rows);
        const auto f = table_series::find(t, all(t));
        QVERIFY(f.series.isEmpty());
        QVERIFY(f.several_a_day);
    }

    void nothing_to_find() {
        const DataTable no_date =
            table({"name", "value"}, {ColumnType::String, ColumnType::Number}, {{"a", 1}, {"b", 2}});
        QVERIFY(table_series::find(no_date, all(no_date)).series.isEmpty());
        const DataTable one_row = table({"date", "value"}, {ColumnType::Date, ColumnType::Number}, {{"2024-01-01", 1}});
        QVERIFY(table_series::find(one_row, all(one_row)).series.isEmpty());
        QVERIFY(table_series::find(DataTable(), {}).series.isEmpty());
        // Two different figures for a date and no column that says why.
        const DataTable twice = table({"date", "value"}, {ColumnType::Date, ColumnType::Number},
                                      {{"2024-01-01", 1}, {"2024-01-01", 2}, {"2024-01-02", 3}});
        const auto f = table_series::find(twice, all(twice));
        QVERIFY(f.series.isEmpty());
        QVERIFY(f.ambiguous);
    }

    void a_long_list_is_cut_and_says_so() {
        QVector<QJsonArray> rows;
        for (int c = 0; c < 30; ++c)
            for (int y = 2020; y < 2023; ++y)
                rows.append({QStringLiteral("Country %1").arg(c), y, c + y});
        const DataTable t =
            table({"country", "year", "value"}, {ColumnType::String, ColumnType::Integer, ColumnType::Number}, rows);
        const auto f = table_series::find(t, all(t));
        QCOMPARE(f.series.size(), table_series::kMostSeries);
        QCOMPARE(f.left_out, 6);
    }
};

QTEST_APPLESS_MAIN(TstTableSeries)
#include "tst_table_series.moc"
