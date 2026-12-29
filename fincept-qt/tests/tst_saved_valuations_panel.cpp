// The SAVED VALUATIONS list of the Valuation tab (real widgets, table in memory): what is kept,
// what is given back to the model, and today's price beside an old value, split or not.

#include "screens/equity_research/EquitySavedValuations.h"
#include "services/equity/EquityResearchService.h"
#include "storage/repositories/ResearchDeskRepository.h"

#include <QApplication>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTest>
#include <QTimer>

#include <cmath>
#include <functional>

using fincept::ResearchDeskRepository;
using fincept::screens::EquitySavedValuations;
using fincept::services::equity::EquityEvents;
using fincept::services::equity::EquityResearchService;
using fincept::services::equity::LoadFailure;
using fincept::services::equity::SavedValuation;
using fincept::services::equity::SplitEvent;
using fincept::services::equity::ValuationLibrary;
namespace model = fincept::services::equity::valuation;

namespace {

constexpr int kValueColumn = 3, kThenColumn = 5, kNowColumn = 6;

/// Worth 100 a share: 100 a year for ever at 10 %, ten shares.
SavedValuation tsp_valuation(double price = 80.0) {
    SavedValuation v;
    v.symbol = QStringLiteral("ACME");
    v.company = QStringLiteral("Acme Corp");
    v.assumptions.currency = QStringLiteral("USD");
    v.assumptions.base_fcf = 100;
    v.assumptions.discount = 0.10;
    v.assumptions.shares = 10;
    v.assumptions.price = price;
    v.quote = price;
    v.quote_currency = QStringLiteral("USD");
    return v;
}

EquityEvents tsp_events(const QVector<SplitEvent>& splits, bool known = true) {
    EquityEvents e;
    e.symbol = QStringLiteral("ACME");
    e.splits = splits;
    e.actions_known = known;
    return e;
}

/// Answers the next modal dialog.
void tsp_when_dialog(std::function<void(QWidget*)> answer) {
    QTimer::singleShot(0, qApp, [answer]() {
        QWidget* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog);
        answer(dialog);
    });
}

} // namespace

class TstSavedValuationsPanel : public QObject {
    Q_OBJECT

    ResearchDeskRepository& rows() { return ResearchDeskRepository::instance(); }
    EquityResearchService& research() { return EquityResearchService::instance(); }

    static QPushButton* button(EquitySavedValuations& p, const QString& text) {
        for (auto* b : p.findChildren<QPushButton*>())
            if (b->text() == text)
                return b;
        return nullptr;
    }
    static QTableWidget* table(EquitySavedValuations& p) { return p.findChild<QTableWidget*>(); }

    /// A valuation saved `days` ago.
    void keep(int days, double price = 80.0) {
        QVERIFY(ValuationLibrary::instance().save(tsp_valuation(price)).is_ok());
        rows().table.last().created_at = QDateTime::currentSecsSinceEpoch() - days * 86400LL;
    }

  private slots:
    void init() {
        rows().table.clear();
        rows().last_id = 0;
        rows().fail = false;
        research().asked.clear();
    }

    void saving_keeps_the_model_as_it_was() {
        double price = 80.0;
        EquitySavedValuations p([&price]() { return tsp_valuation(price); });
        p.set_symbol(QStringLiteral("ACME"));
        QVERIFY(!table(p)->isVisibleTo(&p));
        QVERIFY(research().asked.isEmpty()); // nothing kept: nothing to ask for
        tsp_when_dialog([&price](QWidget* d) {
            auto edits = d->findChildren<QLineEdit*>();
            QCOMPARE(edits.size(), 2);
            edits[0]->clear();
            auto* save = d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
            QVERIFY(!save->isEnabled()); // needs a name
            edits[0]->setText(QStringLiteral(" Base case "));
            edits[1]->setText(QStringLiteral("before the results"));
            price = 200.0; // the market moves while the dialog is open
            save->click();
        });
        button(p, QStringLiteral("SAVE THIS VALUATION…"))->click();
        QCOMPARE(rows().table.size(), 1);
        const auto& row = rows().table.first();
        QCOMPARE(row.name, QStringLiteral("Base case"));
        QCOMPARE(row.note, QStringLiteral("before the results"));
        QCOMPARE(row.method, QStringLiteral("fcfe"));
        QVERIFY(std::fabs(*row.value_per_share - 100.0) < 1e-6);
        QCOMPARE(*row.price, 80.0);
        QVERIFY(std::fabs(*row.upside - 0.25) < 1e-9);
        QCOMPARE(table(p)->rowCount(), 1);
        QVERIFY(button(p, QStringLiteral("LOAD"))->isEnabled()); // the new one is selected
        QCOMPARE(research().asked, QStringList{QStringLiteral("ACME")});
    }

