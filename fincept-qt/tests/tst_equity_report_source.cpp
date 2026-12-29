// What "Add to report" takes from a sub-tab of Equity Research (offscreen widgets): the rows and
// columns on show, not the hidden ones, each table under the title of its panel.

#include "screens/equity_research/EquityReportSource.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "ui/widgets/KpiStrip.h"

#include <QHeaderView>
#include <QTableWidget>
#include <QTest>
#include <QVBoxLayout>

using namespace fincept;
using namespace fincept::screens;

namespace {

QTableWidget* trs_table(QWidget* parent, const QStringList& columns, const QVector<QStringList>& rows) {
    auto* t = new QTableWidget(static_cast<int>(rows.size()), static_cast<int>(columns.size()), parent);
    t->setHorizontalHeaderLabels(columns);
    t->verticalHeader()->hide();
    for (int r = 0; r < rows.size(); ++r)
        for (int c = 0; c < rows[r].size(); ++c)
            if (!rows[r][c].isNull())
                t->setItem(r, c, new QTableWidgetItem(rows[r][c]));
    return t;
}

} // namespace

class TstEquityReportSource : public QObject {
    Q_OBJECT
  private slots:
    void the_table_as_it_is_on_screen() {
        QWidget w;
        auto* t = trs_table(
            &w, {QStringLiteral("Name"), QStringLiteral("Trend"), QStringLiteral("2025"), QStringLiteral("Raw")},
            {{QStringLiteral(" Revenue "), QString(), QStringLiteral("416.2"), QStringLiteral("x")},
             {QStringLiteral("Hidden"), QString(), QStringLiteral("1"), QStringLiteral("x")},
             {QStringLiteral("Net income"), QString(), QString(), QStringLiteral("x")}});
        t->setRowHidden(1, true);
        t->setColumnHidden(3, true);
        const auto p = er_ui::report_table(t, QStringLiteral("Income"), QStringLiteral("USD millions"));
        QCOMPARE(p.title, QStringLiteral("Income"));
        QCOMPARE(p.note, QStringLiteral("USD millions"));
        QCOMPARE(p.columns, (QStringList{QStringLiteral("Name"), QStringLiteral("2025")})); // no column of empty cells
        QCOMPARE(p.rows, (QVector<QStringList>{{QStringLiteral("Revenue"), QStringLiteral("416.2")},
                                               {QStringLiteral("Net income"), QString()}}));
    }

    void row_headings_are_the_first_column() {
        QWidget w;
        auto* t = trs_table(&w, {QStringLiteral("2.0%"), QStringLiteral("2.5%")},
                            {{QStringLiteral("90"), QStringLiteral("95")}});
        t->setVerticalHeaderLabels({QStringLiteral("9.0%")});
        t->verticalHeader()->show();
        const auto p = er_ui::report_table(t, {});
        QCOMPARE(p.columns, (QStringList{QString(), QStringLiteral("2.0%"), QStringLiteral("2.5%")}));
        QCOMPARE(p.rows, (QVector<QStringList>{{QStringLiteral("9.0%"), QStringLiteral("90"), QStringLiteral("95")}}));
        QVERIFY(er_ui::report_table(trs_table(&w, {QStringLiteral("A")}, {}), {}).rows.isEmpty());
    }

    void a_tab_with_panels_tiles_and_a_hidden_page() {
        QWidget tab;
        auto* layout = new QVBoxLayout(&tab);
        auto* kpis = new ui::KpiStrip(&tab);
        kpis->add(QStringLiteral("1Y"), QStringLiteral("+12.0%"), ui::StatTile::Tone::Positive);
        kpis->add(QStringLiteral("Empty"), QString());
        kpis->add(QStringLiteral("YTD"), QStringLiteral("-3.0%"), ui::StatTile::Tone::Negative);
        layout->addWidget(kpis);
        const QStringList columns{QStringLiteral("A")};
        QVBoxLayout* body = nullptr;
        layout->addWidget(er_ui::panel(QStringLiteral("DIVIDENDS"), &body, nullptr, &tab));
        body->addWidget(trs_table(&tab, columns, {{QStringLiteral("1")}}));
        auto* named = trs_table(&tab, columns, {{QStringLiteral("2")}});
        named->setAccessibleName(QStringLiteral("Holders"));
        layout->addWidget(named);
        auto* other_page = new QWidget(&tab);
        auto* other = trs_table(other_page, columns, {{QStringLiteral("3")}});
        Q_UNUSED(other)
        layout->addWidget(other_page);
        other_page->hide();
        layout->addWidget(trs_table(&tab, columns, {})); // nothing in it
        tab.show();

        const auto p = er_ui::shown_payload(&tab);
        QCOMPARE(p.kpis.size(), 2);
        QCOMPARE(p.kpis[0].label, QStringLiteral("1Y"));
        QCOMPARE(p.kpis[0].tone, QStringLiteral("positive"));
        QCOMPARE(p.kpis[1].tone, QStringLiteral("negative"));
        QCOMPARE(p.tables.size(), 2);
        QCOMPARE(p.tables[0].title, QStringLiteral("DIVIDENDS"));
        QCOMPARE(p.tables[1].title, QStringLiteral("Holders"));
        QCOMPARE(p.tables[1].rows.first().first(), QStringLiteral("2"));
    }
};

QTEST_MAIN(TstEquityReportSource)
#include "tst_equity_report_source.moc"
