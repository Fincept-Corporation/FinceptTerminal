// EconComparable: which rows of an economics result are countries (or columns) that can be put side by side.
// The rows are written as the panels hand them to the results view: IMF, ILO, OWID, WTO, ADB, Eurostat.

#include "screens/economics/panels/EconComparable.h"

#include <QtTest>

using namespace fincept::screens;
using namespace fincept::screens::econ_table;
using fincept::services::analytics::PeerSeries;
using fincept::services::analytics::series_date;
using fincept::services::analytics::series_ms;
using fincept::services::analytics::SeriesKind;

namespace {

QString country_of_code(const QString& code) {
    static const QHash<QString, QString> kNames = {
        {"USA", "United States"}, {"DEU", "Germany"},      {"JPN", "Japan"},  {"IND", "India"},
        {"FRA", "France"},        {"US", "United States"}, {"DE", "Germany"}, {"FR", "France"}};
    return kNames.value(code);
}

Comparable read(const QJsonArray& rows, const QJsonObject& meta, const QString& title = {},
                const QStringList& order = {}, const QJsonObject& history = {}) {
    QJsonObject table{{"rows", rows}, {"title", title}, {"order", QJsonArray::fromStringList(order)}, {"meta", meta}};
    if (!history.isEmpty())
        table.insert("history", history);
    return comparable(table, analyse(table, QDate(2026, 12, 28)), country_of_code);
}

const PeerSeries* named(const Comparable& c, const QString& name) {
    for (const PeerSeries& s : c.series) {
        if (s.name == name)
            return &s;
    }
    return nullptr;
}

} // namespace

class TstEconComparable : public QObject {
    Q_OBJECT
  private slots:
    void imf_a_column_per_year() {
        QJsonArray rows;
        for (const char* code : {"USA", "DEU", "JPN", "IND", "WEOWORLD", "AFQ"}) {
            QJsonObject row{{"country", code}};
            for (int y = 2023; y <= 2026; ++y)
                row.insert(y >= 2026 ? QStringLiteral("%1 (proj.)").arg(y) : QString::number(y), y - 2020.5);
            if (QLatin1String(code) == QLatin1String("JPN"))
                row.insert("2025", QJsonValue());
            rows.append(row);
        }
        const QJsonObject meta{{"units", "%"}, {"stats_cutoff", "2025-12-31"}, {"percent", -1}};
        const Comparable c = read(rows, meta, "Real GDP Growth (%) — All Countries");
        QVERIFY(c.countries);
        QCOMPARE(c.series.size(), 6);
        QCOMPARE(c.kind, SeriesKind::Percent);
        QCOMPARE(series_date(c.projected_from), QDate(2026, 1, 1));
        const PeerSeries* germany = named(c, "Germany"); // the code in words
        QVERIFY(germany && !germany->group);
        QCOMPARE(germany->points.size(), 4);
        QCOMPARE(germany->points.last(), QPointF(series_ms(QDate(2026, 1, 1)), 5.5));
        QCOMPARE(named(c, "Japan")->points.size(), 3); // a gap stays a gap
        QVERIFY(named(c, "World") && named(c, "World")->group);
        QVERIFY(named(c, "AFQ") && named(c, "AFQ")->group); // no country's code, so a group, even unknown
        QCOMPARE(c.ids.value(1), QStringLiteral("DEU"));
    }

    void imf_with_its_history() {
        // The table shows ten years; the answer had them all.
        const QJsonObject answer{{"USA", QJsonObject{{"1980", -0.3}, {"1981", 2.5}, {"2025", 2.0}}},
                                 {"DEU", QJsonObject{{"1980", 1.3}, {"1981", QJsonValue()}, {"2025", 0.2}}},
                                 {"FRA", QJsonObject{{"1981", 1.1}}},
                                 {"EURO", QJsonObject{{"2025", 1.0}}}};
        const QJsonObject history = yearly_history(answer);
        QCOMPARE(history.value("from").toInt(), 1980);
        QCOMPARE(history.value("values").toObject().value("DEU").toArray().size(), 46);
        QVERIFY(history.value("values").toObject().value("DEU").toArray().at(1).isNull());
        QJsonArray rows;
        for (const char* code : {"USA", "DEU", "FRA", "EURO"})
            rows.append(QJsonObject{{"country", code}, {"2023", 1}, {"2024", 2}, {"2025", 3}});
        const Comparable c = read(rows, {{"units", "%"}}, {}, {}, history);
        QCOMPARE(c.series.size(), 4);
        QCOMPARE(named(c, "United States")->points.size(), 3);
        QCOMPARE(named(c, "United States")->points.first(), QPointF(series_ms(QDate(1980, 1, 1)), -0.3));
        QCOMPARE(named(c, "Germany")->points.size(), 2);
        QVERIFY(named(c, "Euro area")->group);
        QVERIFY(yearly_history({}).isEmpty());
        QVERIFY(yearly_history({{"USA", QJsonObject{{"note", 3}}}}).isEmpty());
    }