    void nothing_to_save_and_a_failed_write() {
        EquitySavedValuations empty([]() {
            auto v = tsp_valuation();
            v.assumptions.base_fcf = -5;
            return v;
        });
        empty.set_symbol(QStringLiteral("ACME"));
        button(empty, QStringLiteral("SAVE THIS VALUATION…"))->click(); // no dialog: nothing to keep
        QVERIFY(rows().table.isEmpty());
        QVERIFY(empty.findChild<QLabel*>()->text().contains(QStringLiteral("Not saved")));

        EquitySavedValuations p([]() { return tsp_valuation(); });
        p.set_symbol(QStringLiteral("ACME"));
        rows().fail = true;
        tsp_when_dialog([](QWidget* d) { d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click(); });
        button(p, QStringLiteral("SAVE THIS VALUATION…"))->click();
        QVERIFY(p.findChild<QLabel*>()->text().contains(QStringLiteral("disk full")));
    }

    void upside_now() {
        keep(100);
        EquitySavedValuations p([]() { return tsp_valuation(); });
        p.set_symbol(QStringLiteral("ACME"));
        auto* t = table(p);
        QCOMPARE(t->item(0, kValueColumn)->text(), QStringLiteral("$100.00"));
        QCOMPARE(t->item(0, kThenColumn)->text(), QStringLiteral("+25.0%"));
        p.set_price(50.0, QStringLiteral("USD"));
        const QString dash = t->item(0, kNowColumn)->text();
        QVERIFY(!dash.contains(QLatin1Char('%'))); // a split since then would make it wrong
        QVERIFY(!t->item(0, kNowColumn)->toolTip().isEmpty());
        emit research().events_loaded(tsp_events({}));
        QCOMPARE(t->item(0, kNowColumn)->text(), QStringLiteral("+100.0%"));
        p.set_price(125.0, QStringLiteral("USD"));
        QCOMPARE(t->item(0, kNowColumn)->text(), QStringLiteral("-20.0%"));
        p.set_price(125.0, QStringLiteral("EUR"));
        QCOMPARE(t->item(0, kNowColumn)->text(), dash);
        p.set_price(std::nan(""), QStringLiteral("USD"));
        QCOMPARE(t->item(0, kNowColumn)->text(), dash);
    }

    void upside_now_after_a_split() {
        keep(100);
        EquitySavedValuations p([]() { return tsp_valuation(); });
        p.set_symbol(QStringLiteral("ACME"));
        p.set_price(20.0, QStringLiteral("USD"));
        const QDate today = QDate::currentDate();
        emit research().events_loaded(tsp_events({{today.addDays(-400), 7.0}, {today.addDays(-30), 4.0}}));
        QCOMPARE(table(p)->item(0, kNowColumn)->text(), QStringLiteral("+25.0%")); // 100 ÷ 4 against 20
        QVERIFY(table(p)->item(0, kValueColumn)->toolTip().contains(QStringLiteral("$25.00")));
        // On about the day it was saved: per old or per new share?
        emit research().events_loaded(tsp_events({{today.addDays(-100), 4.0}}));
        QVERIFY(!table(p)->item(0, kNowColumn)->text().contains(QLatin1Char('%')));
        // The list could not be loaded: "no splits" would be a guess.
        emit research().events_loaded(tsp_events({}, false));
        QVERIFY(!table(p)->item(0, kNowColumn)->text().contains(QLatin1Char('%')));
        // Another company's answer is not this one's.
        auto other = tsp_events({});
        other.symbol = QStringLiteral("OTHER");
        emit research().events_loaded(other);
        QVERIFY(!table(p)->item(0, kNowColumn)->text().contains(QLatin1Char('%')));
    }

