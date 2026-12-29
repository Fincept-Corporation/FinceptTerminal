// tst_watchlist_alert_dialog — the list of price alerts (one symbol, or all of them) over the
// real WatchlistAlertService and DataHub, and the rules in WatchlistAlertLogic.h. The database
// and the market data service are tests/alert_stubs'.

#include "datahub/DataHub.h"
#include "screens/watchlist/WatchlistAlertDialog.h"
#include "screens/watchlist/WatchlistAlertLogic.h"
#include "services/markets/WatchlistAlertService.h"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QtTest>

#include <memory>

using namespace fincept;
using fincept::screens::WatchlistAlertDialog;
using fincept::services::QuoteData;
using fincept::services::WatchlistAlertService;
namespace wl_alerts = fincept::screens::wl_alerts;

namespace {

enum Column { kOn, kSymbol, kCondition, kRepeat, kFired, kState };

QVector<WatchlistAlert>& rows() {
    return WatchlistRepository::instance().rows;
}

WatchlistAlert alert(qint64 id, const QString& symbol, const QString& kind, double threshold, bool on = true) {
    WatchlistAlert a;
    a.id = id;
    a.symbol = symbol;
    a.kind = kind;
    a.threshold = threshold;
    a.enabled = on;
    return a;
}

/// Start over with these alerts and an empty hub.
void load(const QVector<WatchlistAlert>& alerts) {
    rows().clear();
    WatchlistAlertService::instance().remove(0);
    QCoreApplication::processEvents();
    for (const char* s : {"AAPL", "PENNY", "MSFT"})
        datahub::DataHub::instance().retire_topic(QStringLiteral("market:quote:") + QLatin1String(s));
    rows() = alerts;
    WatchlistAlertService::instance().remove(0);
    QCoreApplication::processEvents();
}

void publish(const QString& symbol, double price) {
    QuoteData q;
    q.symbol = symbol;
    q.price = price;
    q.currency = QStringLiteral("USD");
    datahub::DataHub::instance().publish(QStringLiteral("market:quote:") + symbol, QVariant::fromValue(q));
    QCoreApplication::processEvents();
}

void fail(const QString& symbol, const QString& reason) {
    datahub::DataHub::instance().publish_error(QStringLiteral("market:quote:") + symbol, reason);
    QCoreApplication::processEvents();
}

struct Opened {
    explicit Opened(const QString& symbol, const QuoteData* quote = nullptr)
        : dialog(new WatchlistAlertDialog(symbol, QStringLiteral("list-1"), quote)) {
        dialog->show();
        table = dialog->findChild<QTableWidget*>();
        level = dialog->findChild<QDoubleSpinBox*>();
        kind = dialog->findChildren<QComboBox*>().constFirst();
    }
    QString text(int row, int column) const { return table->item(row, column)->text(); }
    QPushButton* button(const QString& text) const {
        for (QPushButton* b : dialog->findChildren<QPushButton*>()) {
            if (b->text() == text)
                return b;
        }
        return nullptr;
    }
    bool says(const QString& part) const {
        for (const QLabel* l : dialog->findChildren<QLabel*>()) {
            if (l->isVisible() && l->text().contains(part))
                return true;
        }
        return false;
    }

    std::unique_ptr<WatchlistAlertDialog> dialog;
    QTableWidget* table = nullptr;
    QDoubleSpinBox* level = nullptr;
    QComboBox* kind = nullptr;
};

} // namespace

class TstWatchlistAlertDialog : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void decimals_never_cut_a_level_data();
    void decimals_never_cut_a_level();
    void left_behind();

    void all_symbols_are_listed();
    void one_symbol_shows_its_own();
    void an_alert_that_is_not_checked_says_so();
    void the_box_switches_the_alert();
    void editing_keeps_the_level();
    void a_new_alert_starts_from_the_last_price();
    void another_kind_starts_from_its_usual_level();
    void an_alert_of_another_symbol_is_saved_as_that_symbols();
    void deleting_what_is_edited_closes_the_editor();
};

void TstWatchlistAlertDialog::initTestCase() {
    WatchlistAlertService::instance().start();
    QCoreApplication::processEvents();
}

