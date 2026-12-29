// AkSnapshot: which column is what, what is a snapshot at all, and what is worth saying about it.
// Headers are those AkShare returns.

#include "services/akshare/AkSnapshot.h"

#include <QJsonObject>
#include <QtTest>

#include <cmath>

using namespace fincept::services::akshare;
using Kind = SnapshotFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

QStringList utf(std::initializer_list<const char*> names) {
    QStringList out;
    for (const char* n : names)
        out.append(QString::fromUtf8(n));
    return out;
}

QJsonObject row(const QStringList& columns, const QJsonArray& cells) {
    QJsonObject o;
    for (int i = 0; i < columns.size(); ++i)
        o.insert(columns.at(i), cells.at(i));
    return o;
}

const SnapshotFact* find(const QVector<SnapshotFact>& facts, Kind kind) {
    for (const SnapshotFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstAkSnapshot : public QObject {
    Q_OBJECT
  private slots:
    void finds_the_columns_of_a_stock_table() {
        const QStringList h =
            utf({"序号",   "代码",   "名称",     "最新价", "涨跌幅",    "涨跌额",     "成交量",        "成交额",
                 "振幅",   "最高",   "最低",     "今开",   "昨收",      "量比",       "换手率",        "市盈率-动态",
                 "市净率", "总市值", "流通市值", "涨速",   "5分钟涨跌", "60日涨跌幅", "年初至今涨跌幅"});
        const SnapshotColumns c = snapshot_columns(h);
        QCOMPARE(c.code, 1);
        QCOMPARE(c.name, 2);
        QCOMPARE(c.last, 3);
        QCOMPARE(c.change, 4);
        QCOMPARE(c.money_traded, 7);
        QCOMPARE(c.high, 9);
        QCOMPARE(c.low, 10);
        QCOMPARE(c.volume_ratio, 13);
        QCOMPARE(c.market_value, 17);
        QCOMPARE(c.flow, -1);
    }

    void finds_the_columns_of_sector_tables() {
        const SnapshotColumns flow =
            snapshot_columns(utf({"序号", "行业", "行业指数", "行业-涨跌幅", "流入资金", "流出资金", "净额", "公司家数",
                                  "领涨股", "领涨股-涨跌幅", "当前价"}));
        QCOMPARE(flow.name, 1);
        QCOMPARE(flow.change, 3); // not the best share's
        QCOMPARE(flow.flow, 6);
        const SnapshotColumns board =
            snapshot_columns(utf({"序号", "板块", "涨跌幅", "总成交量", "总成交额", "净流入", "上涨家数", "下跌家数",
                                  "均价", "领涨股", "领涨股-涨跌幅"}));
        QCOMPARE(board.name, 1);
        QCOMPARE(board.change, 2);
        QCOMPARE(board.money_traded, 4);
        QCOMPARE(board.flow, 5);
        QCOMPARE(board.rising, 6);
        QCOMPARE(board.falling, 7);
        const SnapshotColumns ranked =
            snapshot_columns(utf({"序号", "代码", "名称", "最新价", "今日涨跌幅", "今日主力净流入-净额"}));
        QCOMPARE(ranked.change, 4);
        QCOMPARE(ranked.flow, 5);
        QCOMPARE(snapshot_columns(utf({"序号", "行业", "公司家数", "行业指数", "阶段涨跌幅", "净额"})).change, 4);
        QCOMPARE(snapshot_columns(utf({"代码", "60日涨跌幅", "年初至今涨跌幅"})).change, -1);
        QCOMPARE(snapshot_columns(utf({"symbol", "name", "trade", "changepercent", "涨跌幅(%)"})).change, 4);
        QCOMPARE(snapshot_columns(utf({"symbol", "changepercent"})).change, 1);
    }

    void reads_numbers_and_their_units() {
        NEAR(snapshot_number(12.5), 12.5, 0);
        NEAR(snapshot_number(QStringLiteral(" 1,234.5 ")), 1234.5, 0);
        NEAR(snapshot_number(QStringLiteral("-0.52%")), -0.52, 0);
        NEAR(snapshot_number(QString::fromUtf8("12.3亿")), 1.23e9, 1e-3);
        NEAR(snapshot_number(QString::fromUtf8("-85万")), -850000, 1e-9);
        NEAR(snapshot_number(QString::fromUtf8("1.5万亿")), 1.5e12, 1e-3);
        QVERIFY(std::isnan(snapshot_number(QStringLiteral("-"))));
        QVERIFY(std::isnan(snapshot_number(QString())));
        QVERIFY(std::isnan(snapshot_number(QJsonValue::Null)));
        QVERIFY(std::isnan(snapshot_number(true)));
    }

    void sums_up_a_table() {
        const QStringList h = utf({"代码", "名称", "最新价", "涨跌幅", "最高", "最低", "总市值"});
        QJsonArray rows;
        // Nine small names fall by 1 %, one giant rises by 3 %; one is suspended.
        for (int i = 0; i < 9; ++i)
            rows.append(row(h, {QString::number(600000 + i), QStringLiteral("S%1").arg(i), 10.1, -1.0, 11, 10, 100.0}));
        rows.append(row(h, {"600519", "Giant", 10.9, "3.00", 11, 10, "1,100"}));
        rows.append(row(h, {"600999", "Suspended", 5, "-", "-", "-", 70}));
        const Snapshot s = read_snapshot(rows, h);
        QVERIFY(s.usable);
        QCOMPARE(s.rows.size(), 10);
        QCOMPARE(s.without_move, 1);
        QCOMPARE(s.up, 1);
        QCOMPARE(s.down, 9);
        NEAR(s.share_down(), 90, 1e-12);
        NEAR(s.median, -1, 1e-12);
        QCOMPARE(s.size, Snapshot::Size::MarketValue);
        NEAR(s.weighted, (9 * 100 * -1.0 + 1100 * 3) / 2000, 1e-12); // = 1.2: the sum rises
        NEAR(s.top_ten, 100, 1e-9);
        NEAR(s.rows.last().day_place, 90, 1e-9);
        QCOMPARE(s.near_high, 1);
        QCOMPARE(s.near_low, 9);
        const auto facts = snapshot_facts(s);
        QCOMPARE(facts.first().kind, Kind::BroadFall);
        NEAR(facts.first().a, 90, 1e-12);
        QCOMPARE(facts.first().n, 9);
        const SnapshotFact* lead = find(facts, Kind::LargeLead);
        QVERIFY(lead);
        NEAR(lead->a, 1.2, 1e-12);
        NEAR(lead->b, -1, 1e-12);

        const Snapshot overlapping = read_snapshot(rows, h, false);
        QVERIFY(!snapshot_sizes_add_up("stock_zh_index_spot_sina"));
        QVERIFY(!snapshot_sizes_add_up("stock_board_concept_name_em"));
        QVERIFY(snapshot_sizes_add_up("stock_zh_a_spot_em"));
        QCOMPARE(overlapping.size, Snapshot::Size::None);
        QVERIFY(std::isnan(overlapping.weighted));
    }

    void says_where_money_and_price_disagree() {
        const QStringList h = utf({"行业", "行业-涨跌幅", "净额", "上涨家数", "下跌家数"});
        QJsonArray rows;
        rows.append(row(h, {"A", 2.0, 30, 9, 1}));
        rows.append(row(h, {"B", 1.5, -50, 3, 7}));
        rows.append(row(h, {"C", 0.2, -99, 5, 5})); // hardly moved: no disagreement
        rows.append(row(h, {"D", -1.0, 12, 2, 8}));
        for (int i = 0; i < 6; ++i)
            rows.append(row(h, {QStringLiteral("E%1").arg(i), -2.0, -5, 0, 0}));
        const Snapshot s = read_snapshot(rows, h);
        QCOMPARE(s.with_flow, 10);
        QCOMPARE(s.money_in, 2);
        QCOMPARE(s.with_breadth, 4); // no members counted: no share
        NEAR(s.rows.first().breadth, 90, 1e-12);
        const auto facts = snapshot_facts(s);
        const SnapshotFact* sold = find(facts, Kind::RiseSold);
        QVERIFY(sold);
        QCOMPARE(sold->n, 1);
        QCOMPARE(sold->names, QStringList{"B"});
        const SnapshotFact* bought = find(facts, Kind::FallBought);
        QVERIFY(bought);
        QCOMPARE(bought->names, QStringList{"D"});
        QCOMPARE(find(facts, Kind::MoneyIn)->names, (QStringList{"A", "D"}));
        QVERIFY(!find(facts, Kind::FarMoves)); // ten rows are too few to count extremes
    }

    void a_history_is_no_snapshot() {
        const QStringList h = utf({"日期", "股票代码", "收盘", "涨跌幅"});
        QJsonArray rows;
        for (int i = 0; i < 40; ++i)
            rows.append(row(h, {QStringLiteral("2026-01-%1").arg(i), "000001", 10, 0.5}));
        QVERIFY(!read_snapshot(rows, h).usable);
        QVERIFY(!read_snapshot({}, h).usable);
        QVERIFY(!read_snapshot(rows, utf({"日期", "收盘"})).usable);
        QVERIFY(snapshot_facts(read_snapshot(rows, h)).isEmpty());
    }

    void busy_names_and_a_strong_finish() {
        const QStringList h = utf({"代码", "名称", "最新价", "涨跌幅", "最高", "最低", "量比"});
        QJsonArray rows;
        for (int i = 0; i < 30; ++i)
            rows.append(row(h, {QString::number(i), QStringLiteral("N%1").arg(i), 10.95, i < 3 ? 10.0 : 0.4, 11, 10,
                                i < 4 ? 3.0 + i : 0.9}));
        const auto facts = snapshot_facts(read_snapshot(rows, h));
        const SnapshotFact* busy = find(facts, Kind::Busy);
        QVERIFY(busy);
        QCOMPARE(busy->n, 4);
        QCOMPARE(busy->m, 4);
        QCOMPARE(busy->names, (QStringList{"N3", "N2", "N1"}));
        QCOMPARE(find(facts, Kind::FarMoves)->n, 3);
        const SnapshotFact* finish = find(facts, Kind::StrongFinish);
        QVERIFY(finish);
        NEAR(finish->a, 100, 1e-12);
        for (int i = 1; i < facts.size(); ++i)
            QVERIFY(facts.at(i - 1).weight >= facts.at(i).weight);
    }
};

QTEST_APPLESS_MAIN(TstAkSnapshot)
#include "tst_ak_snapshot.moc"