    void loading_waits_for_the_splits() {
        keep(100);
        EquitySavedValuations p([]() { return tsp_valuation(); });
        QSignalSpy load(&p, &EquitySavedValuations::load_requested);
        p.set_symbol(QStringLiteral("ACME"));
        table(p)->selectRow(0);
        button(p, QStringLiteral("LOAD"))->click();
        QCOMPARE(load.count(), 0);
        emit research().events_loaded(tsp_events({{QDate::currentDate().addDays(-30), 2.0}}));
        QCOMPARE(load.count(), 1);
        const auto given = load.first().at(0).value<SavedValuation>();
        QCOMPARE(given.symbol, QStringLiteral("ACME"));
        QCOMPARE(given.assumptions.base_fcf, 100.0);
        QCOMPARE(load.first().at(1).toDouble(), 2.0);
        emit research().events_loaded(tsp_events({})); // answered once
        QCOMPARE(load.count(), 1);
        button(p, QStringLiteral("LOAD"))->click();
        QCOMPARE(load.count(), 2);
    }

    void loading_without_an_answer_says_so() {
        keep(100);
        EquitySavedValuations p([]() { return tsp_valuation(); });
        QSignalSpy load(&p, &EquitySavedValuations::load_requested);
        p.set_symbol(QStringLiteral("ACME"));
        table(p)->selectRow(0);
        button(p, QStringLiteral("LOAD"))->click();
        LoadFailure f;
        f.symbol = QStringLiteral("ACME");
        f.leg = QStringLiteral("Events");
        emit research().load_failed(f);
        QCOMPARE(load.count(), 1);
        QVERIFY(std::isnan(load.first().at(1).toDouble()));
    }

    void comparing_puts_both_on_todays_shares() {
        keep(100);
        EquitySavedValuations p([]() {
            auto v = tsp_valuation(24.0); // after a 4-for-1 split: forty shares, each worth 25
            v.assumptions.shares = 40;
            v.assumptions.base_fcf = 120;
            return v;
        });
        p.set_symbol(QStringLiteral("ACME"));
        emit research().events_loaded(tsp_events({{QDate::currentDate().addDays(-30), 4.0}}));
        table(p)->selectRow(0);
        QStringList shown;
        int columns = 0;
        tsp_when_dialog([&](QWidget* d) {
            auto* t = d->findChild<QTableWidget*>();
            columns = t->columnCount();
            for (int r = 0; r < t->rowCount(); ++r) {
                QStringList line;
                for (int c = 0; c < t->columnCount(); ++c)
                    line << t->item(r, c)->text();
                shown << line.join(QLatin1Char('|'));
            }
            d->close();
        });
        button(p, QStringLiteral("COMPARE"))->click();
        QCOMPARE(columns, 4);
        QCOMPARE(shown.value(0), QStringLiteral("Value per share|$25.00|$30.00|+$5.00"));
        QCOMPARE(shown.value(1), QStringLiteral("Price at the time|$20.00|$24.00|"));
        QVERIFY(shown.filter(QStringLiteral("Base free cash flow")).value(0).endsWith(QStringLiteral("+$5.00")));
        QVERIFY(shown.filter(QStringLiteral("Shares")).value(0).endsWith(QLatin1Char('|'))); // the split is no change
    }

    void deleting_asks_first() {
        keep(100);
        keep(10);
        EquitySavedValuations p([]() { return tsp_valuation(); });
        p.set_symbol(QStringLiteral("ACME"));
        QCOMPARE(table(p)->rowCount(), 2);
        table(p)->selectRow(0);
        tsp_when_dialog([](QWidget* d) { qobject_cast<QMessageBox*>(d)->button(QMessageBox::No)->click(); });
        button(p, QStringLiteral("DELETE"))->click();
        QCOMPARE(rows().table.size(), 2);
        tsp_when_dialog([](QWidget* d) { qobject_cast<QMessageBox*>(d)->button(QMessageBox::Yes)->click(); });
        button(p, QStringLiteral("DELETE"))->click();
        QCOMPARE(rows().table.size(), 1);
        QCOMPARE(rows().table.first().id, qint64(1)); // the older one is left
        QCOMPARE(table(p)->rowCount(), 1);
        p.set_symbol(QStringLiteral("OTHER"));
        QCOMPARE(table(p)->rowCount(), 0);
    }
};

QTEST_MAIN(TstSavedValuationsPanel)
#include "tst_saved_valuations_panel.moc"