void TstWatchlistAlertDialog::decimals_never_cut_a_level_data() {
    QTest::addColumn<double>("level");
    QTest::addColumn<int>("usual");
    QTest::addColumn<int>("wanted");
    QTest::newRow("whole") << 180.0 << 2 << 2;
    QTest::newRow("cents") << 180.25 << 2 << 2;
    QTest::newRow("penny stock") << 0.0123 << 2 << 4;
    QTest::newRow("fx") << 1.08505 << 2 << 5;
    QTest::newRow("yen") << 2875.0 << 0 << 0;
    QTest::newRow("half a yen") << 2875.5 << 0 << 1;
    QTest::newRow("tiny") << 0.00001234 << 2 << 8;
    QTest::newRow("a long fraction") << 1.0 / 3.0 << 2 << 10;
    QTest::newRow("nothing yet") << 0.0 << 2 << 2;
}

void TstWatchlistAlertDialog::decimals_never_cut_a_level() {
    QFETCH(double, level);
    QFETCH(int, usual);
    QFETCH(int, wanted);
    QCOMPARE(wl_alerts::level_decimals(level, usual), wanted);
}

void TstWatchlistAlertDialog::left_behind() {
    const QVector<WatchlistAlert> all{alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "price_above", 500),
                                      alert(3, "AAPL", "high_52w", 0, false), alert(4, "KO", "low_52w", 0, false)};
    const auto ids = [](const QVector<WatchlistAlert>& alerts) {
        QList<qint64> out;
        for (const auto& a : alerts)
            out << a.id;
        return out;
    };
    using Ids = QList<qint64>;
    QCOMPARE(ids(wl_alerts::left_behind(all, {"aapl"}, {})), (Ids{1, 3}));
    QCOMPARE(ids(wl_alerts::left_behind(all, {"AAPL", "MSFT"}, {QStringLiteral("AAPL")})), (Ids{2}));
    QCOMPARE(ids(wl_alerts::left_behind(all, {"AAPL"}, {QStringLiteral("AAPL")})), Ids{});
    QCOMPARE(ids(wl_alerts::left_behind(all, {"KO"}, {})), Ids{}); // only one that is off
    QCOMPARE(ids(wl_alerts::left_behind(all, {}, {})), Ids{});
}

void TstWatchlistAlertDialog::all_symbols_are_listed() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "low_52w", 0, false)});
    Opened all{QString()};
    QCOMPARE(all.table->rowCount(), 2);
    QVERIFY(!all.table->isColumnHidden(kSymbol));
    QCOMPARE(all.text(0, kSymbol), QStringLiteral("AAPL"));
    QCOMPARE(all.text(0, kState), QStringLiteral("Watching"));
    QCOMPARE(all.text(1, kSymbol), QStringLiteral("MSFT"));
    QCOMPARE(all.text(1, kState), QStringLiteral("Off"));
    QVERIFY(!all.button(QStringLiteral("New alert"))->isVisible());

    load({});
    QCOMPARE(all.table->rowCount(), 0);
    QVERIFY(all.says(QStringLiteral("No alerts yet")));
}

void TstWatchlistAlertDialog::one_symbol_shows_its_own() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "low_52w", 0)});
    Opened one{QStringLiteral("MSFT")};
    QCOMPARE(one.table->rowCount(), 1);
    QVERIFY(one.table->isColumnHidden(kSymbol));
    QCOMPARE(one.text(0, kCondition), QStringLiteral("New 52-week low"));
    QVERIFY(one.button(QStringLiteral("New alert"))->isVisible());
}

void TstWatchlistAlertDialog::an_alert_that_is_not_checked_says_so() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "price_above", 900)});
    Opened all{QString()};
    fail(QStringLiteral("AAPL"), QStringLiteral("AAPL: 100% of requests failed %1"));
    QVERIFY(all.text(0, kState).startsWith(QStringLiteral("Not checked since ")));
    QVERIFY(all.text(0, kState).endsWith(QStringLiteral(": AAPL: 100% of requests failed %1")));
    QCOMPARE(all.text(1, kState), QStringLiteral("Watching"));
    QVERIFY(all.says(QStringLiteral("1 alert(s) cannot be checked now")));
    publish(QStringLiteral("AAPL"), 150);
    QCOMPARE(all.text(0, kState), QStringLiteral("Watching"));
    QVERIFY(!all.says(QStringLiteral("cannot be checked")));
}

