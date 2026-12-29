// tst_econ_table_analysis — the pure half of the Economics results view
// (src/screens/economics/panels/EconTableAnalysis.cpp), which EconPanelBase runs on a worker thread:
// column order and the newest-first sort, the stat cards (which column, up to which date, whether the
// series has stopped), the chart lines, a column per series, a sort by any column, the
// CSV text, and the min / max thinning of chart lines to the pixel width (extremes never dropped).
// QtCore only.

#include "screens/economics/panels/EconTableAnalysis.h"

#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QTest>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace et = fincept::screens::econ_table;

namespace {

QJsonObject tst_eta_table(const QJsonArray& rows, const QJsonObject& meta = {}, bool keep = false) {
    return QJsonObject{{QStringLiteral("rows"), rows},
                       {QStringLiteral("title"), QStringLiteral("Test series")},
                       {QStringLiteral("order"), QJsonArray()},
                       {QStringLiteral("keep"), keep},
                       {QStringLiteral("meta"), meta}};
}

QJsonObject tst_eta_row(const QString& date, double value) {
    return QJsonObject{{QStringLiteral("date"), date}, {QStringLiteral("value"), value}};
}

} // namespace

class TstEconTableAnalysis : public QObject {
    Q_OBJECT
  private slots:
    void periods() {
        QCOMPARE(et::parse_period(QStringLiteral("2024-03")).date, QDate(2024, 3, 1));
        QCOMPARE(et::parse_period(QStringLiteral("2024-Q2")).date, QDate(2024, 4, 1));
        QCOMPARE(et::parse_period(QStringLiteral("2024M11")).date, QDate(2024, 11, 1));
        QCOMPARE(et::parse_period(QStringLiteral("02 Jan 1975")).date, QDate(1975, 1, 2));
        QCOMPARE(et::parse_period(QStringLiteral("2025年09月份")).date, QDate(2025, 9, 1));
        QVERIFY(!et::parse_period(QStringLiteral("8:30am")).date.isValid());
        QCOMPARE(et::period_text(QJsonValue(2024.0)), QStringLiteral("2024"));
        double v = 0;
        QVERIFY(et::to_number(QJsonValue(QStringLiteral("1,234.5")), &v));
        QCOMPARE(v, 1234.5);
        QVERIFY(et::to_number(QJsonValue(QStringLiteral("4.2%")), &v));
        QCOMPARE(v, 4.2);
    }

    void columns_sort_and_cards() {
        // Monthly series sent oldest-first and out of order: shown newest first, date then value.
        QJsonArray rows;
        rows << tst_eta_row(QStringLiteral("2024-02"), 3.0) << tst_eta_row(QStringLiteral("2024-01"), 2.0)
             << tst_eta_row(QStringLiteral("2024-04"), 5.0) << tst_eta_row(QStringLiteral("2024-03"), 4.0)
             << tst_eta_row(QStringLiteral("2023-04"), 1.0);
        const et::Analysis a = et::analyse(tst_eta_table(rows));
        QCOMPARE(a.columns, (QStringList{QStringLiteral("date"), QStringLiteral("value")}));
        QCOMPARE(a.sort_column, 0);
        QVERIFY(a.sort_descending);
        QCOMPARE(a.order.size(), 5);
        QCOMPARE(a.rows[a.order.first()].toObject().value(QStringLiteral("date")).toString(), QStringLiteral("2024-04"));
        QCOMPARE(a.rows[a.order.last()].toObject().value(QStringLiteral("date")).toString(), QStringLiteral("2023-04"));
        QVERIFY(a.stats.applicable);
        QCOMPARE(a.stats.column, QStringLiteral("value"));
        QCOMPARE(a.stats.latest, 5.0);
        QCOMPARE(a.stats.latest_label, QStringLiteral("2024-04"));
        QVERIFY(a.stats.has_prev);
        QCOMPARE(a.stats.prev, 4.0);
        QVERIFY(a.stats.has_yoy); // 2023-04 is one year before the latest month
        QCOMPARE(a.stats.yoy, 1.0);
        QCOMPARE(a.stats.min, 1.0);
        QCOMPARE(a.stats.max, 5.0);
        QCOMPARE(a.stats.avg, 3.0);
        QCOMPARE(a.stats.gran, et::Gran::Month);
        QCOMPARE(a.lines.size(), 1);
        QCOMPARE(a.lines.first().points.size(), 5);
        QVERIFY(std::is_sorted(a.lines.first().points.cbegin(), a.lines.first().points.cend(),
                               [](const QPointF& l, const QPointF& r) { return l.x() < r.x(); }));
        QVERIFY(a.approx_bytes > 0);
    }

