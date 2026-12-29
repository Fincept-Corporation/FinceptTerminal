// The relative strength and seasonality panel of Equity Research › Technicals, with the real charts
// (offscreen). tst_equity_strength has the sums behind it.

#include "screens/equity_research/EquityStrengthPanel.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/TimeSeriesChart.h"

#include <QDateTime>
#include <QLabel>
#include <QTableWidget>
#include <QTest>
#include <QTimeZone>

using namespace fincept;
using fincept::screens::EquityStrengthPanel;
namespace tsp_tm = fincept::services::equity::tmath;

namespace {

/// One bar a week from `year` for `years` years, growing by `weekly` each week.
tsp_tm::Bars tsp_bars(int year, int years, double weekly) {
    tsp_tm::Bars b;
    double price = 100.0;
    for (QDate d(year, 1, 5); d < QDate(year + years, 1, 1); d = d.addDays(7)) {
        b.time << QDateTime(d, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
        b.open << price;
        b.high << price;
        b.low << price;
        b.close << price;
        b.volume << 1.0;
        price *= 1.0 + weekly;
    }
    return b;
}

} // namespace

class TstEquityStrengthPanel : public QObject {
    Q_OBJECT
  private slots:
    void nothing_yet() {
        EquityStrengthPanel p;
        p.resize(900, 700);
        p.show();
        QVERIFY(!p.grab().isNull());
        QCOMPARE(p.findChild<ui::TimeSeriesChart*>()->state(), ui::ChartState::Empty);
        QCOMPARE(p.findChild<QTableWidget*>()->rowCount(), 0);
    }

    void index_and_sector() {
        EquityStrengthPanel p;
        p.resize(900, 700);
        p.show();
        const auto share = tsp_bars(2014, 12, 0.004);
        p.set_data(QStringLiteral("ACME"), share, {QStringLiteral("S&P 500"), tsp_bars(2014, 12, 0.002)}, {});
        auto* chart = p.findChild<ui::TimeSeriesChart*>();
        QCOMPARE(chart->state(), ui::ChartState::Ready);
        QCOMPARE(chart->series_ids().size(), 1);
        QCOMPARE(chart->active_preset(), QStringLiteral("1Y"));
        chart->set_active_preset(QStringLiteral("5Y"));
        // The sector arrives later; the range the user chose stays.
        p.set_data(QStringLiteral("ACME"), share, {QStringLiteral("S&P 500"), tsp_bars(2014, 12, 0.002)},
                   {QStringLiteral("S&P 500 Technology (XLK)"), tsp_bars(2014, 12, 0.003)});
        QCOMPARE(chart->series_ids().size(), 2);
        QCOMPARE(chart->active_preset(), QStringLiteral("5Y"));
        QVERIFY(!p.grab().isNull());

        const auto* table = p.findChild<QTableWidget*>();
        QCOMPARE(table->rowCount(), 12);
        QCOMPARE(table->item(5, 0)->text(), QLocale().standaloneMonthName(6, QLocale::LongFormat));
        QCOMPARE(table->item(5, 3)->text(), QStringLiteral("12 of 12")); // it rose every June
        QVERIFY(table->item(5, 1)->text().startsWith(QLatin1Char('+')));
        QVERIFY(table->item(11, 0)->font().bold()); // the last bar is in December
        QCOMPARE(p.findChild<ui::BarChart*>()->categories().size(), 12);

        // Another company with three years of prices.
        p.set_data(QStringLiteral("NEW"), tsp_bars(2023, 3, 0.001), {}, {});
        QCOMPARE(table->rowCount(), 0);
        QCOMPARE(chart->state(), ui::ChartState::Empty);
        bool said = false;
        for (const auto* l : p.findChildren<QLabel*>())
            said = said || l->text() == QStringLiteral("SEASONALITY");
        QVERIFY(said);
    }
};

QTEST_MAIN(TstEquityStrengthPanel)
#include "tst_equity_strength_panel.moc"