void TstWatchlistAlertDialog::the_box_switches_the_alert() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "price_above", 900)});
    Opened all{QString()};
    all.table->selectRow(1);
    all.table->item(1, kOn)->setCheckState(Qt::Unchecked);
    QTRY_VERIFY(!rows().at(1).enabled);
    QVERIFY(rows().at(0).enabled);
    QCOMPARE(all.text(1, kState), QStringLiteral("Off"));
    QCOMPARE(all.table->currentRow(), 1);
    all.table->item(1, kOn)->setCheckState(Qt::Checked);
    QTRY_VERIFY(rows().at(1).enabled);
}

void TstWatchlistAlertDialog::editing_keeps_the_level() {
    load({alert(1, "PENNY", "price_above", 0.0123)});
    Opened all{QString()}; // no quote known: two decimals would be usual
    all.table->selectRow(0);
    all.button(QStringLiteral("Edit"))->click();
    QCOMPARE(all.level->value(), 0.0123);
    all.button(QStringLiteral("Save alert"))->click();
    QCOMPARE(rows().constFirst().threshold, 0.0123);
    QVERIFY(!all.level->isVisible());
}

void TstWatchlistAlertDialog::a_new_alert_starts_from_the_last_price() {
    load({});
    QuoteData q;
    q.price = 0.0200;
    q.currency = QStringLiteral("USD");
    Opened one{QStringLiteral("PENNY"), &q};
    one.button(QStringLiteral("New alert"))->click();
    QCOMPARE(one.kind->currentData().toString(), QStringLiteral("price_above"));
    QCOMPARE(one.level->value(), 0.021);
    one.button(QStringLiteral("Create alert"))->click();
    QCOMPARE(rows().size(), 1);
    QCOMPARE(rows().constFirst().symbol, QStringLiteral("PENNY"));
    QCOMPARE(rows().constFirst().watchlist_id, QStringLiteral("list-1"));
    QCOMPARE(rows().constFirst().threshold, 0.021);

    Opened unknown{QStringLiteral("MSFT")};
    unknown.button(QStringLiteral("New alert"))->click();
    unknown.button(QStringLiteral("Create alert"))->click();
    QVERIFY(unknown.says(QStringLiteral("Enter a threshold above zero")));
    QCOMPARE(rows().size(), 1);
}

void TstWatchlistAlertDialog::another_kind_starts_from_its_usual_level() {
    load({alert(1, "AAPL", "price_above", 200)});
    publish(QStringLiteral("AAPL"), 100);
    Opened all{QString()};
    all.table->selectRow(0);
    all.button(QStringLiteral("Edit"))->click();
    const auto pick = [&all](const char* kind) { all.kind->setCurrentIndex(all.kind->findData(QLatin1String(kind))); };
    pick("price_below");
    QCOMPARE(all.level->value(), 95.0);
    pick("change_down");
    QCOMPARE(all.level->value(), 3.0);
    pick("volume_spike");
    QCOMPARE(all.level->value(), 2.0);
    pick("price_above"); // its own kind again: its own level
    QCOMPARE(all.level->value(), 200.0);
}

void TstWatchlistAlertDialog::an_alert_of_another_symbol_is_saved_as_that_symbols() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "price_above", 900)});
    Opened all{QString()};
    all.table->selectRow(1);
    all.button(QStringLiteral("Edit"))->click();
    QVERIFY(all.says(QStringLiteral("MSFT")));
    all.level->setValue(950);
    all.button(QStringLiteral("Save alert"))->click();
    QCOMPARE(rows().at(1).symbol, QStringLiteral("MSFT"));
    QCOMPARE(rows().at(1).threshold, 950.0);
    QCOMPARE(rows().at(0).threshold, 200.0);
}

void TstWatchlistAlertDialog::deleting_what_is_edited_closes_the_editor() {
    load({alert(1, "AAPL", "price_above", 200), alert(2, "MSFT", "price_above", 900)});
    Opened all{QString()};
    all.table->selectRow(1);
    all.button(QStringLiteral("Edit"))->click();
    QVERIFY(all.level->isVisible());
    all.table->selectRow(0);
    all.button(QStringLiteral("Delete"))->click();
    QCOMPARE(rows().size(), 1);
    QVERIFY(all.level->isVisible()); // another one was deleted
    all.table->selectRow(0);
    all.button(QStringLiteral("Delete"))->click();
    QVERIFY(rows().isEmpty());
    QVERIFY(!all.level->isVisible());
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstWatchlistAlertDialog test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_watchlist_alert_dialog.moc"