    void interleaved_dates_have_no_cards() {
        // Two series interleaved by date: no LATEST / CHANGE over unrelated numbers, a line per series.
        QJsonArray rows;
        for (int m = 1; m <= 4; ++m) {
            const QString d = QStringLiteral("2024-%1").arg(m, 2, 10, QLatin1Char('0'));
            rows << QJsonObject{{QStringLiteral("date"), d}, {QStringLiteral("series"), QStringLiteral("A")},
                                {QStringLiteral("value"), double(m)}}
                 << QJsonObject{{QStringLiteral("date"), d}, {QStringLiteral("series"), QStringLiteral("B")},
                                {QStringLiteral("value"), double(10 * m)}};
        }
        const et::Analysis a = et::analyse(tst_eta_table(rows));
        QVERIFY(!a.stats.applicable);
        QCOMPARE(a.lines.size(), 2);
    }

    void projections_stay_out_of_the_cards() {
        QJsonArray rows;
        rows << tst_eta_row(QStringLiteral("2023"), 1.0) << tst_eta_row(QStringLiteral("2024"), 2.0)
             << tst_eta_row(QStringLiteral("2025"), 3.0) << tst_eta_row(QStringLiteral("2026"), 9.0);
        const QJsonObject meta{{QStringLiteral("stats_cutoff"), QStringLiteral("2024-12-31")}};
        const et::Analysis a = et::analyse(tst_eta_table(rows, meta));
        QVERIFY(a.stats.applicable);
        QCOMPARE(a.stats.latest, 2.0);
        QCOMPARE(a.stats.excluded, 2);
        QCOMPARE(a.stats.max, 2.0);
    }

    void what_is_published_ahead_is_not_the_latest() {
        // A policy rate decided until the next meeting is dated weeks ahead. One day of slack: it is
        // already tomorrow at some central banks.
        QJsonArray rows;
        rows << tst_eta_row(QStringLiteral("2026-12-27"), 13.5) << tst_eta_row(QStringLiteral("2026-12-28"), 13.75)
             << tst_eta_row(QStringLiteral("2026-12-29"), 13.75) << tst_eta_row(QStringLiteral("2026-12-30"), 14.0)
             << tst_eta_row(QStringLiteral("2027-01-27"), 14.0);
        const et::Analysis a = et::analyse(tst_eta_table(rows), QDate(2026, 12, 28));
        QVERIFY(a.stats.applicable);
        QCOMPARE(a.stats.latest_label, QStringLiteral("2026-12-29"));
        QCOMPARE(a.stats.latest, 13.75);
        QCOMPARE(a.stats.latest_date, QDate(2026, 12, 29));
        QCOMPARE(a.stats.ahead, 2);
        QCOMPARE(a.stats.excluded, 0);
        QCOMPARE(a.stats.max, 13.75);
        QVERIFY(!a.stats.stopped);
        QCOMPARE(a.lines.first().points.size(), 5); // the chart still shows them
        // Nothing but the future: no cards.
        const et::Analysis none = et::analyse(tst_eta_table(rows), QDate(2025, 1, 1));
        QVERIFY(!none.stats.applicable);
        QCOMPARE(none.stats.ahead, 5);
    }

