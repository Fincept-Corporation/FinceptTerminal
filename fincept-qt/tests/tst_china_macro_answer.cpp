// tst_china_macro_answer — the tables of China's statistics bureau in words
// (src/screens/economics/panels/ChinaMacroAnswer.h): the column the cards summarise, its unit, and that a
// growth rate or an index near 50 never gets a relative change on top.
// Rows as Eastmoney sent them in December 2026.

#include "screens/economics/panels/ChinaMacroAnswer.h"
#include "screens/economics/panels/EconTableAnalysis.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

namespace cm = fincept::screens::china_macro;
namespace et = fincept::screens::econ_table;

namespace {

/// JSON with single quotes (moc does not read raw string literals).
QJsonObject tst_cma_json(const char* text) {
    QByteArray json(text);
    json.replace('\'', '"');
    return QJsonDocument::fromJson(json).object();
}

/// What the panel hands to the results view.
et::Analysis tst_cma_view(const cm::Answer& a, const QDate& today) {
    const QJsonObject meta{{QStringLiteral("units"), a.units},
                           {QStringLiteral("percent"), a.percent},
                           {QStringLiteral("value_column"), a.value_column},
                           {QStringLiteral("chart_columns"), QJsonArray::fromStringList(a.chart_columns)}};
    return et::analyse(QJsonObject{{QStringLiteral("rows"), a.rows},
                                   {QStringLiteral("order"), QJsonArray::fromStringList(a.order)},
                                   {QStringLiteral("meta"), meta}},
                       today);
}

const QDate kTstCmaToday(2026, 12, 28);

} // namespace

class TstChinaMacroAnswer : public QObject {
    Q_OBJECT
  private slots:
    void consumer_prices_show_the_yearly_rate_in_points() {
        const cm::Answer a = cm::shape(
            QStringLiteral("cpi"),
            tst_cma_json("{'columns': ['月份', '全国-当月', '全国-同比增长', '全国-环比增长', '全国-累计'], 'data': ["
                         "{'月份': '2026年11月份', '全国-当月': 100.6, '全国-同比增长': 0.6, '全国-环比增长': -0.2,"
                         " '全国-累计': 100.9},"
                         "{'月份': '2026年10月份', '全国-当月': 100.7, '全国-同比增长': 0.7, '全国-环比增长': 0.0,"
                         " '全国-累计': 100.9}]}"));
        QCOMPARE(a.value_column, QStringLiteral("Nationwide, y/y %"));
        QCOMPARE(a.units, QStringLiteral("Percent"));
        QCOMPARE(a.order, (QStringList{QStringLiteral("date"), QStringLiteral("Nationwide, y/y %"),
                                       QStringLiteral("Nationwide, index (same month last year = 100)"),
                                       QStringLiteral("Nationwide, m/m %"),
                                       QStringLiteral("Nationwide, year to date (same period last year = 100)")}));
        QCOMPARE(a.rows.first().toObject().value(QStringLiteral("date")).toString(), QStringLiteral("2026-11"));

        const et::Stats st = tst_cma_view(a, kTstCmaToday).stats;
        QVERIFY(st.applicable);
        QVERIFY(st.pct); // 0.7 -> 0.6 is -0.1 points, not -14 %
        QCOMPARE(st.latest_label, QStringLiteral("2026-11"));
        QCOMPARE(st.latest, 0.6);
        QCOMPARE(st.prev, 0.7);
        QVERIFY(st.prev_adjacent);
    }

    void producer_prices() {
        const cm::Answer a =
            cm::shape(QStringLiteral("ppi"),
                      tst_cma_json("{'columns': ['月份', '当月', '当月同比增长', '累计'], 'data': ["
                                   "{'月份': '2026年11月份', '当月': 105.3, '当月同比增长': 5.3, '累计': 102.9}]}"));
        QCOMPARE(a.value_column, QStringLiteral("PPI, y/y %"));
        QCOMPARE(a.percent, 1);
        QCOMPARE(a.rows.first().toObject().value(QStringLiteral("PPI, y/y %")).toDouble(), 5.3);
    }

    void output_is_the_year_so_far() {
        const cm::Answer a = cm::shape(
            QStringLiteral("gdp"),
            tst_cma_json("{'columns': ['季度', '国内生产总值-绝对值', '国内生产总值-同比增长'], 'data': ["
                         "{'季度': '2026年第1-3季度', '国内生产总值-绝对值': 1071071.2, '国内生产总值-同比增长': 4.6},"
                         "{'季度': '2026年第1-2季度', '国内生产总值-绝对值': 695704.0, '国内生产总值-同比增长': 4.7},"
                         "{'季度': '2026年第1季度', '国内生产总值-绝对值': 334193.0, '国内生产总值-同比增长': 5.0}]}"));
        QCOMPARE(a.value_column, QStringLiteral("GDP, year to date, real y/y %"));
        QCOMPARE(a.order.at(2), QStringLiteral("GDP, year to date (CNY 100 million)"));
        QStringList periods;
        for (const auto& r : a.rows)
            periods << r.toObject().value(QStringLiteral("date")).toString();
        QCOMPARE(periods,
                 (QStringList{QStringLiteral("2026-Q3"), QStringLiteral("2026-Q2"), QStringLiteral("2026-Q1")}));
        const et::Stats st = tst_cma_view(a, kTstCmaToday).stats;
        QCOMPARE(st.latest, 4.6);
        QCOMPARE(st.latest_label, QStringLiteral("2026-Q3"));
        QVERIFY(st.pct);
    }

    void purchasing_managers_index_moves_by_points() {
        const cm::Answer a =
            cm::shape(QStringLiteral("pmi"),
                      tst_cma_json("{'columns': ['月份', '制造业-指数', '制造业-同比增长', '非制造业-指数', "
                                   "'非制造业-同比增长'], 'data': ["
                                   "{'月份': '2026年11月份', '制造业-指数': 49.4, '制造业-同比增长': 0.40650407,"
                                   " '非制造业-指数': 49.7, '非制造业-同比增长': 0.4040404},"
                                   "{'月份': '2026年10月份', '制造业-指数': 49.3, '制造业-同比增长': 0.6122449,"
                                   " '非制造业-指数': 49.7, '非制造业-同比增长': -0.79840319}]}"));
        QCOMPARE(a.value_column, QStringLiteral("Manufacturing PMI"));
        QCOMPARE(a.chart_columns,
                 (QStringList{QStringLiteral("Manufacturing PMI"), QStringLiteral("Non-manufacturing PMI")}));
        QVERIFY(a.order.contains(QStringLiteral("Manufacturing PMI, y/y % of the index")));
        const et::Analysis view = tst_cma_view(a, kTstCmaToday);
        QCOMPARE(view.stats.latest, 49.4); // the index, not its change against last year
        QVERIFY(view.stats.points);
        QVERIFY(!view.stats.pct);
        QCOMPARE(view.lines.size(), 2);
    }

    void columns_nobody_named_stay_as_they_came() {
        const cm::Answer a =
            cm::shape(QStringLiteral("cpi"),
                      tst_cma_json("{'columns': ['月份', '新列'], 'data': [{'月份': '2026年11月份', '新列': 1.0}]}"));
        QCOMPARE(a.order.last(), QStringLiteral("新列"));
        QCOMPARE(a.rows.first().toObject().value(QStringLiteral("新列")).toDouble(), 1.0);
        QCOMPARE(cm::plain_period(QStringLiteral("合计")), QStringLiteral("合计"));
        QVERIFY(cm::shape(QStringLiteral("cpi"), {}).rows.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstChinaMacroAnswer)
#include "tst_china_macro_answer.moc"
