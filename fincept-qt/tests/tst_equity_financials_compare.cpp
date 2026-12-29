// Financials › COMPARE (real widgets, offscreen; tests/fin_compare_stubs gives the exchange rate):
// an American company with a September year next to a Japanese one with a March year.

#include "screens/equity_research/EquityFinancialsCompare.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "services/markets/FxRateService.h"

#include <QCheckBox>
#include <QComboBox>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTest>

using namespace fincept::screens;
using fincept::services::FxRateService;
using fincept::services::equity::FinancialsData;
using fincept::services::equity::StockInfo;

namespace {

void tfc_income(FinancialsData& fd, const char* end, double revenue, double net_income, double eps) {
    const QJsonObject o{{QStringLiteral("Total Revenue"), revenue},
                        {QStringLiteral("Cost Of Revenue"), revenue * 0.6},
                        {QStringLiteral("Net Income"), net_income},
                        {QStringLiteral("Diluted EPS"), eps}};
    fd.income_statement.prepend({QString::fromLatin1(end), o}); // newest first, like the service
}

FinBundlePtr tfc_american() {
    FinancialsData fd;
    fd.symbol = QStringLiteral("ACME");
    fd.currency = QStringLiteral("USD");
    tfc_income(fd, "2024-09-28", 400e9, 100e9, 6.0);
    tfc_income(fd, "2025-09-27", 440e9, 110e9, 7.0);
    return fin_bundle(fd, StockInfo{}, {});
}

FinBundlePtr tfc_japanese() {
    FinancialsData fd;
    fd.symbol = QStringLiteral("7777.T");
    fd.currency = QStringLiteral("JPY");
    tfc_income(fd, "2024-03-31", 48e12, 4.8e12, 360);
    tfc_income(fd, "2025-03-31", 50e12, 4.0e12, 300);
    return fin_bundle(fd, StockInfo{}, {});
}

FinViewState tfc_view(int units = kFinReported) {
    FinViewState vs;
    vs.ccy = QStringLiteral("USD");
    vs.units = units;
    return vs;
}

} // namespace

class TstEquityFinancialsCompare : public QObject {
    Q_OBJECT

    static QStringList row(const QTableWidget* t, const QString& name) {
        for (int r = 0; r < t->rowCount(); ++r)
            if (t->item(r, 0)->text().trimmed() == name) {
                QStringList out;
                for (int c = 1; c < t->columnCount(); ++c)
                    out << (t->item(r, c) ? t->item(r, c)->text() : QString());
                return out;
            }
        return {};
    }
    static QString note(FinComparePage& p) {
        QString all;
        for (const auto* l : p.findChildren<QLabel*>())
            all += l->text() + QLatin1Char('\n');
        return all;
    }

  private slots:
    void asking_for_a_company() {
        FinComparePage p;
        p.set_data(tfc_american(), tfc_view());
        auto* t = p.findChild<QTableWidget*>();
        QCOMPARE(t->rowCount(), 0);
        QVERIFY(note(p).contains(QStringLiteral("next to ACME's")));
        QSignalSpy asked(&p, &FinComparePage::company_requested);
        auto* company = p.findChild<QComboBox*>();
        p.set_suggestions({QStringLiteral("PEER")});
        QCOMPARE(company->count(), 1);
        company->setCurrentText(QStringLiteral("  toyota "));
        QTest::keyClick(company->lineEdit(), Qt::Key_Return);
        QTRY_COMPARE(asked.count(), 1);
        QCoreApplication::processEvents();
        QCOMPARE(asked.count(), 1); // once, though the key comes by twice
        QCOMPARE(asked.first().first().toString(), QStringLiteral("toyota"));
        p.show_status(QStringLiteral("No company matches"), true);
        QVERIFY(note(p).contains(QStringLiteral("No company matches")));
    }

