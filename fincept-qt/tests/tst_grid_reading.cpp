// GridReading: names that count and names that do not, the shape of a line, where a grid peaks and turns,
// and the cases where nothing may be claimed.

#include "services/analytics/GridReading.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics::grid;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr double kNo = kNoCell;

Grid grid(const QVector<QVector<double>>& z, const QStringList& rows = {}, const QStringList& columns = {}) {
    return {z, rows, columns};
}

} // namespace

class TstGridReading : public QObject {
    Q_OBJECT
  private slots:
    void names_that_count() {
        NEAR(name_value("7D"), 7, 0);
        NEAR(name_value("2W"), 14, 0);
        NEAR(name_value("3M"), 91.3125, 1e-9);
        NEAR(name_value("10Y"), 3652.5, 1e-9);
        NEAR(name_value("$97.5"), 97.5, 0);
        NEAR(name_value("M3"), 3, 0);
        NEAR(name_value("C+2"), 2, 0);
        NEAR(name_value("PC4"), 4, 0);
        NEAR(name_value("Mtg5"), 5, 0);
        NEAR(name_value("+6M"), 182.625, 1e-9);
        NEAR(name_value("99.5%"), 99.5, 0);
        NEAR(name_value("-5"), -5, 0);
        NEAR(name_value("2026-12-24") - name_value("2026-12-01"), 23, 0);
        NEAR(name_value("Jan 27") - name_value("Dec 26"), 31, 0);
        for (const char* thing :
             {"SPY", "EURUSD", "AAA", "7203.T", "0700.HK", "3-2-1", "1:1 RB", "PC", "$", "", "Portfolio 2"})
            QVERIFY2(std::isnan(name_value(QString::fromLatin1(thing))), thing);
    }

    void axes_with_a_direction() {
        const Axis up = axis_of({"7D", "14D", "1M", "3M", "1Y"}, 5);
        QVERIFY(up.ordered && !up.descending);
        QCOMPARE(up.rising(0), 0);
        const Axis down = axis_of({"2026-12-24", "2026-12-23", "2026-12-21"}, 3);
        QVERIFY(down.ordered && down.descending);
        QCOMPARE(down.rising(0), 2);
        QVERIFY(!axis_of({"SPY", "QQQ"}, 2).ordered);
        QVERIFY(!axis_of({"7D", "SPY", "9D"}, 3).ordered);
        QVERIFY(!axis_of({"1M", "3M", "2M"}, 3).ordered); // neither up nor down
        QVERIFY(!axis_of({"3M", "3M"}, 2).ordered);
        QVERIFY(!axis_of({"7D"}, 1).ordered);
        const Axis unnamed = axis_of({}, 3); // numbered, but the numbers say nothing
        QVERIFY(!unnamed.ordered);
        QCOMPARE(unnamed.names, QStringList({"1", "2", "3"}));
    }

    void the_shape_of_a_line() {
        QCOMPARE(shape_of({1, 2, 3, 4}), Shape::Rises);
        QCOMPARE(shape_of({9, 7, 7, 2}), Shape::Falls);
        QCOMPARE(shape_of({1, 3, 5, 4, 2}), Shape::Hump);
        QCOMPARE(shape_of({40, 28, 20, 22, 30}), Shape::Dip);
        QCOMPARE(shape_of({1, 5, 2, 6, 1}), Shape::Uneven);
        QCOMPARE(shape_of({1, 2, 3, 4, 5, 4.5}), Shape::Rises); // a small step back is no turn
        QCOMPARE(shape_of({1, 2, 3, 4, 5, 4.3}), Shape::Hump);  // 0.7 of 4 is
        QCOMPARE(shape_of({4.10, 4.12, 4.11}), Shape::Flat);    // 0.5 % of its level
        QCOMPARE(shape_of({0, 0, 0}), Shape::Flat);
        QCOMPARE(shape_of({-3, -1, 2}), Shape::Rises);
        QCOMPARE(shape_of({kNo, 5, kNo, 3}), Shape::Falls); // missing values are left out
        QCOMPARE(shape_of({kNo, 5}), Shape::Unknown);
        QCOMPARE(shape_of({}), Shape::Unknown);
        QCOMPARE(shape_of({1e12, 3e12}), Shape::Rises);
    }

