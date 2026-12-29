// tst_macro_rules — three header-only rules of the data screens:
//   * services/maritime/FleetSpeed.h: ships lying still are counted, not averaged.
//   * screens/data_sources/TableChart.h: which column is the time axis, which figure is charted, and which
//     rows of a long table (country, year, value) belong to one line.
//   * screens/asia_markets/ResultColumns.h: which columns of an AkShare table are moves (signed, coloured).
// The table shapes are those of the bundled connectors, the headers those of the akshare functions.

#include "screens/asia_markets/ResultColumns.h"
#include "screens/data_sources/TableChart.h"
#include "services/maritime/FleetSpeed.h"

#include <QDate>
#include <QDateTime>
#include <QTest>

#include <cmath>
#include <limits>

namespace al = fincept::screens::asia_links;
namespace ds = fincept::services::datasources;
namespace tc = fincept::screens::datasources::table_chart;
using al::ColumnKind;
using ds::ColumnType;
using fincept::services::maritime::FleetSpeed;

namespace {

ds::DataTable table(const QStringList& columns, const QVector<ColumnType>& types, const QVector<QJsonArray>& rows) {
    ds::DataTable t;
    t.columns = columns;
    t.types = types;
    t.rows = rows;
    return t;
}

QVector<int> every_row(const ds::DataTable& t) {
    QVector<int> out;
    for (int r = 0; r < t.row_count(); ++r)
        out.append(r);
    return out;
}

double midnight(int y, int m, int d) {
    return static_cast<double>(QDate(y, m, d).startOfDay().toMSecsSinceEpoch());
}

QVector<double> figures(const tc::Group& g) {
    QVector<double> out;
    for (const QPointF& p : g.points)
        out.append(p.y());
    return out;
}

ColumnKind kind(const char* header) {
    return al::column_kind(QString::fromUtf8(header));
}

} // namespace

class TstMacroRules : public QObject {
    Q_OBJECT
  private slots:
    // ── FleetSpeed ──────────────────────────────────────────────────────────
    void no_ship_has_no_average_speed() {
        const FleetSpeed f;
        QCOMPARE(f.reports, 0);
        QVERIFY(!f.any_under_way());
        QCOMPARE(f.average(), 0.0);
    }
    void ships_at_berth_are_counted_but_not_averaged() {
        FleetSpeed f;
        for (const double knots : {0.0, 0.2, 0.5})
            f.add(knots);
        QCOMPARE(f.reports, 3);
        QVERIFY(!f.any_under_way());
        for (const double knots : {12.0, 18.0})
            f.add(knots);
        QCOMPARE(f.reports, 5);
        QCOMPARE(f.under_way, 2);
        QCOMPARE(f.average(), 15.0);
        QCOMPARE(f.fastest, 18.0);
    }
    void a_missing_speed_is_no_report() {
        FleetSpeed f;
        f.add(std::numeric_limits<double>::quiet_NaN());
        f.add(std::numeric_limits<double>::infinity());
        QCOMPARE(f.reports, 0);
        QCOMPARE(f.fastest, 0.0);
    }

    // ── TableChart: dates ───────────────────────────────────────────────────
    void a_bare_number_is_a_date_only_below_a_period_header() {
        QCOMPARE(tc::time_ms(2024, true), midnight(2024, 1, 1));
        QCOMPARE(tc::time_ms(QStringLiteral("2024"), true), midnight(2024, 1, 1));
        QCOMPARE(tc::time_ms(202411, true), midnight(2024, 11, 1));
        QCOMPARE(tc::time_ms(QStringLiteral("202411"), true), midnight(2024, 11, 1));
        QCOMPARE(tc::time_ms(20241105, true), midnight(2024, 11, 5));
        QCOMPARE(tc::time_ms(QStringLiteral("20241105"), true), midnight(2024, 11, 5));
        QVERIFY(std::isnan(tc::time_ms(2024, false)));
        QVERIFY(std::isnan(tc::time_ms(QStringLiteral("2024"), false)));
        QVERIFY(tc::names_a_period(QStringLiteral("popyear")));
        QVERIFY(tc::names_a_period(QStringLiteral("TIME_PERIOD")));
        QVERIFY(!tc::names_a_period(QStringLiteral("population")));
    }
    void no_date_is_made_up() {
        const double huge = std::numeric_limits<double>::max();
        for (const QJsonValue& v : {QJsonValue(202413), QJsonValue(20240230), QJsonValue(-5), QJsonValue(0),
                                    QJsonValue(1499), QJsonValue(2024.5), QJsonValue(QStringLiteral("n/a")),
                                    QJsonValue(QString()), QJsonValue(QJsonValue::Null)})
            QVERIFY2(std::isnan(tc::time_ms(v, true)), qPrintable(v.toVariant().toString()));
        QVERIFY(std::isnan(tc::time_ms(std::numeric_limits<double>::quiet_NaN(), true)));
        QCOMPARE(tc::time_ms(huge, true), huge); // left to the caller: an epoch no table holds
    }
    void timestamps_and_quarters_are_read() {
        QCOMPARE(tc::time_ms(1704067200, false), 1704067200000.0);
        QCOMPARE(tc::time_ms(1704067200000.0, false), 1704067200000.0);
        QCOMPARE(tc::time_ms(QStringLiteral("2024-01-01T00:00:00Z"), false), 1704067200000.0);
        QCOMPARE(tc::time_ms(QStringLiteral("1955-Q1"), true), midnight(1955, 1, 1));
        QCOMPARE(tc::time_ms(QStringLiteral("2026-12-24"), true), midnight(2026, 12, 24));
    }

