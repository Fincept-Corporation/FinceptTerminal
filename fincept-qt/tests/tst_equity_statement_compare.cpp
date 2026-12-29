// Unit tests for src/screens/equity_research/EquityStatementCompare: which periods of two companies
// are set side by side, and how their lines are merged.

#include "screens/equity_research/EquityStatementCompare.h"

#include <QTest>

#include <cmath>

using namespace fincept::screens;
using fin_model::kNaN;

namespace {

using Pairs = QVector<QPair<int, int>>;

QVector<QDate> tsc_days(std::initializer_list<const char*> days) {
    QVector<QDate> out;
    for (const char* d : days)
        out << QDate::fromString(QLatin1String(d), Qt::ISODate);
    return out;
}

fin_model::Row tsc_row(const char* id, const QVector<double>& values, fin_model::Kind kind = fin_model::Kind::Amount) {
    fin_model::Row r;
    r.id = r.label = QLatin1String(id);
    r.level = 1;
    r.kind = kind;
    r.values = values;
    return r;
}

fin_model::Row tsc_heading(const char* id) {
    auto r = tsc_row(id, {}, fin_model::Kind::Heading);
    r.level = 0;
    return r;
}

fin_model::Table tsc_table(std::initializer_list<const char*> ends, const QVector<fin_model::Row>& rows) {
    fin_model::Table t;
    for (const QDate& end : tsc_days(ends)) {
        fin_model::Column c;
        c.end = end;
        c.label = QStringLiteral("FY%1").arg(end.year());
        t.columns << c;
    }
    t.rows = rows;
    return t;
}

bool tsc_same(const QVector<double>& a, const QVector<double>& b) {
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (!((std::isnan(a[i]) && std::isnan(b[i])) || a[i] == b[i]))
            return false;
    return true;
}

} // namespace

