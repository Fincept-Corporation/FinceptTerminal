// AsiaDatedSeries: the dates AkShare writes, and which tables are histories.

#include "screens/asia_markets/AsiaDatedSeries.h"

#include <QJsonObject>
#include <QtTest>

using namespace fincept::screens::asia_links;
using fincept::services::analytics::SeriesKind;

namespace {

QString u(const char* s) {
    return QString::fromUtf8(s);
}
QStringList utf(std::initializer_list<const char*> names) {
    QStringList out;
    for (const char* n : names)
        out.append(u(n));
    return out;
}
QJsonObject row(const QStringList& columns, const QJsonArray& cells) {
    QJsonObject o;
    for (int i = 0; i < columns.size(); ++i)
        o.insert(columns.at(i), cells.at(i));
    return o;
}

} // namespace

class TstAsiaDatedSeries : public QObject {
    Q_OBJECT
  private slots:
    void reads_the_dates() {
        const QDate day(2026, 1, 5);
        QCOMPARE(table_date("2026-01-05"), day);
        QCOMPARE(table_date("2026-01-05 00:00:00"), day);
        QCOMPARE(table_date("2026-01-05T00:00:00.000"), day);
        QCOMPARE(table_date("20260105"), day);
        QCOMPARE(table_date(20260105), day);
        QCOMPARE(table_date(1767571200000.0), day);
        QCOMPARE(table_date("202601"), QDate(2026, 1, 1));
        QCOMPARE(table_date(u("2026年03月份")), QDate(2026, 3, 1));
        QCOMPARE(table_date(u("2026年第2季度")), QDate(2026, 4, 1));
        QCOMPARE(table_date(2026), QDate(2026, 1, 1));
        QVERIFY(!table_date(2015.1).isValid()); // January or October
        QVERIFY(!table_date("600519").isValid() || table_date("600519").year() > 5000);
        QVERIFY(!table_date("-").isValid());
        QVERIFY(!table_date(QJsonValue::Null).isValid());
        QVERIFY(!table_date("20261399").isValid());
    }

    void knows_a_percentage() {
        QCOMPARE(series_kind(u("全国-同比增长")), SeriesKind::Percent);
        QCOMPARE(series_kind(u("中国CPI年率报告")), SeriesKind::Percent);
        QCOMPARE(series_kind(u("换手率(%)")), SeriesKind::Percent);
        QCOMPARE(series_kind(u("制造业PMI")), SeriesKind::Points);
        QCOMPARE(series_kind(u("美元汇率")), SeriesKind::Level);
        QCOMPARE(series_kind(u("收盘")), SeriesKind::Level);
    }

    void a_price_history() {
        const QStringList h = utf({"日期", "股票代码", "开盘", "收盘", "成交额(亿元)", "备注", "倍数"});
        QJsonArray rows;
        for (int i = 0; i < 30; ++i)
            rows.append(row(h, {QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate), "000001", 10 + i, "1,010.5",
                                5.0 + i % 3, "text", 2}));
        rows[3] = row(h, {"2026-01-04", "000001", 13, 1020, 5, "text", 2});
        const auto s = dated_series(rows, h);
        QCOMPARE(s.size(), 3);
        QCOMPARE(s[0].id, u("收盘")); // what the table is about
        QCOMPARE(s[1].id, u("开盘"));
        QCOMPARE(s[2].id, u("成交额(亿元)"));
        QCOMPARE(s[2].unit, u("亿元"));
        QCOMPARE(s[0].points.size(), 30);
        QCOMPARE(s[0].points.first().y(), 1010.5);
        QCOMPARE(s[0].points.first().x(), 1767225600000.0); // 1 January 2026, UTC
    }

    void a_release_history_is_named_after_its_subject() {
        const QStringList h = utf({"商品", "日期", "今值", "预测值", "前值"});
        QJsonArray rows;
        for (int i = 0; i < 12; ++i)
            rows.append(row(
                h, {u("中国CPI年率报告"), QDate(2025, 1, 9).addMonths(i).toString(Qt::ISODate), 0.1 * i, 0.2, 0.1}));
        const auto s = dated_series(rows, h);
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].name, u("中国CPI年率报告"));
        QCOMPARE(s[0].kind, SeriesKind::Percent);
    }

    void what_is_no_history() {
        // Founding dates of funds; three names a day; too short; no date at all.
        QJsonArray rows;
        const QStringList funds = utf({"基金代码", "成立日期", "规模"});
        for (int i = 0; i < 40; ++i)
            rows.append(row(funds, {i, QDate(2000, 1, 1).addDays(37 * i).toString(Qt::ISODate), 1.5 * i}));
        QVERIFY(dated_series(rows, funds).isEmpty());
        rows = {};
        const QStringList many = utf({"日期", "名称", "收盘"});
        for (int i = 0; i < 60; ++i)
            rows.append(row(many, {QDate(2026, 1, 1).addDays(i / 3).toString(Qt::ISODate), QString::number(i % 3), i}));
        QVERIFY(dated_series(rows, many).isEmpty());
        rows = {};
        for (int i = 0; i < 5; ++i)
            rows.append(row(many, {QDate(2026, 1, 1).addDays(i).toString(Qt::ISODate), "x", i}));
        QVERIFY(dated_series(rows, many).isEmpty());
        QVERIFY(dated_series(rows, utf({"名称", "收盘"})).isEmpty());
        QVERIFY(dated_series({}, many).isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstAsiaDatedSeries)
#include "tst_asia_dated_series.moc"