    void the_ends_of_the_grid() {
        const Reading r = read_grid(grid({{3, 9, kNo}, {1, 9, 4}}, {"7D", "30D"}, {"$90", "$100", "$110"}));
        QCOMPARE(r.cells, 6);
        QCOMPARE(r.filled, 5);
        QCOMPARE(r.highest.row, 0);
        QCOMPARE(r.highest.column, 1);
        NEAR(r.highest.value, 9, 0);
        QCOMPARE(r.at_highest, 2); // the same value twice: naming one cell would mislead
        QCOMPARE(r.lowest.row, 1);
        QCOMPARE(r.lowest.column, 0);
        QCOMPARE(r.at_lowest, 1);
        NEAR(r.median, 4, 0);
    }

    void the_largest_step() {
        // Down the first column 8 -> 1 is larger than any step along a row.
        const QVector<QVector<double>> z{{8, 6, 5}, {1, 2, 4}};
        Reading r = read_grid(grid(z, {"7D", "30D"}, {"$90", "$100", "$110"}));
        QVERIFY(r.step.valid());
        QCOMPARE(r.step.from.row, 0);
        QCOMPARE(r.step.to.row, 1);
        QCOMPARE(r.step.to.column, 0);
        NEAR(r.step.change(), -7, 0);
        // Between two things there is no step: only along the row.
        r = read_grid(grid(z, {"SPY", "TLT"}, {"$90", "$100", "$110"}));
        NEAR(std::abs(r.step.change()), 2, 0);
        QCOMPARE(r.step.from.row, r.step.to.row);
        QVERIFY(!read_grid(grid(z, {"SPY", "TLT"}, {"A", "B", "C"})).step.valid());
        // From the earlier to the later date, whatever the order of the rows.
        r = read_grid(grid({{5, 5}, {1, 2}}, {"2026-12-24", "2026-12-23"}, {"A", "B"}));
        NEAR(r.step.change(), 4, 0);
        QCOMPARE(r.step.from.row, 1);
    }

    void along_the_axes() {
        // Smiles that dip near $100, one row that falls; expiries shorten the smile.
        const Reading r =
            read_grid(grid({{40, 28, 20, 24, 30}, {34, 25, 19, 21, 25}, {30, 27, 25, 22, 20}, {28, 22, 18, 20, 23}},
                           {"7D", "14D", "30D", "90D"}, {"$80", "$90", "$100", "$110", "$120"}));
        QCOMPARE(r.across.lines, 4);
        QCOMPARE(r.across.common, Shape::Dip);
        QCOMPARE(r.across.with_common, 3);
        QCOMPARE(r.across.turn, 2);
        QCOMPARE(r.across.shapes.at(2), Shape::Falls);
        QCOMPARE(r.down.lines, 5);
        QCOMPARE(r.down.shapes.at(0), Shape::Falls);
        // Newest first: read from the oldest on.
        const Reading d = read_grid(
            grid({{4.3, 4.4}, {4.1, 4.2}, {3.9, 4.0}}, {"2026-12-24", "2026-12-23", "2026-12-22"}, {"2Y", "10Y"}));
        QCOMPARE(d.down.common, Shape::Rises);
        QCOMPARE(d.across.common, Shape::Rises);
        // Things have no order.
        const Reading t = read_grid(grid({{1, 2, 3}, {3, 2, 1}}, {"CL", "NG"}, {"M1", "M2", "M3"}));
        QCOMPARE(t.down.lines, 0);
        QCOMPARE(t.across.shapes, (QVector<Shape>{Shape::Rises, Shape::Falls}));
        QCOMPARE(t.across.with_common, 1);
    }