    // ── TableChart: columns ─────────────────────────────────────────────────
    void the_axis_is_the_period_the_row_is_about() {
        // One release date for every row, and the quarters the figures belong to.
        const ds::DataTable released =
            table({"release_date", "quarter", "value"}, {ColumnType::Date, ColumnType::String, ColumnType::Number},
                  {{"2026-12-22", "2026-Q2", 1.0}, {"2026-12-22", "2026-Q3", 2.0}});
        QCOMPARE(tc::time_column(released), 1);
        // A constant "date" beside a year that runs.
        const ds::DataTable population =
            table({"date", "popyear", "total"}, {ColumnType::Date, ColumnType::Integer, ColumnType::Integer},
                  {{"2026-12-28", 2024, 100}, {"2026-12-28", 2025, 101}});
        QCOMPARE(tc::time_column(population), 1);
        const ds::DataTable quotes =
            table({"name", "price"}, {ColumnType::String, ColumnType::Number}, {{"Gold", 3821.0}, {"Silver", 41.0}});
        QCOMPARE(tc::time_column(quotes), -1);
        QCOMPARE(tc::time_column(ds::DataTable()), -1);
    }
    void a_year_is_no_figure_and_a_code_is_not_charted_first() {
        const ds::DataTable t =
            table({"year", "country_code", "population", "gdp"},
                  {ColumnType::Integer, ColumnType::Integer, ColumnType::Integer, ColumnType::Number},
                  {{2024, 356, 1450, 3.9}, {2025, 356, 1463, 4.2}});
        const QVector<int> figures_at = tc::value_columns(t, 0);
        QVERIFY(!figures_at.contains(0));
        QCOMPARE(t.columns.at(tc::default_value_column(t, figures_at)), QStringLiteral("population"));
        const ds::DataTable bars =
            table({"DATE", "OPEN", "HIGH", "LOW", "CLOSE"},
                  {ColumnType::Date, ColumnType::Number, ColumnType::Number, ColumnType::Number, ColumnType::Number},
                  {{"2026-12-23", 15.0, 16.0, 14.0, 15.5}, {"2026-12-24", 15.5, 16.1, 15.2, 15.7}});
        QCOMPARE(tc::default_value_column(bars, tc::value_columns(bars, 0)), 4);
        QCOMPARE(tc::default_value_column(bars, {}), -1);
    }