    void a_row_per_country_and_year() {
        // Our World in Data, "All": names, with groups among them, and years as numbers.
        QJsonArray rows;
        for (const char* name :
             {"Germany", "South Africa", "World", "High-income countries", "Asia (excl. China and India)", "Chad"})
            for (int y = 2000; y <= 2025; ++y)
                rows.append(QJsonObject{{"country", name}, {"year", y}, {"value", y - 1990}});
        Comparable c =
            read(rows, {{"units", "tonnes"}, {"value_column", "value"}}, "OWID: CO2", {"year", "value", "country"});
        QVERIFY(c.countries);
        QCOMPARE(c.series.size(), 6);
        QCOMPARE(c.kind, SeriesKind::Level);
        QCOMPARE(c.unit, QStringLiteral("tonnes"));
        QStringList members;
        for (const PeerSeries& s : c.series)
            if (!s.group)
                members << s.name;
        members.sort();
        QCOMPARE(members, (QStringList{"Chad", "Germany", "South Africa"}));
        QCOMPARE(named(c, "Chad")->points.size(), 26);

        // ILO: the value column carries the name of the indicator, dates are text.
        rows = {};
        for (const char* name : {"Canada", "United States of America", "United Kingdom"})
            for (int y = 2015; y <= 2025; ++y)
                rows.append(QJsonObject{{"date", QString::number(y)},
                                        {"country", name},
                                        {"Unemployment rate", 4 + y % 5},
                                        {"status", "Estimated"},
                                        {"source", "LFS"}});
        c = read(rows, {{"units", "Percent"}, {"value_column", "Unemployment rate"}, {"stats_cutoff", "2025-12-31"}});
        QCOMPARE(c.series.size(), 3);
        QCOMPARE(c.kind, SeriesKind::Percent);
        QCOMPARE(c.series.first().points.size(), 11);
    }

    void two_figures_for_one_year() {
        // Exports and imports of the same three economies: which of them should be compared?
        QJsonArray rows;
        for (const char* name : {"China", "Germany", "Japan"})
            for (const char* indicator : {"Exports", "Imports"})
                rows.append(QJsonObject{{"date", "2024"}, {"economy", name}, {"indicator", indicator}, {"value", 1}});
        QVERIFY(read(rows, {}).series.isEmpty());
        // The same by year columns.
        rows = {};
        for (const char* name : {"China", "Germany", "Japan", "Japan"})
            rows.append(QJsonObject{{"country", name}, {"2022", 1}, {"2023", 2}, {"2024", 3}});
        QVERIFY(read(rows, {}).series.isEmpty());
    }

    void units_that_differ() {
        QJsonArray rows; // each in its own currency
        for (const char* name : {"China", "Germany", "Japan"})
            for (int y = 2010; y <= 2025; ++y)
                rows.append(QJsonObject{{"date", QString::number(y)}, {"economy", name}, {"value", y}});
        QCOMPARE(read(rows, {{"mixed_units", false}}).series.size(), 3);
        QVERIFY(read(rows, {{"mixed_units", true}}).series.isEmpty());
    }

    void columns_of_one_table() {
        // Eurostat: prices by item, a column each; the total is no item.
        QJsonArray rows;
        for (int m = 0; m < 36; ++m) {
            const QString period = QDate(2023, 1, 1).addMonths(m).toString("yyyy-MM");
            rows.append(QJsonObject{
                {"period", period}, {"All-items HICP", 2.0}, {"Food", 3.0 + m}, {"Energy", -1.0}, {"Services", 4.0}});
        }
        const QStringList columns{"All-items HICP", "Food", "Energy", "Services"};
        const Comparable c = read(rows,
                                  {{"units", "Annual rate of change"},
                                   {"percent", 1},
                                   {"value_column", columns.first()},
                                   {"chart_columns", QJsonArray::fromStringList(columns)}},
                                  {}, QStringList{"period"} + columns);
        QVERIFY(!c.countries);
        QCOMPARE(c.series.size(), 4);
        QVERIFY(named(c, "All-items HICP")->group);
        QVERIFY(!named(c, "Food")->group);
        QCOMPARE(c.kind, SeriesKind::Percent);
        QCOMPARE(named(c, "Food")->points.size(), 36);
    }

    void nothing_to_compare() {
        QJsonArray one; // one country, as most answers are
        for (int y = 2000; y <= 2025; ++y)
            one.append(QJsonObject{{"date", QString::number(y)}, {"country", "Germany"}, {"value", y}});
        QVERIFY(read(one, {}).series.isEmpty());
        QVERIFY(read({}, {}).series.isEmpty());
        // Trade by partner in one year: no dates at all.
        QJsonArray partners;
        for (const char* name : {"China", "Germany", "Japan"})
            partners.append(QJsonObject{{"partner", name}, {"value", 5}});
        QVERIFY(read(partners, {}).series.isEmpty());
        // Groups alone.
        QJsonArray groups;
        for (const char* name : {"World", "Euro area", "G7"})
            for (int y = 2020; y <= 2025; ++y)
                groups.append(QJsonObject{{"year", y}, {"country", name}, {"value", 1}});
        QVERIFY(read(groups, {}).series.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstEconComparable)
#include "tst_econ_comparable.moc"