    void which_axis_matters() {
        const Reading r = read_grid(grid({{1, 2, 4, 9}, {2, 2.5, 6, 11}, {0.5, 3, 5, 14}}));
        NEAR(r.by_rows, 0.03070175438596491, 1e-12);
        NEAR(r.by_columns, 0.9181286549707603, 1e-12);
        QVERIFY(std::isnan(read_grid(grid({{1, 2, 4}, {2, kNo, 6}, {0.5, 3, 5}})).by_rows)); // a hole
        QVERIFY(std::isnan(read_grid(grid({{1, 2, 4}, {2, 3, 6}})).by_rows));                // too small
        QVERIFY(std::isnan(read_grid(grid({{2, 2, 2}, {2, 2, 2}, {2, 2, 2}})).by_rows));     // nothing varies
    }

    void a_cell_that_sticks_out() {
        QVector<QVector<double>> plane;
        for (int r = 0; r < 5; ++r) {
            plane.append(QVector<double>());
            for (int c = 0; c < 6; ++c)
                plane[r].append(20 + 0.5 * r + 0.8 * c);
        }
        const QStringList rows{"7D", "14D", "30D", "60D", "90D"};
        const QStringList columns{"$80", "$90", "$100", "$110", "$120", "$130"};
        QVERIFY(!read_grid(grid(plane, rows, columns)).odd.valid());
        plane[2][3] = 55;
        const Reading r = read_grid(grid(plane, rows, columns));
        QVERIFY(r.odd.valid());
        QCOMPARE(r.odd.row, 2);
        QCOMPARE(r.odd.column, 3);
        NEAR(r.odd_expected, 20 + 0.5 * 2 + 0.8 * 3, 1e-9);
        QVERIFY(!read_grid(grid(plane, {"A", "B", "C", "D", "E"}, columns)).odd.valid()); // neighbours by chance
        // The bottom of a smile is a shape, not a mistake.
        const Reading s =
            read_grid(grid({{45, 30, 18, 30, 44}, {38, 27, 17, 26, 37}, {32, 24, 17, 24, 31}, {28, 22, 17, 22, 27}},
                           {"7D", "14D", "30D", "60D"}, {"$80", "$90", "$100", "$110", "$120"}));
        QVERIFY(!s.odd.valid());
    }

    void the_line_in_the_middle() {
        const Grid g = grid({{1, 9, 4}, {3, kNo, 8}, {2, 5, 6}});
        QCOMPARE(median_row(g), (QVector<double>{2, 7, 6}));
        QCOMPARE(median_column(g), (QVector<double>{4, 5.5, 5}));
        QVERIFY(median_row({}).isEmpty());
    }

    void odd_input() {
        const Reading none = read_grid({});
        QCOMPARE(none.cells, 0);
        QVERIFY(!none.highest.valid() && !none.lowest.valid() && !none.step.valid() && !none.odd.valid());
        QVERIFY(std::isnan(none.median));
        const Reading blank = read_grid(grid({{kNo, kNo}, {kNo, kNo}}, {"1D", "2D"}, {"1M", "2M"}));
        QCOMPARE(blank.cells, 4);
        QCOMPARE(blank.filled, 0);
        QVERIFY(!blank.highest.valid());
        QCOMPARE(blank.across.common, Shape::Unknown);
        const Reading one = read_grid(grid({{7}}, {"1D"}, {"1M"}));
        QCOMPARE(one.highest.row, 0);
        NEAR(one.median, 7, 0);
        // Rows of different length: what is not there is missing.
        const Reading jagged = read_grid(grid({{1, 2, 3}, {4}}, {"1D", "2D"}, {"1M", "2M", "3M"}));
        QCOMPARE(jagged.cells, 6);
        QCOMPARE(jagged.filled, 4);
        NEAR(jagged.highest.value, 4, 0);
        const double inf = std::numeric_limits<double>::infinity();
        QCOMPARE(read_grid(grid({{inf, 1}, {-inf, 2}})).filled, 2);
    }
};

QTEST_APPLESS_MAIN(TstGridReading)
#include "tst_grid_reading.moc"
