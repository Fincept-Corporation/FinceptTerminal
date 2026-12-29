// TableProfile: what a table holds. Figures come from numpy, scipy and pandas on the same generated
// data (a small generator both sides share), or are counted by hand.

#include "services/analytics/TableCells.h"
#include "services/analytics/TableProfile.h"

#include <QDate>
#include <QElapsedTimer>
#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;
using Column = ColumnProfile;
using Kind = ColumnProfile::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

struct Rng {
    quint64 s = 0;
    double u() {
        s = s * 6364136223846793005ULL + 1442695040888963407ULL;
        return double(s >> 11) / 9007199254740992.0;
    }
    double n() {
        const double a = u();
        const double b = u();
        return std::sqrt(-2 * std::log(1 - a)) * std::cos(2 * M_PI * b);
    }
};

using Rows = QVector<QVector<QVariant>>;

TableProfile profile(const QStringList& columns, const Rows& rows, const ProfileOptions& options = {}) {
    return profile_table(
        columns, static_cast<int>(rows.size()), [&rows](int r, int c) { return rows.at(r).value(c); }, options);
}

/// One column of texts.
Column column(const QStringList& cells, const QString& name = QStringLiteral("x")) {
    Rows rows;
    for (const QString& c : cells)
        rows.append({c.isNull() ? QVariant() : QVariant(c)});
    return profile({name}, rows).columns.first();
}