    // ── TableChart: one line per series ─────────────────────────────────────
    void one_figure_per_date_is_one_line() {
        const ds::DataTable t =
            table({"date", "status", "value"}, {ColumnType::Date, ColumnType::String, ColumnType::Number},
                  {{"2026-09-01", "final", 1.0}, {"2026-10-01", "final", 2.0}, {"2026-11-01", "preliminary", 3.0}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 0, 2);
        QCOMPARE(g.groups.size(), 1);
        QVERIFY(g.keys.isEmpty() && !g.ambiguous && g.groups.first().name.isEmpty());
        QCOMPARE(figures(g.groups.first()), (QVector<double>{1.0, 2.0, 3.0}));
        QCOMPARE(g.longest(), 3);
    }
    void a_long_table_gives_each_country_its_line() {
        const ds::DataTable t =
            table({"country", "iso3", "year", "value", "unit"},
                  {ColumnType::String, ColumnType::String, ColumnType::Integer, ColumnType::Number, ColumnType::String},
                  {{"India", "IND", 2024, 6.5, "%"},
                   {"India", "IND", 2025, 7.8, "%"},
                   {"Germany", "DEU", 2024, -0.2, "%"},
                   {"Germany", "DEU", 2025, 0.3, "%"}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 2, 3);
        QCOMPARE(g.keys, QStringList{QStringLiteral("country")}); // in words, not by its code
        QCOMPARE(g.groups.size(), 2);
        QCOMPARE(g.groups.at(0).name, QStringLiteral("India"));
        QCOMPARE(g.groups.at(0).unit, QStringLiteral("%"));
        QCOMPARE(figures(g.groups.at(1)), (QVector<double>{-0.2, 0.3}));
        // The row filter leaves one country: one line without a name.
        const tc::Grouping one = tc::group_rows(t, {2, 3}, 2, 3);
        QCOMPARE(one.groups.size(), 1);
        QVERIFY(one.groups.first().name.isEmpty());
    }
    void two_countries_are_two_lines_even_when_no_date_repeats() {
        const ds::DataTable t =
            table({"country", "year", "depth"}, {ColumnType::String, ColumnType::Integer, ColumnType::Number},
                  {{"India", 2020, 1.0}, {"India", 2021, 2.0}, {"Germany", 2022, 9.0}, {"Germany", 2023, 8.0}});
        QCOMPARE(tc::group_rows(t, every_row(t), 1, 2).groups.size(), 2);
    }
    void a_number_per_row_does_not_name_a_series() {
        const ds::DataTable t = table({"id", "date", "market", "open_interest"},
                                      {ColumnType::String, ColumnType::Date, ColumnType::String, ColumnType::Integer},
                                      {{"a1", "2026-12-14", "GOLD", 520},
                                       {"a2", "2026-12-14", "SILVER", 130},
                                       {"a3", "2026-12-21", "GOLD", 533},
                                       {"a4", "2026-12-21", "SILVER", 128}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 1, 3);
        QCOMPARE(g.keys, QStringList{QStringLiteral("market")});
        QCOMPARE(figures(g.groups.at(0)), (QVector<double>{520.0, 533.0}));
    }
    void a_series_told_apart_by_two_columns() {
        const ds::DataTable t =
            table({"region", "technology", "year", "source", "value"},
                  {ColumnType::String, ColumnType::String, ColumnType::Integer, ColumnType::String, ColumnType::Number},
                  {{"Asia", "Solar", 2024, "IRENA", 1.0},
                   {"Asia", "Wind", 2024, "IRENA", 2.0},
                   {"Europe", "Solar", 2024, "IRENA", 3.0},
                   {"Europe", "Wind", 2024, "IRENA", 4.0},
                   {"Asia", "Solar", 2025, "IRENA", 5.0}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 2, 4);
        QCOMPARE(g.keys, (QStringList{QStringLiteral("region"), QStringLiteral("technology")}));
        QCOMPARE(g.groups.size(), 4);
        QCOMPARE(g.groups.at(0).name, QStringLiteral("Asia · Solar"));
        QCOMPARE(figures(g.groups.at(0)), (QVector<double>{1.0, 5.0}));
    }
    void two_figures_for_a_date_without_a_reason_are_not_drawn() {
        const ds::DataTable t = table({"date", "value"}, {ColumnType::Date, ColumnType::Number},
                                      {{"2026-12-23", 1.0}, {"2026-12-23", 5.0}, {"2026-12-24", 2.0}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 0, 1);
        QVERIFY(g.ambiguous);
        QVERIFY(g.groups.isEmpty());
        // The same figure sent twice contradicts nothing.
        const ds::DataTable twice = table({"date", "value"}, {ColumnType::Date, ColumnType::Number},
                                          {{"2026-12-23", 1.0}, {"2026-12-23", 1.0}, {"2026-12-24", 2.0}});
        QCOMPARE(tc::group_rows(twice, every_row(twice), 0, 1).groups.size(), 1);
    }
    void rows_without_a_date_or_a_figure_are_left_out() {
        const ds::DataTable t = table({"date", "value"}, {ColumnType::Date, ColumnType::Number},
                                      {{"2026-12-22", 1.0},
                                       {QJsonValue(QJsonValue::Null), 2.0},
                                       {"2026-12-23", QJsonValue(QJsonValue::Null)},
                                       {"2026-12-24", 0.0},
                                       {"2026-12-25", -4.0}});
        const tc::Grouping g = tc::group_rows(t, every_row(t), 0, 1);
        QCOMPARE(figures(g.groups.first()), (QVector<double>{1.0, 0.0, -4.0}));
        const ds::DataTable none = table({"date", "value"}, {ColumnType::Date, ColumnType::Number}, {});
        QVERIFY(tc::group_rows(none, {}, 0, 1).groups.isEmpty());
        QCOMPARE(tc::group_rows(none, {}, 0, 1).longest(), 0);
    }

    // ── ResultColumns: what is a move ───────────────────────────────────────
    void a_ratio_is_no_gain() {
        for (const char* h :
             {"资产负债率", "销售毛利率", "股息率TTM(%)", "隐含波动率(%)", "持股比例", "占总股本比例", "振幅", "换手率",
              "市净率", "折溢价率", "主力合约基差(%)", "diff", "pct_of_float", "最新价"})
            QVERIFY2(kind(h) == ColumnKind::Figure, h);
    }
    void changes_growth_and_flows_are_moves() {
        for (const char* h : {"涨跌幅",
                              "涨跌额",
                              "年初至今涨跌幅",
                              "近1年",
                              "近6月",
                              "今年来",
                              "成立来",
                              "60日涨跌幅",
                              "涨速",
                              "全国-同比增长",
                              "新增存款-环比",
                              "日增长率",
                              "主力净流入-净占比",
                              "成交净买额",
                              "12个月收益率",
                              "累计收益率",
                              "公告日后涨跌幅-10个交易日",
                              "上榜后5日",
                              "changepercent",
                              "chg_rate",
                              "vol_chg",
                              "ytd_change",
                              "BoxOfficeMoM",
                              "营业收入增长率-25E"})
            QVERIFY2(kind(h) == ColumnKind::Move, h);
    }
    void words_of_a_move_that_mean_something_else() {
        for (const char* h : {"涨停价", "涨跌停板幅度", "最小变动价位", "变动后持股数", "变动前持股数", "同比指数",
                              "募集资金净额", "变动原因", "是否净流入", "contract_min_change", "exchange", "1年",
                              "中国国债收益率10年", "7日年化收益率", "年化收益率-7日", "时间价值"})
            QVERIFY2(kind(h) == ColumnKind::Figure, h);
    }
    void codes_ranks_and_dates_are_labels() {
        for (const char* h :
             {"代码",   "股票代码", "序号", "日期",        "交易日",      "除息日", "变动日期",
              "报告期", "年份",     "年度", "月份",        "季度",        "排名",   "营业收入同比增长率排名",
              "名次",   "symbol",   "date", "REPORT_DATE", "publishDate", "docId",  "year",
              "rank"})
            QVERIFY2(kind(h) == ColumnKind::Label, h);
        // A header that only contains such a word is none.
        for (const char* h : {"bid", "bid_volume", "剩余年限", "期末净资产", "yearly_high"})
            QVERIFY2(kind(h) != ColumnKind::Label, h);
    }
    void a_bare_amount_is_a_move_only_where_the_column_is_signed() {
        QVERIFY(kind("变动股数") == ColumnKind::MoveIfSigned);
        QVERIFY(kind("持股市值变化-5日") == ColumnKind::MoveIfSigned);
        const QString column = QStringLiteral("shares");
        const auto rows = [&column](std::initializer_list<QJsonValue> cells) {
            QVector<QJsonObject> out;
            for (const QJsonValue& c : cells)
                out.append(QJsonObject{{column, c}});
            return out;
        };
        QVERIFY(!al::has_negative(rows({5, 0, 12}), column));
        QVERIFY(!al::has_negative(rows({}), column));
        QVERIFY(!al::has_negative(rows({QJsonValue(QJsonValue::Null), QStringLiteral("-")}), column));
        QVERIFY(al::has_negative(rows({5, -3}), column));
        QVERIFY(al::has_negative(rows({QStringLiteral("5"), QStringLiteral("-0.4%")}), column));
    }
    void numbers_written_as_text_are_read_with_their_unit() {
        double d = 0;
        QVERIFY(al::cell_number(QStringLiteral("-3.20%"), &d));
        QCOMPARE(d, -3.2);
        QVERIFY(al::cell_number(QStringLiteral(" 12.5 "), &d));
        QCOMPARE(d, 12.5);
        QVERIFY(al::cell_number(QString::fromUtf8("1.25亿"), &d));
        QCOMPARE(d, 1.25e8);
        QVERIFY(al::cell_number(QString::fromUtf8("-3056.4万"), &d));
        QCOMPARE(d, -30564000.0);
        QVERIFY(al::cell_number(QString::fromUtf8("2.5万亿"), &d));
        QCOMPARE(d, 2.5e12);
        for (const char* text : {"", "-", "%", "亿", "万", "平安银行", "3/5", "2026-12-24"})
            QVERIFY2(!al::cell_number(QString::fromUtf8(text), &d), text);
    }
};

QTEST_GUILESS_MAIN(TstMacroRules)
#include "tst_macro_rules.moc"