    void side_by_side() {
        FinComparePage p;
        p.resize(1200, 600);
        p.set_data(tfc_american(), tfc_view());
        p.set_other(tfc_japanese());
        p.show();
        auto* t = p.findChild<QTableWidget*>();
        // September 2024 is nearest to the March before it (181 days, 184 to the next one).
        QCOMPARE(t->columnCount(), 5);
        QVERIFY(t->horizontalHeaderItem(1)->text().startsWith(QStringLiteral("ACME\nFY2024")));
        QVERIFY(t->horizontalHeaderItem(2)->text().startsWith(QStringLiteral("7777.T\nFY2024")));
        const QStringList revenue = row(t, QStringLiteral("Total revenue")).isEmpty()
                                        ? row(t, QStringLiteral("Revenue"))
                                        : row(t, QStringLiteral("Total revenue"));
        QCOMPARE(revenue.size(), 4);
        QVERIFY2(revenue.at(0).contains(QStringLiteral("$")) && revenue.at(0).contains(QStringLiteral("400")),
                 qPrintable(revenue.join('|')));
        QVERIFY2(!revenue.at(1).contains(QStringLiteral("$")) && revenue.at(1).contains(QStringLiteral("48")),
                 qPrintable(revenue.join('|')));
        QVERIFY(note(p).contains(QStringLiteral("each in its own currency")));
        QVERIFY(note(p).contains(QStringLiteral("September")) && note(p).contains(QStringLiteral("March")));

        // One currency for both, at one rate for every year.
        auto* convert = p.findChild<QCheckBox*>();
        QVERIFY(convert->isVisibleTo(&p));
        convert->setChecked(true);
        QVERIFY(note(p).contains(QStringLiteral("rate is loading")));
        QCOMPARE(FxRateService::instance().asked.last(),
                 (FxRateService::CurrencyPair{QStringLiteral("JPY"), QStringLiteral("USD")}));
        FxRateService::instance().rates.insert(QStringLiteral("JPYUSD"), 0.01);
        emit FxRateService::instance().rates_changed();
        const QStringList in_dollars = row(t, QStringLiteral("Total revenue")).isEmpty()
                                           ? row(t, QStringLiteral("Revenue"))
                                           : row(t, QStringLiteral("Total revenue"));
        QVERIFY2(in_dollars.at(1).contains(QStringLiteral("$")) && in_dollars.at(1).contains(QStringLiteral("480")),
                 qPrintable(in_dollars.join('|')));
        QCOMPARE(in_dollars.at(0), revenue.at(0));
        QVERIFY(note(p).contains(QStringLiteral("today's rate")));

        // Shares of revenue need no exchange rate.
        p.set_data(tfc_american(), tfc_view(kFinCommonSize));
        QVERIFY(!convert->isVisibleTo(&p));
        QStringList net;
        for (int r = 0; r < t->rowCount() && net.isEmpty(); ++r)
            if (t->item(r, 0)->text().contains(QStringLiteral("Net income")))
                net = row(t, t->item(r, 0)->text().trimmed());
        QCOMPARE(net, (QStringList{QStringLiteral("25.0%"), QStringLiteral("10.0%"), QStringLiteral("25.0%"),
                                   QStringLiteral("8.0%")}));

        // Exported: plain numbers, each column with the currency of its company.
        p.set_data(tfc_american(), tfc_view());
        QStringList headers;
        QVector<QStringList> rows;
        p.export_rows(headers, rows);
        QCOMPARE(headers.size(), 6);
        QCOMPARE(headers.at(3), QStringLiteral("7777.T FY2024 (2024-03-31) JPY"));
        bool found = false;
        for (const QStringList& r : rows)
            found = found ||
                    (r.value(2) == QStringLiteral("400000000000") && r.value(3) == QStringLiteral("48000000000000"));
        QVERIFY(found);
        QVERIFY(!er_ui::report_table(t, {}).rows.isEmpty());
    }

    void the_same_company_twice() {
        FinComparePage p;
        p.set_data(tfc_american(), tfc_view());
        p.set_other(tfc_american());
        QCOMPARE(p.findChild<QTableWidget*>()->rowCount(), 0);
        QStringList headers{QStringLiteral("x")};
        QVector<QStringList> rows;
        p.export_rows(headers, rows);
        QVERIFY(headers.isEmpty());
    }
};

QTEST_MAIN(TstEquityFinancialsCompare)
#include "tst_equity_financials_compare.moc"