QVector<int> rows_of(const TableProfile& t, CellDoubt why) {
    QVector<int> out;
    for (const DoubtfulCell& d : t.doubts) {
        if (d.why == why)
            out.append(d.row);
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// The weekdays of the first quarter of 2026.
QVector<QDate> weekdays(const QDate& from, const QDate& to) {
    QVector<QDate> out;
    for (QDate d = from; d <= to; d = d.addDays(1)) {
        if (d.dayOfWeek() <= 5)
            out.append(d);
    }
    return out;
}

} // namespace

class TstTableProfile : public QObject {
    Q_OBJECT
  private slots:
    // ── Kinds and missing values ─────────────────────────────────────────────
    void what_each_column_is() {
        const Rows rows{
            {1, "2026-01-01", "yes", "Energy", "", "N/A"},
            {2.5, "2026-01-02", "no", "Media", {}, "-"},
            {3, "2026-01-03", "yes", "Energy", " ", "N/A"},
            {"n/a", "2026-01-04", "yes", "energy ", {}, {}},
            {5, "", "no", "NA", {}, "N/A"},
        };
        const TableProfile t = profile({"a", "b", "c", "d", "e", "f"}, rows);
        QCOMPARE(t.columns[0].kind, Kind::Number);
        QCOMPARE(t.columns[0].missing, 1);
        QCOMPARE(t.columns[0].missing_words, 1);
        QCOMPARE(t.columns[0].missing_word, QStringLiteral("n/a"));
        QVERIFY(!t.columns[0].whole);
        QCOMPARE(t.columns[1].kind, Kind::Date);
        QCOMPARE(t.columns[1].missing, 1);
        QCOMPARE(t.columns[1].missing_words, 0);
        QCOMPARE(t.columns[2].kind, Kind::YesNo);
        QCOMPARE(t.columns[2].top.first().text, QStringLiteral("yes"));
        QCOMPARE(t.columns[2].top.first().count, 3);
        const Column& d = t.columns[3];
        QCOMPARE(d.kind, Kind::Text);
        QCOMPARE(d.missing, 0); // "NA" may be Namibia among texts
        QCOMPARE(d.distinct, 4);
        QCOMPARE(d.spellings, 1);
        QCOMPARE(d.spelled, QStringLiteral("Energy"));
        QCOMPARE(d.spelled_too, QStringLiteral("energy "));
        QCOMPARE(t.columns[4].kind, Kind::Empty);
        QCOMPARE(t.columns[4].missing, 5);
        QCOMPARE(t.columns[5].kind, Kind::Empty);
        QCOMPARE(t.columns[5].missing_words, 4);
        NEAR(t.complete, 100.0 * (4 + 4 + 5 + 5) / 30, 1e-12);
        QCOMPARE(t.count(Kind::Empty), 2);
    }

    void cells_that_do_not_belong() {
        QStringList cells;
        for (int i = 0; i < 40; ++i)
            cells << QString::number(10 + i % 7);
        cells[5] = QStringLiteral("see note");
        cells[9] = QStringLiteral("#DIV/0!");
        cells[11] = QStringLiteral("-");
        Rows rows;
        for (const QString& c : std::as_const(cells))
            rows.append({c});
        const TableProfile t = profile({"x"}, rows);
        const Column& c = t.columns.first();
        QCOMPARE(c.kind, Kind::Number);
        QCOMPARE(c.filled, 39);
        QCOMPARE(c.misfits, 2);
        QCOMPARE(c.errors, 1);
        NEAR(c.fit(), 100.0 * 37 / 39, 1e-12);
        QCOMPARE(rows_of(t, CellDoubt::NotTheKind), QVector<int>{5});
        QCOMPARE(rows_of(t, CellDoubt::SheetError), QVector<int>{9});
        QCOMPARE(t.doubts.first().shown, QStringLiteral("see note"));
        QCOMPARE(t.doubts_found, 2);
        // Half and half is text, and says so.
        const Column half = column({"1", "2", "3", "a", "b", "c"});
        QCOMPARE(half.kind, Kind::Text);
        QVERIFY(half.mixed);
        QCOMPARE(half.misfits, 0);
    }

    // ── Nothing guessed silently ─────────────────────────────────────────────
    void decimal_signs_are_decided_by_the_column() {
        Column c = column({"1,234", "2,500", "12,750"});
        QCOMPARE(c.reading, Column::Reading::Unclear);
        QCOMPARE(c.example, QStringLiteral("1,234"));
        NEAR(c.high, 12750, 0);
        c = column({"1,234", "2,500.5", "12,750"});
        QCOMPARE(c.reading, Column::Reading::Point);
        NEAR(c.low, 1234, 0);
        c = column({"1,234", "2,5", "12,750"});
        QCOMPARE(c.reading, Column::Reading::Comma);
        NEAR(c.low, 1.234, 1e-12);
        QCOMPARE(column({"1", "2", "3"}).reading, Column::Reading::Plain);
        // One stray cell with the other sign is a mistake, not a vote.
        c = column({"1.5", "2.5", "3.5", "4,5", "5.5", "6.5"});
        QCOMPARE(c.reading, Column::Reading::Point);
        QCOMPARE(c.misfits, 1);
    }

    void unclear_columns_go_by_the_others() {
        TableProfile t = profile({"a", "b"}, {{"1,234", "0,5"}, {"2,500", "1,25"}, {"3,125", "7,75"}});
        QCOMPARE(t.columns[0].reading, Column::Reading::Comma);
        QVERIFY(t.columns[0].settled_by_others);
        NEAR(t.columns[0].low, 1.234, 1e-12);
        t = profile({"a", "b"}, {{"1,234", "0.5"}, {"2,500", "1.25"}, {"3,125", "7.75"}});
        QCOMPARE(t.columns[0].reading, Column::Reading::Point);
        QVERIFY(t.columns[0].settled_by_others);
        NEAR(t.columns[0].low, 1234, 0);
        // The others disagree: it stays open.
        t = profile({"a", "b", "c"}, {{"1,234", "0,5", "0.5"}, {"2,500", "1,25", "1.25"}, {"3,125", "7,75", "7.75"}});
        QCOMPARE(t.columns[0].reading, Column::Reading::Unclear);
    }

    void day_or_month_first() {
        Column c = column({"03/04/2026", "05/04/2026", "07/04/2026"});
        QCOMPARE(c.kind, Kind::Date);
        QCOMPARE(c.reading, Column::Reading::Unclear);
        QCOMPARE(c.first, day_start_ms(2026, 4, 3));
        c = column({"03/04/2026", "03/25/2026", "07/04/2026"});
        QCOMPARE(c.reading, Column::Reading::Comma); // the month first
        QCOMPARE(c.first, day_start_ms(2026, 3, 4));
        QCOMPARE(c.last, day_start_ms(2026, 7, 4));
    }

    void units_that_differ() {
        Column c = column({"$1,200.00", "300.00", "4,500.00", "$6,000.00"});
        QCOMPARE(c.unit, QStringLiteral("$"));
        QCOMPARE(c.other_unit, 0); // only on some lines, as in printed accounts
        c = column({"$12", "$13", "\u20AC14", "$15"});
        QCOMPARE(c.other_unit, 1);
        c = column({"5%", "6%", "0.07", "8%"});
        QCOMPARE(c.unit, QStringLiteral("%"));
        QCOMPARE(c.other_unit, 1);
        QCOMPARE(column({"5", "6"}).unit, QString());
    }

    void numbers_that_are_dates() {
        Column c = column({"20260105", "20260106", "20260107"}, "day");
        QCOMPARE(c.kind, Kind::Date);
        QCOMPARE(c.form, Column::DateForm::Compact);
        QCOMPARE(c.last, day_start_ms(2026, 1, 7));
        QCOMPARE(column({"20260105", "20261306", "20260107"}, "day").kind, Kind::Number); // no month 13
        c = column({"1772582400", "1772668800"}, "timestamp");
        QCOMPARE(c.form, Column::DateForm::Seconds);
        QCOMPARE(c.first, day_start_ms(2026, 3, 4));
        QVERIFY(!c.with_time);
        QCOMPARE(column({"1772582400", "1772668800"}, "volume").kind, Kind::Number); // only where the name says so
        c = column({"2021", "2022", "2023"}, "Year");
        QCOMPARE(c.kind, Kind::Date);
        QCOMPARE(c.step, Column::Step::Year);
        QCOMPARE(column({"2021", "2022"}, "price").kind, Kind::Number);
        QCOMPARE(column({"0", "1", "1", "0"}).kind, Kind::YesNo);
    }

    // ── Outliers ─────────────────────────────────────────────────────────────
    void outliers_by_median_distances() {
        Rng r{1};
        Rows rows;
        for (int i = 0; i < 200; ++i)
            rows.append(QVector<QVariant>{100 + 15 * r.n()});
        rows[20][0] = 260.0;
        rows[77][0] = -45.0;
        rows[150][0] = 171.5;
        const TableProfile t = profile({"x"}, rows);
        const Column& c = t.columns.first();
        NEAR(c.low, -45, 0);
        NEAR(c.q1, 90.9705840754, 1e-9);
        NEAR(c.median, 100.21053065, 1e-9);
        NEAR(c.q3, 112.201663965, 1e-9);
        // Judged on the 199 others: -45 is named for being negative (with it the MAD is 10.2647).
        NEAR(c.mad, 10.2298780191045, 1e-9);
        NEAR(c.limit, 5.6186893785, 1e-9);
        NEAR(c.fence_low, 42.7387299292, 1e-8);
        NEAR(c.fence_high, 157.695743868, 1e-8);
        QVERIFY(!c.by_ratio);
        QCOMPARE(c.outliers, 2);
        QCOMPARE(c.distinct, 200);
        QCOMPARE(rows_of(t, CellDoubt::LoneNegative), QVector<int>{77});
        QCOMPARE(rows_of(t, CellDoubt::Outlier), (QVector<int>{20, 150}));
        NEAR(t.doubts.first().how_far, 15.619224668, 1e-8);                        // the farthest first
        QCOMPARE(std::accumulate(c.bars.cbegin(), c.bars.cend(), 0), 200 - 1); // without the lone negative
        QVERIFY(c.bars_from > 42 && c.bars_to < 158);
    }

    void magnitudes_are_judged_by_ratios() {
        Rng r{2};
        Rows rows;
        for (int i = 0; i < 300; ++i)
            rows.append(QVector<QVariant>{std::exp(8 + 1.6 * r.n())});
        rows[33][0] = 9e9;
        const TableProfile t = profile({"market value"}, rows);
        const Column& c = t.columns.first();
        QVERIFY(c.by_ratio);
        NEAR(c.median, 2835.81985254, 1e-6);
        NEAR(c.mad, 1.16735980624, 1e-9);
        NEAR(c.fence_low, 3.60442449074, 1e-8);
        NEAR(c.fence_high, 2231100.42604, 1e-2);
        QCOMPARE(rows_of(t, CellDoubt::Outlier), QVector<int>{33}); // by differences 39 would be out
    }

    void zeros_and_stand_ins() {
        Rng r{7};
        Rows rows;
        for (int i = 0; i < 100; ++i)
            rows.append({50 + r.n(), 20 + r.n(), r.n()});
        rows[4][0] = 0;
        rows[8][0] = 0;
        for (int i : {10, 40, 70})
            rows[i][1] = 9999;
        rows[12][2] = 0; // zero is nothing special here
        const TableProfile t = profile({"price", "age", "change"}, rows);
        QCOMPARE(t.columns[0].lone_zeros, 2);
        QCOMPARE(rows_of(t, CellDoubt::LoneZero), (QVector<int>{4, 8}));
        QCOMPARE(t.columns[1].stand_in, 9999.0);
        QCOMPARE(t.columns[1].stand_ins, 3);
        QCOMPARE(t.columns[2].lone_zeros, 0);
        QCOMPARE(t.columns[2].lone_negatives, 0);
    }

    void a_misplaced_decimal_point() {
        // A path from 100 to several hundred: 1 520 is no outlier of it, but it is no neighbour either.
        Rng r{4};
        Rows rows;
        double price = 100;
        for (int i = 0; i < 400; ++i) {
            rows.append(QVector<QVariant>{price});
            price *= std::exp(0.004 + 0.01 * r.n());
        }
        const double before = rows[120][0].toDouble();
        rows[120][0] = before * 1.4;
        TableProfile t = profile({"close"}, rows);
        QCOMPARE(t.columns[0].outliers, 0);
        QCOMPARE(t.columns[0].spikes, 1);
        QCOMPARE(rows_of(t, CellDoubt::Spike), QVector<int>{120});
        QVERIFY(t.doubts.first().how_far > 20);
        rows[120][0] = before;
        QCOMPARE(profile({"close"}, rows).columns[0].spikes, 0);
        // A real change of level does not come back.
        for (int i = 200; i < 400; ++i)
            rows[i][0] = rows[i][0].toDouble() * 1.4;
        QCOMPARE(profile({"close"}, rows).columns[0].spikes, 0);
        // Values in no order have no neighbours to jump away from.
        Rng q{9};
        Rows loose;
        for (int i = 0; i < 400; ++i)
            loose.append(QVector<QVariant>{100 + 15 * q.n()});
        QCOMPARE(profile({"x"}, loose).columns[0].spikes, 0);
    }

    void short_and_flat_columns_are_not_judged() {
        const Column few = column({"1", "2", "3", "500"});
        QVERIFY(std::isnan(few.limit));
        QCOMPARE(few.outliers, 0);
        QStringList same;
        for (int i = 0; i < 40; ++i)
            same << (i == 7 ? "9" : "5");
        const Column flat = column(same); // more than half are alike: there is no usual distance
        QVERIFY(std::isnan(flat.limit));
        QCOMPARE(flat.distinct, 2);
        QVERIFY(!flat.constant());
        QVERIFY(column({"5", "5", "5"}).constant());
    }

    // ── Dates ────────────────────────────────────────────────────────────────
    void steps_and_holes() {
        const QVector<QDate> all = weekdays(QDate(2026, 1, 1), QDate(2026, 3, 31));
        QCOMPARE(all.size(), 64);
        const QVector<QDate> gone{QDate(2026, 1, 19), QDate(2026, 2, 10), QDate(2026, 2, 11), QDate(2026, 2, 12)};
        Rows rows;
        for (const QDate& d : all) {
            if (!gone.contains(d))
                rows.append({d.toString(Qt::ISODate)});
        }
        const TableProfile t = profile({"date"}, rows);
        const Column& c = t.columns.first();
        QCOMPARE(c.step, Column::Step::Weekday);
        QCOMPARE(c.order, Column::Order::Up);
        QCOMPARE(c.skipped, 4);
        QCOMPARE(c.gaps, 1); // 19 January alone may be a holiday
        QCOMPARE(c.longest_gap, 4 * 86400000.0);
        QCOMPARE(c.after_gap, day_start_ms(2026, 2, 13));
        QCOMPARE(t.doubts.size(), 1);
        QCOMPARE(t.doubts.first().why, CellDoubt::AfterGap);
        QCOMPARE(t.doubts.first().shown, QStringLiteral("2026-02-13"));
        QCOMPARE(t.time_column, 0);
        QCOMPARE(t.key, QVector<int>{0});
    }

    void months_quarters_and_other_steps() {
        Column c = column({"2025-10-31", "2025-11-30", "2025-12-31", "2026-02-28", "2026-03-31"});
        QCOMPARE(c.step, Column::Step::Month);
        QCOMPARE(c.skipped, 1);
        QCOMPARE(c.gaps, 1);
        c = column({"Q1 2025", "Q2 2025", "Q3 2025", "Q4 2025"});
        QCOMPARE(c.step, Column::Step::Quarter);
        QCOMPARE(c.skipped, 0);
        c = column({"2026-01-09", "2026-01-02", "2026-01-16"});
        QCOMPARE(c.step, Column::Step::Week);
        QCOMPARE(c.order, Column::Order::Mixed);
        c = column(
            {"2026-01-02 10:00", "2026-01-02 10:05", "2026-01-02 10:10", "2026-01-02 11:00", "2026-01-02 11:05"});
        QCOMPARE(c.step, Column::Step::Shorter);
        QCOMPARE(c.step_ms, 300000.0);
        QCOMPARE(c.gaps, 1);
        QCOMPARE(c.longest_gap, 3000000.0);
        // Time stamps of daily data: 21:00 in winter, 20:00 in summer.
        c = column(
            {"2026-03-05T21:00Z", "2026-03-06T21:00Z", "2026-03-09T20:00Z", "2026-03-10T20:00Z", "2026-03-11T20:00Z"});
        QCOMPARE(c.step, Column::Step::Weekday);
        QCOMPARE(c.gaps, 0);
        // Payments come when they come: no step, no holes.
        c = column({"2026-01-02", "2026-01-03", "2026-01-09", "2026-01-30", "2026-02-11", "2026-04-20"});
        QCOMPARE(c.step, Column::Step::None);
        QCOMPARE(c.gaps, 0);
        // A stand-in date among real ones.
        QStringList dates;
        for (int i = 0; i < 30; ++i)
            dates << QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate);
        dates[3] = QStringLiteral("1900-01-01");
        c = column(dates);
        QCOMPARE(c.outliers, 1);
    }

    // ── The table as a whole ─────────────────────────────────────────────────
    void rows_and_columns_that_repeat() {
        const Rows rows{{"a", 1, 1, "k"}, {"b", 2, 2, "k"}, {}, {"a", 1, 1, "k"}, {"c", 4, 4, "k"}, {"a", 1, 1, "k"}};
        const TableProfile t = profile({"name", "x", "y", "unit"}, rows);
        QCOMPARE(t.duplicate_rows, 2);
        QCOMPARE(t.duplicate_first, 3);
        QCOMPARE(t.duplicate_of, 0);
        QCOMPARE(t.empty_rows, 1);
        QCOMPARE(t.same.size(), 1);
        QCOMPARE(t.same.first(), qMakePair(2, 1));
        QVERIFY(t.columns[3].constant());
        QVERIFY(t.key.isEmpty());
    }

    void what_identifies_a_row() {
        // A date and a name together.
        Rows rows;
        Rng r{5};
        for (const char* symbol : {"AAPL", "MSFT", "NVDA"}) {
            for (int d = 0; d < 50; ++d)
                rows.append({symbol, QDate(2026, 1, 1).addDays(d).toString(Qt::ISODate), 100 + r.n()});
        }
        TableProfile t = profile({"symbol", "date", "close"}, rows);
        QCOMPARE(t.key, (QVector<int>{0, 1}));
        QCOMPARE(t.key_repeats, 0);
        QCOMPARE(t.time_column, -1); // three names share every date
        rows[60][1] = rows[59][1];
        t = profile({"symbol", "date", "close"}, rows);
        QCOMPARE(t.key, (QVector<int>{0, 1}));
        QCOMPARE(t.key_repeats, 1);
        QCOMPARE(rows_of(t, CellDoubt::Repeated), QVector<int>{60});
        // An id that repeats once in 200 rows is a mistake; a unique volume identifies nothing.
        Rows ids;
        for (int i = 0; i < 200; ++i)
            ids.append({QStringLiteral("T%1").arg(i == 150 ? 20 : i), 1000 + 7 * i * i});
        t = profile({"trade id", "volume"}, ids);
        QCOMPARE(t.key, QVector<int>{0});
        QCOMPARE(t.key_repeats, 1);
        QCOMPARE(rows_of(t, CellDoubt::Repeated), QVector<int>{150});
        QVERIFY(profile({"volume"}, {{5}, {9}, {30}}).key.isEmpty());
        QCOMPARE(profile({"bid"}, {{5}, {9}, {30}}).key.size(), 0); // no "id"
    }

    void a_repeated_row_leaves_the_key_alone() {
        Rows rows;
        for (int d = 0; d < 40; ++d)
            rows.append({QDate(2026, 1, 1).addDays(d).toString(Qt::ISODate), d % 3 ? "Technology" : "Energy", d * 1.5});
        rows.append(rows.last());
        const TableProfile t = profile({"date", "sector", "close"}, rows);
        QCOMPARE(t.duplicate_rows, 1);
        QCOMPARE(t.key, QVector<int>{0}); // not date and sector
        QCOMPARE(t.key_repeats, 1);
    }

    // ── Moving together ──────────────────────────────────────────────────────
    void columns_that_move_together() {
        Rng r{3};
        QVector<double> a(120), b(120), c(120), e(120);
        for (double& v : a)
            v = r.n();
        for (int i = 0; i < 120; ++i)
            b[i] = 2 * a[i] + 0.6 * r.n();
        for (double& v : c)
            v = r.n();
        for (int i = 0; i < 120; ++i)
            e[i] = -a[i] + r.n();
        Rows rows;
        for (int i = 0; i < 120; ++i)
            rows.append({a[i], b[i], c[i], e[i]});
        const TableProfile t = profile({"a", "b", "c", "e"}, rows);
        QVERIFY(!t.on_changes);
        QCOMPARE(t.pairs_tested, 6);
        QCOMPARE(t.pairs_found, 3);
        QCOMPARE(t.pairs[0].a, 0);
        QCOMPARE(t.pairs[0].b, 1);
        QCOMPARE(t.pairs[0].rows, 120);
        NEAR(t.pairs[0].rank, 0.943996110841, 1e-9);
        NEAR(t.pairs[1].rank, -0.729008958955, 1e-9);
        NEAR(t.pairs[1].by_luck / 1.09628e-14, 1, 1e-4);
        NEAR(t.pairs[2].rank, -0.701326481006, 1e-9);
        QVERIFY(t.as_one.isEmpty());
        QVERIFY(t.trends.isEmpty());
    }

    void through_time_changes_count_not_levels() {
        Rng r{4};
        const int n = 400;
        QVector<double> drift{100}, walk{50}, noise, lean, twin;
        for (int i = 1; i < n; ++i)
            drift.append(drift.last() * std::exp(0.004 + 0.01 * r.n()));
        for (int i = 1; i < n; ++i)
            walk.append(walk.last() * std::exp(0.01 * r.n()));
        for (int i = 0; i < n; ++i)
            noise.append(10 + r.n());
        for (int i = 0; i < n; ++i)
            lean.append(10 + 0.004 * i + r.n());
        for (int i = 0; i < n; ++i)
            twin.append(drift[i] * std::exp(0.004 * r.n()));
        NEAR(drift.last(), 541.372664658, 1e-8);
        const QVector<QDate> days = weekdays(QDate(2024, 1, 1), QDate(2025, 12, 31));
        Rows rows;
        for (int i = 0; i < n; ++i)
            rows.append({days[i].toString(Qt::ISODate), drift[i], walk[i], noise[i], lean[i]});
        const QStringList names{"date", "drift", "walk", "noise", "lean"};
        TableProfile t = profile(names, rows);
        QCOMPARE(t.time_column, 0);
        QVERIFY(t.on_changes);
        QCOMPARE(t.trends_tested, 4);
        QCOMPARE(t.trends.size(), 2); // a random walk goes as far as this by luck
        QCOMPARE(t.trends[0].column, 1);
        NEAR(t.trends[0].rank, 0.998459677873, 1e-9);
        QCOMPARE(t.trends[1].column, 4);
        NEAR(t.trends[1].rank, 0.392159263495, 1e-9);
        NEAR(t.trends[1].by_luck / 1.89978e-14, 1, 1e-4);
        QCOMPARE(t.pairs_found, 0); // levels of drift and lean "correlate" at 0.39 and more
        // The other way round in time it is the same table.
        std::reverse(rows.begin(), rows.end());
        const TableProfile back = profile(names, rows);
        QCOMPARE(back.columns[0].order, Column::Order::Down);
        NEAR(back.trends[0].rank, 0.998459677873, 1e-9);
        // Two prices of one thing.
        Rows two;
        for (int i = 0; i < n; ++i)
            two.append({days[i].toString(Qt::ISODate), drift[i], twin[i], walk[i]});
        t = profile({"date", "close", "last", "other"}, two);
        QCOMPARE(t.pairs_found, 1);
        NEAR(t.pairs[0].rank, 0.865459440057, 1e-9);
    }

    void one_figure_under_several_names() {
        Rng r{6};
        Rows rows;
        for (int i = 0; i < 100; ++i) {
            const double v = 50 + 10 * r.n();
            rows.append({v, v * 1.1 + 0.1 * r.n(), r.n(), 2 * v + 0.1 * r.n()});
        }
        const TableProfile t = profile({"net", "gross", "other", "double"}, rows);
        QCOMPARE(t.as_one.size(), 1);
        QCOMPARE(t.as_one.first(), (QVector<int>{0, 1, 3}));
    }

    // ── Large, small and odd tables ──────────────────────────────────────────
    void large_tables_are_read_in_stretches() {
        QVector<int> asked;
        const TableProfile t = profile_table({"i"}, 120000, [&asked](int r, int) {
            asked.append(r);
            return QVariant(r);
        });
        QCOMPARE(t.rows, 120000);
        QCOMPARE(t.rows_read, 50000);
        QCOMPARE(t.stretches, 50);
        QVERIFY(t.sampled());
        QCOMPARE(t.columns[0].low, 0.0); // the first and the last row are among them
        QCOMPARE(t.columns[0].high, 119999.0);
        QCOMPARE(t.columns[0].distinct, 50000);
        QCOMPARE(t.columns[0].spikes, 0); // from one stretch to the next is no jump
        QVERIFY(*std::max_element(asked.cbegin(), asked.cend()) == 119999);
        const TableProfile all = profile_table({"i"}, 50000, [](int r, int) { return QVariant(r); });
        QVERIFY(!all.sampled());
        QCOMPARE(all.stretches, 1);
        // A wide table is read in fewer rows.
        QStringList wide;
        for (int c = 0; c < 250; ++c)
            wide << QString::number(c);
        const TableProfile w = profile_table(wide, 10000, [](int r, int c) { return QVariant(r + c); });
        QCOMPARE(w.rows_read, 4000);
        QCOMPARE(w.columns[0].high, 9999.0);
        // Dates of a sample: what was not read is no hole.
        const TableProfile dates =
            profile_table({"d"}, 60000, [](int r, int) { return QVariant(QDate(1900, 1, 1).addDays(r)); });
        QCOMPARE(dates.columns[0].step, Column::Step::None);
        QCOMPARE(dates.columns[0].gaps, 0);
    }

    void empty_and_odd_tables() {
        QCOMPARE(profile({}, {}).columns.size(), 0);
        QCOMPARE(profile({"a"}, {}).columns.size(), 0);
        QCOMPARE(profile({"a"}, {}).rows, 0);
        TableProfile t = profile({"a", "b"}, {{5, "x"}});
        QCOMPARE(t.rows_read, 1);
        QCOMPARE(t.columns[0].median, 5.0);
        QVERIFY(t.columns[1].constant());
        QCOMPARE(t.duplicate_rows, 0);
        t = profile({"a"}, {{}, {}, {}});
        QCOMPARE(t.columns[0].kind, Kind::Empty);
        QCOMPARE(t.complete, 0.0);
        QCOMPARE(t.empty_rows, 3);
        t = profile({"a"}, {{1e300}, {-1e300}, {0}, {qInf()}, {qQNaN()}});
        QCOMPARE(t.columns[0].kind, Kind::Number);
        QCOMPARE(t.columns[0].missing, 2);
        QCOMPARE(t.columns[0].high, 1e300);
    }

    void headings() {
        const auto heading = [](const Rows& rows) {
            return first_row_is_heading(static_cast<int>(rows.size()), static_cast<int>(rows.first().size()),
                                        [&rows](int r, int c) { return rows.at(r).value(c); });
        };
        QVERIFY(heading({{"Symbol", "Price"}, {"AAPL", "271.4"}, {"MSFT", "430"}}));
        QVERIFY(heading({{"", "2023", "2024"}, {"Revenue", "383.3", "391"}, {"Net income", "97", "93.7"}}));
        QVERIFY(heading({{"Name", "Sector"}, {"Apple", "Technology"}, {"Exxon", "Energy"}}));
        QVERIFY(!heading({{"Apple", "Technology"}, {"Exxon", "Energy"}, {"Microsoft", "Technology"}}));
        QVERIFY(!heading({{"AAPL", "271.4"}, {"MSFT", "430"}}));
        QVERIFY(!heading({{"2023", "2024"}, {"2025", "2026"}}));
        QVERIFY(!heading({{"x", "x"}, {"1", "2"}})); // two columns of one name
        QVERIFY(!heading({{"Name", "Price"}}));
        QVERIFY(!heading({{"", ""}, {"1", "2"}}));
    }

    // ── Speed ────────────────────────────────────────────────────────────────
    void fifty_thousand_by_twenty() {
        const int rows = 50000;
        const QStringList sectors{"Energy", "Technology", "Health care", "Industrials", "Materials"};
        QVector<QVector<QVariant>> columns(20);
        QStringList names;
        Rng r{8};
        for (int c = 0; c < 20; ++c) {
            names << QStringLiteral("c%1").arg(c);
            columns[c].reserve(rows);
            for (int i = 0; i < rows; ++i) {
                columns[c].append(c < 12   ? QVariant(100 + r.n() * (c + 1))
                                  : c < 15 ? QVariant(QString::number(1000 * r.u(), 'f', 2))
                                  : c < 17 ? QVariant(QDate(1900, 1, 1).addDays(i).toString(Qt::ISODate))
                                  : c < 19 ? QVariant(sectors.at(int(5 * r.u())))
                                           : QVariant(QStringLiteral("id-%1").arg(i)));
            }
        }
        const CellSource cell = [&columns](int row, int c) { return columns.at(c).at(row); };
        profile_table(names, rows, cell);
        QElapsedTimer clock;
        clock.start();
        const TableProfile t = profile_table(names, rows, cell);
        const double ms = double(clock.nsecsElapsed()) / 1e6;
        QCOMPARE(t.columns.size(), 20);
        QCOMPARE(t.key, QVector<int>{15}); // a date of its own in every row, left of the unique texts
        qInfo("50,000 x 20: %.0f ms", ms);
        QVERIFY2(ms < 1000, "far too slow"); // about 100 ms on a desk; a loaded build machine gets room
    }
};

QTEST_APPLESS_MAIN(TstTableProfile)
#include "tst_table_profile.moc"