class TestEquityStatementCompare : public QObject {
    Q_OBJECT
  private slots:
    void the_same_years() {
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2024-12-31", "2025-12-31"}),
                                           tsc_days({"2024-12-28", "2025-12-27"}), 186),
                 (Pairs{{0, 0}, {1, 1}}));
        QVERIFY(fin_compare::pair_periods({}, {}, 186).isEmpty());
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2025-12-31"}), {}, 186), (Pairs{{0, -1}}));
    }

    void fiscal_years_that_end_in_other_months() {
        // September and June: the June year ends three months before.
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2023-09-30", "2024-09-28", "2025-09-27"}),
                                           tsc_days({"2023-06-30", "2024-06-30", "2025-06-30"}), 186),
                 (Pairs{{0, 0}, {1, 1}, {2, 2}}));
        // December and June are half a year apart: one step for all pairs, the odd ones alone.
        const Pairs p = fin_compare::pair_periods(tsc_days({"2023-12-31", "2024-12-31", "2025-12-31"}),
                                                  tsc_days({"2023-06-30", "2024-06-30", "2025-06-30"}), 186);
        QCOMPARE(p, (Pairs{{-1, 0}, {0, 1}, {1, 2}, {2, -1}}));
    }

    void one_has_reported_a_quarter_more() {
        // Without the mutual rule March would take December and push every pair out of step.
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2025-09-30", "2025-12-31", "2026-03-31"}),
                                           tsc_days({"2025-09-30", "2025-12-31"}), 186),
                 (Pairs{{0, 0}, {1, 1}, {2, -1}}));
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2025-09-30", "2025-12-31"}),
                                           tsc_days({"2025-10-31", "2026-01-31", "2026-04-30"}), 46),
                 (Pairs{{0, 0}, {1, 1}, {-1, 2}}));
        // Too far apart to be the same quarter.
        QCOMPARE(fin_compare::pair_periods(tsc_days({"2025-09-30"}), tsc_days({"2025-11-30"}), 46),
                 (Pairs{{0, -1}, {-1, 0}}));
    }

    void lines_are_merged_in_order() {
        const auto a =
            tsc_table({"2024-12-31", "2025-12-31"},
                      {tsc_heading("REVENUE"), tsc_row("Total Revenue", {100, 110}), tsc_row("Gross Profit", {40, 45}),
                       tsc_heading("SHARES"), tsc_row("Diluted EPS", {1, 2}, fin_model::Kind::PerShare),
                       tsc_heading("OTHER"), tsc_row("Nothing", {kNaN, kNaN})});
        const auto b = tsc_table({"2024-12-31", "2025-12-31"},
                                 {tsc_heading("REVENUE"), tsc_row("Interest Income", {7, 8}),
                                  tsc_row("Total Revenue", {200, 210}), tsc_row("Provision", {5, 6}),
                                  tsc_heading("SHARES"), tsc_row("Average Shares", {50, 51}, fin_model::Kind::Shares)});
        auto c = fin_compare::statements(a, b, fin_model::View::AsReported, 186, 4);
        QStringList labels;
        for (const auto& l : c.lines)
            labels << l.label;
        QCOMPARE(labels, (QStringList{QStringLiteral("REVENUE"), QStringLiteral("Interest Income"),
                                      QStringLiteral("Total Revenue"), QStringLiteral("Provision"),
                                      QStringLiteral("Gross Profit"), QStringLiteral("SHARES"),
                                      QStringLiteral("Average Shares"), QStringLiteral("Diluted EPS")}));
        QVERIFY(tsc_same(c.lines[2].first, {100, 110}) && tsc_same(c.lines[2].second, {200, 210}));
        QVERIFY(tsc_same(c.lines[1].first, {kNaN, kNaN}) && tsc_same(c.lines[1].second, {7, 8}));
        QVERIFY(tsc_same(c.lines[4].second, {kNaN, kNaN}));
        QVERIFY(c.lines[2].unit == fin_an::Unit::Money && c.lines[6].unit == fin_an::Unit::Shares &&
                c.lines[7].unit == fin_an::Unit::PerShare);

        fin_compare::convert_second(c, 0.5); // amounts and per share, not the number of shares
        QVERIFY(tsc_same(c.lines[2].first, {100, 110}) && tsc_same(c.lines[2].second, {100, 105}));
        QVERIFY(tsc_same(c.lines[6].second, {50, 51}));
    }

    void the_latest_periods_and_their_units() {
        const auto a = tsc_table(
            {"2022-12-31", "2023-12-31", "2024-12-31", "2025-12-31"},
            {tsc_row("Total Revenue", {1, 1, 1, 1}), tsc_row("Diluted EPS", {1, 2, 3, 4}, fin_model::Kind::PerShare)});
        const auto b = tsc_table({"2024-12-31"}, {tsc_row("Total Revenue", {1})});
        const auto c = fin_compare::statements(a, b, fin_model::View::CommonSize, 186, 2);
        QCOMPARE(c.periods.size(), 2);
        QCOMPARE(c.periods[0].first_label, QStringLiteral("FY2024"));
        QCOMPARE(c.periods[0].second_label, QStringLiteral("FY2024"));
        QVERIFY(!c.periods[1].second_end.isValid() && c.periods[1].second_label.isEmpty());
        QVERIFY(tsc_same(c.lines[0].second, {1, kNaN}));
        QVERIFY(c.lines[0].unit == fin_an::Unit::Percent && c.lines[1].unit == fin_an::Unit::PerShare);
        const auto g = fin_compare::statements(a, b, fin_model::View::Growth, 186, 2);
        QVERIFY(g.lines[1].unit == fin_an::Unit::Percent); // a growth rate, whatever grew
    }

    void ratio_families() {
        const auto metric = [](const char* family, const char* id, const QVector<double>& v, fin_an::Unit unit) {
            fin_an::Metric m;
            m.family = QLatin1String(family);
            m.id = m.label = QLatin1String(id);
            m.unit = unit;
            m.s.v = v;
            return m;
        };
        fin_an::Analysis a, b;
        fin_an::PeriodInfo year;
        year.end = QDate(2025, 12, 31);
        year.label = QStringLiteral("FY2025");
        a.periods = b.periods = {year};
        a.metrics = {metric("PROFITABILITY", "net_margin", {0.2}, fin_an::Unit::Percent),
                     metric("EFFICIENCY", "dso", {40}, fin_an::Unit::Days),
                     metric("BANKS", "nim", {kNaN}, fin_an::Unit::Percent)};
        b.metrics = {metric("PROFITABILITY", "net_margin", {0.3}, fin_an::Unit::Percent),
                     metric("BANKS", "nim", {kNaN}, fin_an::Unit::Percent)};
        a.metrics[0].s.note = {QStringLiteral("operating revenue")};
        const auto c = fin_compare::ratios(a, b, 186, 4);
        QCOMPARE(c.lines.size(), 4); // two headings, two ratios; nobody has the third
        QVERIFY(c.lines[0].heading && c.lines[2].heading);
        QVERIFY(tsc_same(c.lines[1].first, {0.2}) && tsc_same(c.lines[1].second, {0.3}));
        QVERIFY(tsc_same(c.lines[3].second, {kNaN}));
        // What a figure rests on goes with it, for the company it belongs to.
        QCOMPARE(c.lines[1].first_notes, QVector<QString>{QStringLiteral("operating revenue")});
        QCOMPARE(c.lines[1].second_notes, QVector<QString>{QString()});
        QVERIFY(c.lines[3].unit == fin_an::Unit::Days);
    }
};

QTEST_GUILESS_MAIN(TestEquityStatementCompare)
#include "tst_equity_statement_compare.moc"