    void a_series_that_stopped() {
        const QDate today(2026, 12, 28);
        // Monthly inflation whose data set was replaced at the turn of the year.
        QVERIFY(et::looks_stopped(QDate(2025, 12, 1), et::Gran::Month, 31, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 11, 1), et::Gran::Month, 31, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 7, 1), et::Gran::Month, 31, today));
        QVERIFY(et::looks_stopped(QDate(2026, 6, 1), et::Gran::Month, 31, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 12, 23), et::Gran::Day, 1, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 11, 13), et::Gran::Day, 1, today));
        QVERIFY(et::looks_stopped(QDate(2026, 11, 12), et::Gran::Day, 1, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 11, 3), et::Gran::Week, 7, today));
        QVERIFY(et::looks_stopped(QDate(2026, 10, 1), et::Gran::Week, 7, today));
        QVERIFY(!et::looks_stopped(QDate(2026, 1, 1), et::Gran::Quarter, 91, QDate(2026, 12, 27)));
        QVERIFY(et::looks_stopped(QDate(2026, 1, 1), et::Gran::Quarter, 91, today));
        QVERIFY(!et::looks_stopped(QDate(2025, 7, 1), et::Gran::Half, 182, today));
        QVERIFY(et::looks_stopped(QDate(2025, 1, 1), et::Gran::Half, 182, today));
        QVERIFY(!et::looks_stopped(QDate(2023, 1, 1), et::Gran::Year, 365, today));
        QVERIFY(et::looks_stopped(QDate(2022, 1, 1), et::Gran::Year, 365, today));
        // A survey held every three years is not late after three.
        QVERIFY(!et::looks_stopped(QDate(2022, 1, 1), et::Gran::Year, 1096, today));
        QVERIFY(et::looks_stopped(QDate(2016, 1, 1), et::Gran::Year, 1096, today));
        // Nothing to judge by.
        QVERIFY(!et::looks_stopped(QDate(1990, 1, 1), et::Gran::Unknown, 0, today));
        QVERIFY(!et::looks_stopped(QDate(), et::Gran::Month, 31, today));

        QJsonArray rows;
        for (int m = 1; m <= 12; ++m)
            rows << tst_eta_row(QStringLiteral("2025-%1").arg(m, 2, 10, QLatin1Char('0')), 2.0 + m / 10.0);
        QVERIFY(et::analyse(tst_eta_table(rows), today).stats.stopped);
        QVERIFY(!et::analyse(tst_eta_table(rows), QDate(2026, 3, 1)).stats.stopped);
        // The user asked for data up to the end of 2025: that it ends there says nothing.
        const QJsonObject bounded{{QStringLiteral("requested_to"), QStringLiteral("2025-12-31")}};
        QVERIFY(!et::analyse(tst_eta_table(rows, bounded), today).stats.stopped);
        const QJsonObject later{{QStringLiteral("requested_to"), QStringLiteral("2026-10-31")}};
        QVERIFY(et::analyse(tst_eta_table(rows, later), today).stats.stopped);
    }

    void a_date_that_names_a_period() {
        const QDate today(2026, 12, 28);
        const auto latest = [&today](const QStringList& dates, const QString& frequency = {}) {
            QJsonArray rows;
            for (const QString& d : dates)
                rows << tst_eta_row(d, 1.0);
            const QJsonObject meta{{QStringLiteral("frequency"), frequency}};
            return et::analyse(tst_eta_table(rows, meta), today).stats.latest_label;
        };
        QCOMPARE(latest({QStringLiteral("2024-01-01"), QStringLiteral("2025-01-01")}), QStringLiteral("2025"));
        QCOMPARE(latest({QStringLiteral("2026-10-01"), QStringLiteral("2026-11-01")}), QStringLiteral("2026-11"));
        QCOMPARE(latest({QStringLiteral("2026-10-31"), QStringLiteral("2026-11-30")}), QStringLiteral("2026-11"));
        QCOMPARE(latest({QStringLiteral("2026-06-30"), QStringLiteral("2026-09-30")}), QStringLiteral("2026-Q3"));
        QCOMPARE(latest({QStringLiteral("2026-01-01"), QStringLiteral("2026-07-01")}), QStringLiteral("2026-H2"));
        // One observation: only the source can say what it stands for.
        QCOMPARE(latest({QStringLiteral("2025-01-01")}), QStringLiteral("2025-01-01"));
        QCOMPARE(latest({QStringLiteral("2025-01-01")}, QStringLiteral("Annual")), QStringLiteral("2025"));
        // Meeting days, daily data and periods that already say what they are stay as they come.
        QCOMPARE(latest({QStringLiteral("2026-10-29"), QStringLiteral("2026-12-10")}), QStringLiteral("2026-12-10"));
        QCOMPARE(latest({QStringLiteral("2026-12-22"), QStringLiteral("2026-12-23")}), QStringLiteral("2026-12-23"));
        QCOMPARE(latest({QStringLiteral("2026-10"), QStringLiteral("2026-11")}), QStringLiteral("2026-11"));
        QCOMPARE(latest({QStringLiteral("2025-07-01"), QStringLiteral("2026-07-01")}), QStringLiteral("2026-07-01"));
    }

    void world_economic_outlook_projections() {
        // January: the October edition is the newest, and last year is still a projection in it.
        QCOMPARE(et::weo_first_projection_year(QDate(2027, 1, 5)), 2026);
        QCOMPARE(et::weo_first_projection_year(QDate(2027, 4, 30)), 2026);
        QCOMPARE(et::weo_first_projection_year(QDate(2027, 5, 1)), 2027);
        QCOMPARE(et::weo_first_projection_year(QDate(2026, 12, 28)), 2026);
    }

    void the_panel_chooses_the_column() {
        // "bank_bill" sorts before "cash_rate": without the panel's choice the cards took it.
        QJsonArray rows;
        for (int m = 1; m <= 6; ++m)
            rows << QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-%1").arg(m, 2, 10, QLatin1Char('0'))},
                                {QStringLiteral("bank_bill"), 5.0 + m},
                                {QStringLiteral("cash_rate"), 4.0}};
        QCOMPARE(et::analyse(tst_eta_table(rows)).stats.column, QStringLiteral("bank_bill"));
        QJsonObject meta{{QStringLiteral("value_column"), QStringLiteral("cash_rate")},
                         {QStringLiteral("value_label"), QStringLiteral("Cash rate target")}};
        et::Analysis a = et::analyse(tst_eta_table(rows, meta));
        QCOMPARE(a.stats.column, QStringLiteral("cash_rate"));
        QCOMPARE(a.stats.latest, 4.0);
        QCOMPARE(a.meta.value_label, QStringLiteral("Cash rate target"));
        QCOMPARE(a.lines.size(), 1);
        QCOMPARE(a.lines.first().name, QStringLiteral("cash_rate"));
        // Columns of the same kind can be drawn with it; a column on another scale stays in the table.
        QJsonArray wide;
        QJsonArray all;
        for (const auto& rv : std::as_const(rows)) {
            QJsonObject o = rv.toObject();
            o.insert(QStringLiteral("turnover"), 1.0e6);
            wide << o;
            for (int k = 0; k < 9; ++k)
                o.insert(QStringLiteral("other_%1").arg(k), 1.0 * k);
            all << o;
        }
        meta.insert(QStringLiteral("chart_columns"),
                    QJsonArray{QStringLiteral("cash_rate"), QStringLiteral("bank_bill")});
        a = et::analyse(tst_eta_table(wide, meta));
        QCOMPARE(a.stats.column, QStringLiteral("cash_rate"));
        QCOMPARE(a.lines.size(), 2);
        QCOMPARE(a.lines.first().name, QStringLiteral("cash_rate"));
        QCOMPARE(a.lines.last().name, QStringLiteral("bank_bill"));
        QCOMPARE(et::analyse(tst_eta_table(all, meta)).lines.size(), 2);
        // Only one of them in the answer, or more than the chart can tell apart: the summarised column alone.
        meta.insert(QStringLiteral("chart_columns"), QJsonArray{QStringLiteral("cash_rate"), QStringLiteral("gone")});
        a = et::analyse(tst_eta_table(wide, meta));
        QCOMPARE(a.lines.size(), 1);
        QCOMPARE(a.lines.first().name, QStringLiteral("cash_rate"));
        QJsonArray too_many{QStringLiteral("cash_rate")};
        for (int k = 0; k < 9; ++k)
            too_many << QStringLiteral("other_%1").arg(k);
        meta.insert(QStringLiteral("chart_columns"), too_many);
        QCOMPARE(et::analyse(tst_eta_table(all, meta)).lines.size(), 1);
        // A column the answer does not have: the usual choice.
        meta.insert(QStringLiteral("value_column"), QStringLiteral("gone"));
        QCOMPARE(et::analyse(tst_eta_table(rows, meta)).stats.column, QStringLiteral("bank_bill"));
    }

    void a_column_per_series() {
        const auto row = [](const QString& date, const QString& name, const QJsonValue& value) {
            return QJsonObject{
                {QStringLiteral("date"), date}, {QStringLiteral("name"), name}, {QStringLiteral("value"), value}};
        };
        QJsonArray rows;
        rows << row(QStringLiteral("2026-10"), QStringLiteral("Index"), 104.5)
             << row(QStringLiteral("2026-10"), QStringLiteral("Change"), -1.5)
             << row(QStringLiteral("2026-11"), QStringLiteral("Index"), 105.0)
             << row(QStringLiteral("2026-11"), QStringLiteral("Change"), QJsonValue())
             << row(QString(), QStringLiteral("Index"), 1.0) << row(QStringLiteral("2026-12"), QString(), 1.0);
        const auto wide = [&rows](QStringList* names = nullptr) {
            return et::pivot(rows, QStringLiteral("date"), QStringLiteral("name"), QStringLiteral("value"), names);
        };
        QStringList names;
        const QJsonArray out = wide(&names);
        QCOMPARE(names, (QStringList{QStringLiteral("Index"), QStringLiteral("Change")}));
        QCOMPARE(out.size(), 2);
        QCOMPARE(out[0].toObject(), (QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-10")},
                                                 {QStringLiteral("Index"), 104.5},
                                                 {QStringLiteral("Change"), -1.5}}));
        QCOMPARE(out[1].toObject(),
                 (QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-11")}, {QStringLiteral("Index"), 105.0}}));
        // Two values of one series for one date: nothing is dropped silently.
        rows << row(QStringLiteral("2026-11"), QStringLiteral("Index"), 99.0);
        QVERIFY(wide().isEmpty());
        QVERIFY(et::pivot({}, QStringLiteral("date"), QStringLiteral("name"), QStringLiteral("value")).isEmpty());
    }

    void a_column_per_series_named_in_words() {
        const auto row = [](const QString& date, const QString& key, const QString& name, double value) {
            return QJsonObject{{QStringLiteral("date"), date},
                               {QStringLiteral("series"), key},
                               {QStringLiteral("name"), name},
                               {QStringLiteral("value"), value}};
        };
        const auto columns = [](const QJsonArray& rows) {
            return et::columns_per_series(rows, QStringLiteral("date"), QStringLiteral("series"),
                                          QStringLiteral("name"), QStringLiteral("value"));
        };
        QJsonArray rows;
        rows << row(QStringLiteral("2026-Q1"), QStringLiteral("Q.US.C"), QStringLiteral("Credit"), 250.0)
             << row(QStringLiteral("2026-Q1"), QStringLiteral("Q.US.P"), QStringLiteral("Private  credit"), 142.0)
             << row(QStringLiteral("2026-Q2"), QStringLiteral("Q.US.C"), QStringLiteral("Credit"), 251.6)
             << row(QStringLiteral("2026-Q2"), QStringLiteral("Q.US.H"), QStringLiteral("Credit"), 68.0)
             << row(QStringLiteral("2026-Q2"), QStringLiteral("Q.US.N"), QString(), 74.0);
        const et::Columns wide = columns(rows);
        QCOMPARE(wide.keys.size(), 4);
        // Two series share a name, one has none.
        QCOMPARE(wide.names.value(QStringLiteral("Q.US.C")), QStringLiteral("Credit (Q.US.C)"));
        QCOMPARE(wide.names.value(QStringLiteral("Q.US.H")), QStringLiteral("Credit (Q.US.H)"));
        QCOMPARE(wide.names.value(QStringLiteral("Q.US.P")), QStringLiteral("Private credit"));
        QCOMPARE(wide.names.value(QStringLiteral("Q.US.N")), QStringLiteral("Q.US.N"));
        QCOMPARE(wide.rows.size(), 2);
        QCOMPARE(wide.rows[1].toObject().value(QStringLiteral("Credit (Q.US.C)")).toDouble(), 251.6);
        QVERIFY(!wide.rows[1].toObject().contains(QStringLiteral("Private credit"))); // no figure, no value
        // By the last part of the key, whole parts only, in the order asked for.
        QCOMPARE(wide.pick({QStringLiteral("P"), QStringLiteral("C"), QStringLiteral("S.C"), QStringLiteral("X")}),
                 (QStringList{QStringLiteral("Private credit"), QStringLiteral("Credit (Q.US.C)")}));
        // Two values of one series for one date: the rows stay as they came.
        rows << row(QStringLiteral("2026-Q2"), QStringLiteral("Q.US.C"), QStringLiteral("Credit"), 1.0);
        QVERIFY(columns(rows).rows.isEmpty());
        QVERIFY(columns({}).keys.isEmpty());
    }

    void the_last_day_of_a_period() {
        QCOMPARE(et::period_end(QStringLiteral("2024")), QDate(2024, 12, 31));
        QCOMPARE(et::period_end(QStringLiteral("2024-02")), QDate(2024, 2, 29));
        QCOMPARE(et::period_end(QStringLiteral("2024-Q2")), QDate(2024, 6, 30));
        QCOMPARE(et::period_end(QStringLiteral("2024-05-17")), QDate(2024, 5, 17));
        QVERIFY(!et::period_end(QString()).isValid());
        QVERIFY(!et::period_end(QStringLiteral("latest")).isValid());
    }

    void a_missing_period_is_not_the_one_before() {
        const auto stats = [](const QStringList& dates, const QString& frequency = {}) {
            QJsonArray rows;
            for (int i = 0; i < dates.size(); ++i)
                rows << tst_eta_row(dates[i], 1.0 + i);
            return et::analyse(tst_eta_table(rows, {{QStringLiteral("frequency"), frequency}}), QDate(2026, 12, 28))
                .stats;
        };
        // US consumer prices have no figure for October 2025.
        const et::Stats gap = stats({QStringLiteral("2025-07"), QStringLiteral("2025-08"), QStringLiteral("2025-09"),
                                     QStringLiteral("2025-11")});
        QCOMPARE(gap.gran, et::Gran::Month);
        QVERIFY(gap.has_prev);
        QCOMPARE(gap.prev_label, QStringLiteral("2025-09"));
        QVERIFY(!gap.prev_adjacent);
        QVERIFY(stats({QStringLiteral("2025-11"), QStringLiteral("2025-12"), QStringLiteral("2026-01")}).prev_adjacent);
        QVERIFY(
            !stats({QStringLiteral("2025-Q3"), QStringLiteral("2025-Q4"), QStringLiteral("2026-Q2")}).prev_adjacent);
        QVERIFY(stats({QStringLiteral("2025-Q3"), QStringLiteral("2025-Q4"), QStringLiteral("2026-Q1")}).prev_adjacent);
        QVERIFY(!stats({QStringLiteral("2021"), QStringLiteral("2022"), QStringLiteral("2024")}).prev_adjacent);
        // Holidays (the Chinese new year closes the markets for more than a week) are not missing days.
        const QString daily = QStringLiteral("Daily");
        QVERIFY(stats({QStringLiteral("2026-02-12"), QStringLiteral("2026-02-13"), QStringLiteral("2026-02-24")}, daily)
                    .prev_adjacent);
        QVERIFY(
            !stats({QStringLiteral("2026-02-12"), QStringLiteral("2026-02-13"), QStringLiteral("2026-03-13")}, daily)
                 .prev_adjacent);
        QVERIFY(stats({QStringLiteral("2026-12-04"), QStringLiteral("2026-12-11"), QStringLiteral("2026-12-18")})
                    .prev_adjacent);
        // Decisions come when they come: the one before is the one before.
        const et::Stats decisions =
            stats({QStringLiteral("2026-09-03"), QStringLiteral("2026-11-05"), QStringLiteral("2026-12-17")},
                  QStringLiteral("Policy decisions"));
        QCOMPARE(decisions.gran, et::Gran::Unknown);
        QVERIFY(decisions.prev_adjacent);
    }

    void rates_and_indices_change_by_points() {
        QJsonArray rows;
        rows << tst_eta_row(QStringLiteral("2026-10"), 0.7) << tst_eta_row(QStringLiteral("2026-11"), 0.8);
        const auto stats = [&rows](const QJsonObject& meta) { return et::analyse(tst_eta_table(rows, meta)).stats; };
        const et::Stats rate = stats({{QStringLiteral("units"), QStringLiteral("Percent")}});
        QVERIFY(rate.pct);
        QVERIFY(!rate.points);
        const et::Stats survey =
            stats({{QStringLiteral("percent"), 2}, {QStringLiteral("units"), QStringLiteral("Index")}});
        QVERIFY(survey.points);
        QVERIFY(!survey.pct);
        const et::Stats level = stats({{QStringLiteral("units"), QStringLiteral("Billions of Dollars")}});
        QVERIFY(!level.points);
        QVERIFY(!level.pct);
    }

    void different_units_share_no_axis() {
        QJsonArray rows;
        for (int m = 1; m <= 3; ++m)
            rows << QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-0%1").arg(m)},
                                {QStringLiteral("Index"), 100.0 + m},
                                {QStringLiteral("Dollars"), 2.0e4 + m},
                                {QStringLiteral("Euros"), 1.0e4 + m}};
        QCOMPARE(et::analyse(tst_eta_table(rows)).lines.size(), 3);
        QJsonObject meta{{QStringLiteral("mixed_units"), true}};
        QVERIFY(et::analyse(tst_eta_table(rows, meta)).lines.size() <= 1);
        meta.insert(QStringLiteral("value_column"), QStringLiteral("Dollars"));
        QCOMPARE(et::analyse(tst_eta_table(rows, meta)).lines.size(), 1);
        // Columns named by the panel belong together.
        meta.insert(QStringLiteral("chart_columns"), QJsonArray{QStringLiteral("Dollars"), QStringLiteral("Euros")});
        QCOMPARE(et::analyse(tst_eta_table(rows, meta)).lines.size(), 2);

        // The same with a row per series.
        QJsonArray long_rows;
        for (int m = 1; m <= 3; ++m)
            for (const QString& name : {QStringLiteral("Exports"), QStringLiteral("Share of GDP")})
                long_rows << QJsonObject{{QStringLiteral("date"), QStringLiteral("2026-0%1").arg(m)},
                                         {QStringLiteral("indicator"), name},
                                         {QStringLiteral("value"), 1.0 * m}};
        QCOMPARE(et::analyse(tst_eta_table(long_rows)).lines.size(), 2);
        QVERIFY(et::analyse(tst_eta_table(long_rows, {{QStringLiteral("mixed_units"), true}})).lines.isEmpty());
    }

    void keep_row_order_and_bare_values() {
        QJsonArray rows;
        rows << QJsonValue(3.0) << QJsonValue(QStringLiteral("x"));
        const et::Analysis a = et::analyse(tst_eta_table(rows, {}, true));
        QCOMPARE(a.columns, QStringList{QStringLiteral("value")});
        QCOMPARE(a.rows.size(), 2);
        QCOMPARE(a.sort_column, -1);
        QCOMPARE(a.order, (QVector<int>{0, 1}));
    }

    void sort_any_column_blanks_last() {
        QJsonArray rows;
        rows << QJsonObject{{QStringLiteral("k"), 3.0}} << QJsonObject{{QStringLiteral("k"), QString()}}
             << QJsonObject{{QStringLiteral("k"), QStringLiteral("10")}} << QJsonObject{}
             << QJsonObject{{QStringLiteral("k"), -1.0}};
        const QVector<int> asc = et::sorted_order(rows, QStringLiteral("k"), true);
        QCOMPARE(asc.mid(0, 3), (QVector<int>{4, 0, 2}));
        const QVector<int> desc = et::sorted_order(rows, QStringLiteral("k"), false);
        QCOMPARE(desc.mid(0, 3), (QVector<int>{2, 0, 4}));
        // blanks last in both directions, in their original order (stable)
        QCOMPARE(asc.mid(3), (QVector<int>{1, 3}));
        QCOMPARE(desc.mid(3), (QVector<int>{1, 3}));
    }

    void csv_text() {
        QJsonArray rows;
        rows << QJsonObject{{QStringLiteral("a"), QStringLiteral("x,y")}, {QStringLiteral("b"), 1.5}}
             << QJsonObject{{QStringLiteral("a"), QStringLiteral("say \"hi\"")}, {QStringLiteral("b"), 2.0}};
        const QString csv = et::rows_text(rows, {QStringLiteral("a"), QStringLiteral("b")}, {1, 0}, true);
        QCOMPARE(csv, QStringLiteral("a,b\n\"say \"\"hi\"\"\",2\n\"x,y\",1.5\n"));
        const QString tsv = et::rows_text(rows, {QStringLiteral("a")}, {}, false);
        QCOMPARE(tsv, QStringLiteral("a\nx,y\nsay \"hi\"\n"));
    }

    void thinning_keeps_every_extreme() {
        // 50,000 daily points with spikes: thinned to ~2 points per pixel column, the global and every
        // spike's extreme stay, first and last stay, x stays ascending.
        QVector<QPointF> pts;
        pts.reserve(50000);
        const double day = 86400000.0;
        QRandomGenerator rng(7);
        for (int i = 0; i < 50000; ++i)
            pts.append(QPointF(i * day, std::sin(i / 300.0) + rng.generateDouble() * 0.01));
        pts[12345].setY(50.0);  // spike up
        pts[33333].setY(-40.0); // spike down
        const int px = 1000;
        const QVector<QPointF> out = et::decimate(pts, pts.first().x(), pts.last().x(), px);
        QVERIFY(out.size() <= 2 * px + 4);
        QVERIFY(out.size() > px);
        QCOMPARE(out.first(), pts.first());
        QCOMPARE(out.last(), pts.last());
        QVERIFY(out.contains(pts[12345]));
        QVERIFY(out.contains(pts[33333]));
        QVERIFY(std::is_sorted(out.cbegin(), out.cend(), [](const QPointF& l, const QPointF& r) { return l.x() < r.x(); }));
        // Every bucket of 50 consecutive points keeps its own min and max.
        const double width = (pts.last().x() - pts.first().x()) / px;
        for (int b = 0; b < px; b += 97) {
            double lo = 1e300, hi = -1e300;
            for (const QPointF& p : pts) {
                if (static_cast<int>((p.x() - pts.first().x()) / width) == b) {
                    lo = std::min(lo, p.y());
                    hi = std::max(hi, p.y());
                }
            }
            bool has_lo = false, has_hi = false;
            for (const QPointF& p : out) {
                has_lo = has_lo || p.y() == lo;
                has_hi = has_hi || p.y() == hi;
            }
            QVERIFY2(has_lo && has_hi, qPrintable(QStringLiteral("bucket %1").arg(b)));
        }
        // Zoomed into a tenth: that window at full pixel resolution, the rest coarse; extent unchanged.
        const double from = pts[20000].x(), to = pts[25000].x();
        const QVector<QPointF> zoomed = et::decimate(pts, from, to, px);
        int inside = 0;
        for (const QPointF& p : zoomed)
            inside += (p.x() >= from && p.x() <= to) ? 1 : 0;
        QVERIFY(inside > px);
        QCOMPARE(zoomed.first(), pts.first());
        QCOMPARE(zoomed.last(), pts.last());
        QVERIFY(zoomed.contains(pts[12345]));
        QVERIFY(zoomed.contains(pts[33333]));
        // A short series is never touched.
        const QVector<QPointF> small = pts.mid(0, 2 * px);
        QCOMPARE(et::decimate(small, small.first().x(), small.last().x(), px), small);
    }
};

QTEST_GUILESS_MAIN(TstEconTableAnalysis)
#include "tst_econ_table_analysis.moc"
