// The Trade Journal from a broker's answer to the figures on screen: the real service, the real screen
// and dialogs, and the real tables in a temp-file database. tests/journal_stubs stands in for the
// accounts, the brokers, the order watch, the instrument lists and the paper engine.
//
// With TJ_SHOTS=<folder> in the environment it also saves pictures of the screen.

#include "core/events/EventBus.h"
#include "screens/trade_journal/JournalCharts.h"
#include "screens/trade_journal/JournalDialogs.h"
#include "screens/trade_journal/TradeJournalScreen.h"
#include "services/trade_journal/TradeJournalService.h"
#include "storage/repositories/SentOrderRepository.h"
#include "storage/repositories/TradeJournalRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/OrderWatch.h"
#include "trading/PaperTrading.h"
#include "trading/charges/BrokeragePlans.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/charts/HeatmapGrid.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/ScreenStatusBar.h"
#include "ui/widgets/StatTile.h"

#include <QAbstractItemModel>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QtTest>

using namespace fincept;
using namespace fincept::services::journal;
using fincept::screens::TradeJournalScreen;
using fincept::services::TradeJournalService;
using fincept::trading::AccountManager;
using fincept::trading::BrokerFill;
using fincept::trading::BrokerRegistry;
using fincept::trading::ConnectionState;
using fincept::trading::OrderSide;
using Ledger = TradeJournalService::Ledger;
using Recording = TradeJournalService::Recording;

namespace {

const QTimeZone kIst = QTimeZone::fromSecondsAheadOfUtc(19800);

TradeJournalService& journal() {
    return TradeJournalService::instance();
}

QString at(const QDate& day, int hour, int minute, int second = 0) {
    return QDateTime(day, QTime(hour, minute, second), kIst).toString(Qt::ISODate);
}

BrokerFill execution(const char* id, const char* order, const char* symbol, const char* exchange, const char* product,
                     OrderSide side, double quantity, double price, const QString& time) {
    return {QString::fromLatin1(id),
            QString::fromLatin1(order),
            QString::fromLatin1(symbol),
            QString::fromLatin1(exchange),
            QString::fromLatin1(product),
            side,
            quantity,
            price,
            time};
}

trading::BrokerAccount account(const char* id, const char* broker, const char* name) {
    trading::BrokerAccount a;
    a.account_id = QString::fromLatin1(id);
    a.broker_id = QString::fromLatin1(broker);
    a.display_name = QString::fromLatin1(name);
    a.trading_mode = QStringLiteral("live");
    a.state = ConnectionState::Connected;
    return a;
}

TradeJournalService::AccountState state_of(const char* id) {
    for (const auto& a : journal().accounts()) {
        if (a.account_id == QLatin1String(id))
            return a;
    }
    return {};
}

/// What the database holds.
QVector<Fill> recorded_fills() {
    return TradeJournalRepository::instance().fills().value();
}
int recorded() {
    return static_cast<int>(recorded_fills().size());
}

/// Reads the brokers now, and waits until the answer of this one has been taken in.
void read_now(trading::ListingBroker& broker) {
    QSignalSpy told(&journal(), &TradeJournalService::recording_changed);
    const int before = broker.asked;
    journal().read_brokers();
    QTRY_VERIFY(broker.asked > before && told.count() > 0);
}

void wait_for_book(Ledger ledger) {
    QSignalSpy ready(&journal(), &TradeJournalService::book_ready);
    journal().request(ledger);
    QVERIFY(ready.wait(5000));
}

QString tile(const QWidget& screen, const char* label) {
    for (const auto* t : screen.findChildren<ui::StatTile*>()) {
        if (t->label() == QLatin1String(label))
            return t->value_text();
    }
    return QStringLiteral("no such tile");
}

template <typename Widget>
Widget* named(const QWidget& parent, const char* accessible_name) {
    for (auto* w : parent.findChildren<Widget*>()) {
        if (w->accessibleName() == QLatin1String(accessible_name))
            return w;
    }
    return nullptr;
}

QPushButton* button(const QWidget& parent, const char* text) {
    for (auto* b : parent.findChildren<QPushButton*>()) {
        if (b->text() == QString::fromUtf8(text))
            return b;
    }
    return nullptr;
}

/// A column of a table, as shown.
QStringList column(const QTableView* table, int c) {
    QStringList out;
    for (int r = 0; r < table->model()->rowCount(); ++r)
        out << table->model()->index(r, c).data().toString();
    return out;
}

void shoot(QWidget& widget, const char* name) {
    const QString folder = qEnvironmentVariable("TJ_SHOTS");
    if (folder.isEmpty())
        return;
    QTest::qWait(150);
    widget.grab().save(folder + QLatin1Char('/') + QString::fromLatin1(name) + QStringLiteral(".png"));
}

/// Two months of trades of an active trader, as his broker's file has them.
QVector<Fill> a_history(const char* account_id) {
    struct Shape {
        const char* symbol;
        const char* exchange;
        double quantity;
        double price;
    };
    static const Shape kShapes[] = {{"NIFTY29DEC2625000CE", "NFO", 75, 142.35},
                                    {"RELIANCE", "NSE", 120, 1284.5},
                                    {"BANKNIFTY29DEC2658000PE", "NFO", 30, 311.2},
                                    {"TATASTEEL", "NSE", 900, 158.4},
                                    {"INFY", "NSE", 80, 1512.0}};
    QVector<Fill> out;
    QDate day(2026, 10, 5);
    quint32 dice = 7;
    const auto roll = [&dice](int sides) {
        dice = dice * 1103515245u + 12345u;
        return static_cast<int>((dice >> 16) % static_cast<quint32>(sides));
    };
    for (int n = 0; n < 64; ++n) {
        if (n % 2 == 1)
            day = day.addDays(day.dayOfWeek() >= 5 ? 3 : 1);
        const Shape& s = kShapes[roll(5)];
        const bool is_long = roll(4) != 0;
        const double move = (roll(100) - 44) / 1000.0;
        for (int leg = 0; leg < 2; ++leg) {
            Fill f;
            f.account_id = QString::fromLatin1(account_id);
            f.account_name = QStringLiteral("Zerodha main");
            f.broker_id = QStringLiteral("zerodha");
            f.symbol = QString::fromLatin1(s.symbol);
            f.exchange = QString::fromLatin1(s.exchange);
            f.product = QStringLiteral("MIS");
            f.buy = (leg == 0) == is_long;
            f.quantity = s.quantity;
            f.price = qRound((leg == 0 ? s.price : s.price * (1 + (is_long ? move : -move))) * 20) / 20.0;
            f.currency = QStringLiteral("INR");
            f.utc_offset_s = 19800;
            f.time_ms =
                QDateTime(day, QTime(9, 20).addSecs(n % 2 * 9000 + leg * 3600 + roll(1800)), kIst).toMSecsSinceEpoch();
            f.source = kFromFile + QStringLiteral("1796000000000");
            f.fill_id = QStringLiteral("h%1-%2").arg(n).arg(leg);
            f.order_id = f.fill_id;
            out.append(f);
        }
    }
    assign_keys(out);
    return out;
}

} // namespace

class TstTradeJournalScreen : public QObject {
    Q_OBJECT

  public:
    static void initMain() { qputenv("QT_QPA_PLATFORM", "offscreen"); }

  private slots:
    void initTestCase() {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        QVERIFY(dir_.isValid());
        register_migration_v075(); // sent_orders
        register_migration_v077();
        const auto opened = Database::instance().open(dir_.filePath(QStringLiteral("fincept.db")));
        QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());
        day_ = QDate(2026, 12, 1);
        BrokerRegistry::instance().silent.lists = false;
    }
    void cleanupTestCase() { Database::instance().close(); }

    // ── Nothing there yet ──
    void a_journal_that_cannot_be_read() {
        auto& db = Database::instance();
        QVERIFY(db.execute(QStringLiteral("ALTER TABLE journal_notes RENAME TO safe")).is_ok());
        QVERIFY(db.execute(QStringLiteral("CREATE TABLE journal_notes (id INTEGER)")).is_ok());
        TradeJournalScreen screen;
        screen.resize(1400, 850);
        screen.show();
        auto* empty = screen.findChild<ui::EmptyState*>();
        QTRY_VERIFY(button(screen, "TRY AGAIN") && button(screen, "TRY AGAIN")->isVisible());
        QVERIFY(empty->isVisible());
        QVERIFY(db.execute(QStringLiteral("DROP TABLE journal_notes")).is_ok());
        QVERIFY(db.execute(QStringLiteral("ALTER TABLE safe RENAME TO journal_notes")).is_ok());
        button(screen, "TRY AGAIN")->click();
        QTRY_VERIFY(button(screen, "IMPORT TRADE HISTORY"));
    }

    void an_empty_journal_says_how_fills_get_here() {
        auto silent = account("a2", "silent", "Silent account");
        AccountManager::instance().accounts = {account("a1", "zerodha", "Zerodha main"), silent};
        TradeJournalScreen screen;
        screen.resize(1400, 850);
        screen.show();
        QTRY_VERIFY(journal().book(Ledger::Live));
        auto* empty = screen.findChild<ui::EmptyState*>();
        QTRY_VERIFY(empty->isVisible());
        QVERIFY(button(screen, "IMPORT TRADE HISTORY"));
        QVERIFY(!screen.findChild<QTabBar*>(QStringLiteral("tjTabs"))->isVisible());
        // Nothing has been read: it does not say that it records.
        auto* status = screen.findChild<ui::ScreenStatusBar*>();
        QCOMPARE(status->item(QStringLiteral("recording"))->text(), QString("2 NOT READ YET"));
        shoot(screen, "1_empty");
    }

    // ── Recording ──
    void what_a_broker_lists_is_recorded_once() {
        auto& zerodha = BrokerRegistry::instance().zerodha;
        QVector<BrokerFill> list{
            execution("1", "o1", "RELIANCE", "NSE", "MIS", OrderSide::Buy, 100, 1000, at(day_, 9, 20)),
            execution("2", "o2", "RELIANCE", "NSE", "MIS", OrderSide::Sell, 60, 1010, at(day_, 10, 20))};
        zerodha.now_lists(list);
        journal().start();
        QTRY_COMPARE(state_of("a1").recording, Recording::Works);
        QTRY_COMPARE(recorded(), 2);
        read_now(zerodha);
        QCOMPARE(recorded(), 2);
        list.append(execution("3", "o2", "RELIANCE", "NSE", "MIS", OrderSide::Sell, 40, 1010, at(day_, 10, 20, 1)));
        zerodha.now_lists(list);
        read_now(zerodha);
        QTRY_COMPARE(recorded(), 3);
        const auto fills = recorded_fills();
        QCOMPARE(fills.last().account_name, QString("Zerodha main"));
        QCOMPARE(fills.last().source, kFromBroker);
        QVERIFY(state_of("a1").read_at_ms > 0);
    }

    // What the trading screen shows of one account's day.
    void fills_of_an_account() {
        const qint64 day = QDateTime(day_, QTime(0, 0), kIst).toMSecsSinceEpoch();
        const auto today = journal().fills_since(QStringLiteral("a1"), day);
        QCOMPARE(today.fills.size(), 3);
        QCOMPARE(today.costs.size(), 3);
        QCOMPARE(today.fills.first().fill_id, QString("3")); // the newest first
        double total = 0;
        for (const FillCost& cost : today.costs) {
            QVERIFY(cost.kind == FillCost::Kind::Estimated);
            total += cost.total;
        }
        wait_for_book(Ledger::Live);
        QVERIFY(std::abs(total - journal().book(Ledger::Live)->trades.first().charges) < 1e-9);
        // The part of a day costs what it costs as a part of the day.
        const auto later = journal().fills_since(QStringLiteral("a1"), day + 10 * 3'600'000);
        QCOMPARE(later.fills.size(), 2);
        QCOMPARE(later.costs.first().total, today.costs.first().total);
        QVERIFY(journal().fills_since(QStringLiteral("a1"), day + 86'400'000).fills.isEmpty());
        QVERIFY(journal().fills_since(QStringLiteral("a2"), 0).fills.isEmpty());
    }

    void a_broker_without_a_list_is_asked_once() {
        QTRY_COMPARE(state_of("a2").recording, Recording::NotOffered);
        const int asked = BrokerRegistry::instance().silent.asked;
        QCOMPARE(asked, 1);
        journal().read_brokers();
        QTest::qWait(150);
        QCOMPARE(int(BrokerRegistry::instance().silent.asked), asked);
    }

    void a_failure_is_shown_and_passes() {
        auto& zerodha = BrokerRegistry::instance().zerodha;
        zerodha.now_lists({}, QStringLiteral("[TOKEN_EXPIRED] The session has ended"));
        journal().read_brokers();
        QTRY_COMPARE(state_of("a1").recording, Recording::Failed);
        QCOMPARE(state_of("a1").error, QString("The session has ended"));
        QCOMPARE(recorded(), 3);
        AccountManager::instance().unreadable = QStringLiteral("The stored login cannot be read");
        journal().read_brokers();
        QTRY_COMPARE(state_of("a1").error, QString("The stored login cannot be read"));
        AccountManager::instance().unreadable.clear();
        zerodha.now_lists({});
        journal().read_brokers();
        QTRY_COMPARE(state_of("a1").recording, Recording::Works);
        QCOMPARE(recorded(), 3); // an empty list takes nothing away
    }

    // A few seconds after an order was filled the list is read, without anybody asking.
    void a_filled_order_is_looked_up() {
        auto& zerodha = BrokerRegistry::instance().zerodha;
        zerodha.now_lists({execution("9", "o9", "INFY", "NSE", "CNC", OrderSide::Buy, 5, 1500, at(day_, 11, 0))});
        QSignalSpy told(&journal(), &TradeJournalService::fills_changed);
        trading::OrderEvent event;
        event.kind = trading::OrderEventKind::Filled;
        event.order.order_id = QStringLiteral("o9");
        event.order.filled_qty = 5;
        event.filled_now = 5;
        emit trading::OrderWatch::instance().order_changed(QStringLiteral("a1"), event);
        QTRY_COMPARE_WITH_TIMEOUT(recorded(), 4, 9000);
        QCOMPARE(told.count(), 1);
        QCOMPARE(told.first().first().toString(), QString("a1"));
    }

    // The size of a commodity's lot is not known until the broker's list is there; then it is learned.
    void contract_sizes_are_learned() {
        auto& zerodha = BrokerRegistry::instance().zerodha;
        trading::InstrumentService::instance().commodity_lot = 0;
        zerodha.now_lists(
            {execution("20", "o20", "CRUDEOIL19JAN27FUT", "MCX", "NRML", OrderSide::Buy, 1, 6000, at(day_, 12, 0))});
        read_now(zerodha);
        QTRY_COMPARE(recorded(), 5);
        const auto size = []() {
            for (const Fill& f : recorded_fills()) {
                if (f.exchange == QLatin1String("MCX"))
                    return f.multiplier;
            }
            return -1.0;
        };
        QCOMPARE(size(), 0.0);
        trading::InstrumentService::instance().commodity_lot = 1;
        read_now(zerodha);
        QTRY_COMPARE(size(), 100.0);
        QCOMPARE(recorded(), 5);
    }

    // ── On screen ──
    void figures_and_trades() {
        TradeJournalScreen screen;
        screen.resize(1400, 850);
        screen.restore_state({{"period", "all"}, {"ledger", "live"}});
        screen.show();
        QTRY_VERIFY(tile(screen, "TRADES") == QLatin1String("1"));
        // Bought 100 at 1000, sold at 1010, intraday: 1000 less brokerage 40, STT 25.25, exchange 6.17,
        // SEBI 0.20, stamp 3.00 and GST 8.35.
        QCOMPARE(tile(screen, "NET RESULT"), QString("+₹917.03"));
        QCOMPARE(tile(screen, "CHARGES"), QString("₹82.97"));
        QCOMPARE(tile(screen, "WON"), QString("1 of 1")); // one trade is no rate of 100 %
        QCOMPARE(tile(screen, "PROFIT FACTOR"), QString("—"));
        QCOMPARE(tile(screen, "SLIPPAGE"), QString("—"));
        const auto* trades = named<QTableView>(screen, "Trades");
        QVERIFY(trades);
        QTRY_COMPARE(trades->model()->rowCount(), 3); // and two that are open
        auto* which = named<QComboBox>(screen, "Which trades");
        which->setCurrentIndex(2);
        QCOMPARE(trades->model()->rowCount(), 2);
        which->setCurrentIndex(0);
    }

    // Two of the three orders went out from here: one bought half a rupee above the market, one was a stop.
    void slippage_of_the_orders_sent_from_here() {
        auto& sent = SentOrderRepository::instance();
        const auto ms = [this](int hour, int minute, int second) {
            return QDateTime(day_, QTime(hour, minute, second), kIst).toMSecsSinceEpoch();
        };
        QVERIFY(sent.insert({QStringLiteral("a1"), QStringLiteral("o1"), ms(9, 19, 59), 999.5, 0}).is_ok());
        QVERIFY(sent.insert({QStringLiteral("a1"), QStringLiteral("o2"), ms(9, 21, 0), 1020, 0}).is_ok());
        TradeJournalScreen screen;
        screen.resize(1400, 850);
        screen.restore_state({{"period", "all"}, {"tab", "execution"}, {"text", "reliance"}});
        screen.show();
        QTRY_COMPARE(tile(screen, "SLIPPAGE"), QString("-₹50.00"));
        auto* view = screen.findChild<screens::JournalExecutionView*>();
        QVERIFY(view->isVisible());
        const auto* table = named<QTableView>(screen, "Breakdown of the slippage");
        QVERIFY(table->isVisible());
        QCOMPARE(column(table, 0), QStringList("Market"));
        QCOMPARE(column(table, 1), QStringList("1")); // of three
        QCOMPARE(column(table, 4), QStringList("-5.0 bp"));
        shoot(screen, "11_execution");
        const Trade trade = journal().book(Ledger::Live)->trades.first();
        QCOMPARE(trade.slippage, -50.0);
        QCOMPARE(trade.slippage_fills, 1);
        // Nothing to measure: it says why.
        screen.open_section(QString(), QStringLiteral("infy"));
        QCOMPARE(tile(screen, "SLIPPAGE"), QString("—"));
        QVERIFY(!table->isVisible());
        shoot(screen, "13_not_measured");
    }

    void notes_save_themselves() {
        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}});
        screen.open_section(QStringLiteral("trades"), QStringLiteral("reliance"));
        screen.resize(1400, 850);
        screen.show();
        const auto* trades = named<QTableView>(screen, "Trades");
        QTRY_COMPARE(trades->model()->rowCount(), 1);
        auto* stop = named<QLineEdit>(screen, "Planned stop");
        auto* tags = named<QLineEdit>(screen, "Tags");
        auto* setup = named<QComboBox>(screen, "Setup");
        auto* text = named<QPlainTextEdit>(screen, "Notes on the trade");
        QVERIFY(stop && tags && setup && text);
        setup->setEditText(QStringLiteral("Opening range"));
        QTest::keyClicks(tags, QStringLiteral("#news, late"));
        QTest::keyClicks(stop, QStringLiteral("995"));
        text->setPlainText(QStringLiteral("Waited for the retest."));
        const auto stored = []() { return TradeJournalRepository::instance().notes().value(); };
        QTRY_COMPARE_WITH_TIMEOUT(stored().size(), 1, 4000);
        const Note note = *stored().cbegin();
        QCOMPARE(note.setup, QString("Opening range"));
        QCOMPARE(note.tags, QStringList({"news", "late"}));
        QCOMPARE(note.stop.value(), 995.0);
        QCOMPARE(note.text, QString("Waited for the retest."));
        // 917.03 made with 500 at risk.
        QTRY_COMPARE(tile(screen, "AVG R"), QString("+1.83"));
        // What cannot be read as a price is not saved as one.
        stop->clear();
        QTest::keyClicks(stop, QStringLiteral("abc"));
        QVERIFY(stop->property("wrong").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!stored().cbegin()->stop.has_value(), 4000);
        QTRY_COMPARE(tile(screen, "AVG R"), QString("—"));
        // Typed and left at once: nothing is lost.
        text->setPlainText(QStringLiteral("Second thought."));
        screen.hide();
        QCOMPARE(stored().cbegin()->text, QString("Second thought."));
    }

    void filters() {
        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}});
        screen.resize(1400, 850);
        screen.show();
        QTRY_COMPARE(tile(screen, "TRADES"), QString("1"));
        QVERIFY(screen.open_section(QStringLiteral("tab:trades"), QStringLiteral("#news")));
        QCOMPARE(tile(screen, "TRADES"), QString("1"));
        QVERIFY(screen.open_section(QString(), QStringLiteral("nothing like it")));
        auto* empty = screen.findChild<ui::EmptyState*>();
        QVERIFY(empty->isVisible());
        shoot(screen, "12_no_match");
        // A month without trades is still a month in the calendar, and the way there stays open.
        auto* tabs = screen.findChild<QTabBar*>(QStringLiteral("tjTabs"));
        QVERIFY(tabs->isVisible());
        tabs->setCurrentIndex(1);
        QVERIFY(!empty->isVisible() && screen.findChild<screens::JournalCalendarView*>()->isVisible());
        tabs->setCurrentIndex(2);
        QVERIFY(empty->isVisible());
        button(screen, "SHOW ALL TRADES")->click();
        QVERIFY(!empty->isVisible());
        QCOMPARE(tile(screen, "TRADES"), QString("1"));
        QVERIFY(!screen.open_section(QStringLiteral("no such tab"), {}));
        const QVariantMap state = screen.save_state();
        QCOMPARE(state.value("period").toString(), QString("all"));
        QCOMPARE(state.value("text").toString(), QString());
    }

    // ── A file ──
    void importing_a_tradebook() {
        const QString path = dir_.filePath(QStringLiteral("tradebook.csv"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "symbol,isin,trade_date,exchange,segment,series,trade_type,auction,quantity,price,trade_id,order_id,order_"
            "execution_time\r\n"
            "TCS,INE467B01029,2026-11-02,NSE,EQ,EQ,buy,false,10.000000,4000.000000,501,601,2026-11-02T09:30:00\r\n"
            "TCS,INE467B01029,2026-11-05,NSE,EQ,EQ,sell,false,10.000000,4100.000000,502,602,2026-11-05T10:30:00\r\n"
            "RELIANCE,INE002A01018,2026-12-01,NSE,EQ,EQ,buy,false,100.000000,1000.000000,1,o1,2026-12-01T09:20:00\r\n"
            "TCS,INE467B01029,2026-11-05,NSE,EQ,EQ,hold,false,10.000000,4100.000000,503,602,2026-11-05T10:30:00\r\n");
        file.close();
        screens::JournalImportDialog dialog(nullptr);
        dialog.show();
        dialog.open_file(path);
        QTRY_VERIFY(button(dialog, "IMPORT 2"));
        shoot(dialog, "2_import");
        const auto* rows = named<QTableView>(dialog, "Executions in the file");
        QCOMPARE(rows->model()->rowCount(), 3);
        QCOMPARE(column(rows, 6), QStringList({"new", "new", "already recorded"}));
        QCOMPARE(named<QTableView>(dialog, "Rows that were not taken")->model()->rowCount(), 1);
        const int before = recorded();
        button(dialog, "IMPORT 2")->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.imported(), 2);
        QCOMPARE(recorded(), before + 2);
        QCOMPARE(journal().imports().size(), 1);
        QVERIFY(journal().remove_import(dialog.source()).is_ok());
        QCOMPARE(recorded(), before);
        QVERIFY(journal().imports().isEmpty());
        // What a broker reported stays, whoever asks.
        QVERIFY(journal().remove_fills(recorded_fills()).is_ok());
        QCOMPARE(recorded(), before);
    }

    void a_file_that_cannot_be_read() {
        screens::JournalImportDialog dialog(nullptr);
        dialog.open_file(dir_.filePath(QStringLiteral("missing.csv")));
        QTRY_VERIFY(!button(dialog, "IMPORT")->isEnabled());
        bool said = false;
        QTest::qWait(200);
        for (const auto* label : dialog.findChildren<QLabel*>())
            said = said || label->text().startsWith(QLatin1String("The file cannot be read"));
        QVERIFY(said);
    }

    // ── What is missing ──
    void a_purchase_the_journal_never_saw() {
        auto& zerodha = BrokerRegistry::instance().zerodha;
        zerodha.now_lists({execution("30", "o30", "SBIN", "NSE", "CNC", OrderSide::Sell, 10, 800, at(day_, 13, 0))});
        read_now(zerodha);
        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}, {"text", "sbin"}});
        screen.resize(1400, 850);
        screen.show();
        QTRY_VERIFY(button(screen, "ENTER THE PURCHASE") && button(screen, "ENTER THE PURCHASE")->isVisible());
        QCOMPARE(tile(screen, "TRADES"), QString("0")); // no result is no trade in the figures
        shoot(screen, "3_entry_missing");

        Fill draft;
        draft.account_id = QStringLiteral("a1");
        draft.symbol = QStringLiteral("SBIN");
        draft.exchange = QStringLiteral("NSE");
        draft.product = QStringLiteral("CNC");
        draft.quantity = 10;
        draft.time_ms = QDateTime(day_.addDays(-20), QTime(10, 0), kIst).toMSecsSinceEpoch();
        draft.utc_offset_s = 19800;
        screens::JournalFillDialog dialog(draft, true, QStringLiteral("When?"), nullptr);
        auto* price = named<QLineEdit>(dialog, "Price");
        QVERIFY(!button(dialog, "ADD")->isEnabled());
        price->setText(QStringLiteral("x"));
        QVERIFY(!button(dialog, "ADD")->isEnabled());
        price->setText(QStringLiteral("700"));
        dialog.show();
        shoot(dialog, "4_fill");
        button(dialog, "ADD")->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QTRY_COMPARE(tile(screen, "TRADES"), QString("1"));
        // 1,000 less 15 of tax, 1.05 stamp duty, 0.46 to the exchange, 0.015 to SEBI and 0.086 GST.
        QCOMPARE(tile(screen, "NET RESULT"), QString("+₹983.39"));
        const auto fills = recorded_fills();
        const auto entered =
            std::find_if(fills.cbegin(), fills.cend(), [](const Fill& f) { return f.source == kByHand; });
        QVERIFY(entered != fills.cend());
        QCOMPARE(entered->time_ms, draft.time_ms);
        QCOMPARE(entered->currency, QString("INR"));
    }

    void a_contract_of_unknown_size() {
        Trade trade;
        trade.account_id = QStringLiteral("a1");
        trade.symbol = QStringLiteral("CRUDEOIL19JAN27FUT");
        trade.exchange = QStringLiteral("MCX");
        trade.currency = QStringLiteral("INR");
        trade.multiplier = 0;
        trade.avg_entry = 6000;
        trade.avg_exit = 6010;
        trade.exit_quantity = 1;
        screens::JournalSizeDialog dialog(trade, nullptr);
        QCOMPARE(named<QLineEdit>(dialog, "Value of one point")->text(), QString("100")); // one lot
        dialog.show();
        shoot(dialog, "5_size");
        named<QLineEdit>(dialog, "Value of one point")->setText(QStringLiteral("10"));
        button(dialog, "USE THIS SIZE")->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        // It counts for what is recorded later too, against what the broker's list says.
        auto& zerodha = BrokerRegistry::instance().zerodha;
        zerodha.now_lists(
            {execution("21", "o21", "CRUDEOIL19JAN27FUT", "MCX", "NRML", OrderSide::Sell, 1, 6010, at(day_, 14, 0))});
        read_now(zerodha);
        int contracts = 0;
        for (const Fill& f : recorded_fills()) {
            if (f.exchange != QLatin1String("MCX"))
                continue;
            QCOMPARE(f.multiplier, 10.0);
            ++contracts;
        }
        QCOMPARE(contracts, 2);
    }

    void brokerage_of_ones_own() {
        screens::JournalPlanDialog dialog(QStringLiteral("zerodha"), nullptr);
        dialog.show();
        shoot(dialog, "6_brokerage");
        auto* cap = named<QLineEdit>(dialog, "At most per order");
        QCOMPARE(cap->text(), QString("20"));
        named<QLineEdit>(dialog, "Percent of the value")->setText(QStringLiteral("30")); // meant as 0.3?
        button(dialog, "SAVE")->click();
        QVERIFY(dialog.isVisible());
        named<QLineEdit>(dialog, "Percent of the value")->setText(QStringLiteral("0"));
        button(dialog, "SAVE")->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(trading::charges::own_brokerage_plan(QStringLiteral("zerodha")).value().percent, 0.0);
        QCOMPARE(trading::charges::own_brokerage_plan(QStringLiteral("zerodha")).value().max_per_order, 20.0);
        QVERIFY(trading::charges::save_brokerage_plan(QStringLiteral("zerodha"), std::nullopt).is_ok());
    }

    // ── Paper, and more than one currency ──
    void paper_is_another_book() {
        auto& books = trading::paper_books();
        trading::PtPortfolio p;
        p.id = QStringLiteral("p1");
        p.name = QStringLiteral("My paper book");
        p.currency = QStringLiteral("USD");
        books.portfolios = {p};
        const auto trade = [](const char* id, const char* side, double price, const char* time) {
            trading::PtTrade t;
            t.id = QString::fromLatin1(id);
            t.symbol = QStringLiteral("BTC/USDT");
            t.side = QString::fromLatin1(side);
            t.price = price;
            t.quantity = 0.5;
            t.timestamp = QString::fromLatin1(time);
            return t;
        };
        books.trades[p.id] = {trade("t1", "buy", 90000, "2026-12-01T10:00:00Z"),
                              trade("t2", "sell", 91000, "2026-12-01T12:00:00Z")};
        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}, {"ledger", "paper"}});
        screen.resize(1400, 850);
        screen.show();
        QTRY_COMPARE(tile(screen, "TRADES"), QString("1"));
        // 500 less the engine's fee of a thousandth on both sides.
        QVERIFY2(tile(screen, "NET RESULT").contains(QLatin1String("409.5")), qPrintable(tile(screen, "NET RESULT")));
        // A new paper fill shows up by itself.
        books.trades[p.id] +=
            {trade("t3", "buy", 90000, "2026-12-02T10:00:00Z"), trade("t4", "sell", 89000, "2026-12-02T12:00:00Z")};
        EventBus::instance().publish(QStringLiteral("paper_trading.order_filled"));
        QTRY_COMPARE_WITH_TIMEOUT(tile(screen, "TRADES"), QString("2"), 4000);
        for (const Fill& f : recorded_fills())
            QVERIFY(!f.paper); // none of it is copied
    }

    void currencies_are_never_added() {
        auto& ibkr = BrokerRegistry::instance().ibkr;
        ibkr.now_lists({execution("71", "x1", "AAPL", "NASDAQ", "", OrderSide::Buy, 10, 190,
                                  QStringLiteral("2026-12-01T15:00:00Z")),
                        execution("72", "x2", "AAPL", "NASDAQ", "", OrderSide::Sell, 10, 200,
                                  QStringLiteral("2026-12-01T16:00:00Z"))});
        AccountManager::instance().accounts.append(account("u1", "ibkr", "IBKR"));
        emit AccountManager::instance().connection_state_changed(QStringLiteral("u1"), ConnectionState::Connected);
        QTRY_COMPARE_WITH_TIMEOUT(state_of("u1").recording, Recording::Works, 8000);
        wait_for_book(Ledger::Live);
        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}});
        screen.resize(1400, 850);
        screen.show();
        QTRY_VERIFY(tile(screen, "NET RESULT").contains(QChar(0x20B9))); // rupees: most trades are in them
        const QString rupees = tile(screen, "NET RESULT");
        screen.restore_state({{"period", "all"}, {"currency", "USD"}});
        QTRY_COMPARE(tile(screen, "NET RESULT"), QString("+$100.00"));
        QCOMPARE(tile(screen, "TRADES"), QString("1"));
        screen.restore_state({{"period", "all"}, {"account", "u1"}});
        QTRY_COMPARE(tile(screen, "NET RESULT"), QString("+$100.00"));
        screen.restore_state({{"period", "all"}});
        QTRY_COMPARE(tile(screen, "NET RESULT"), rupees);
    }

    // ── Many trades: the views, and that they agree ──
    void the_views_of_a_history() {
        const auto added = journal().add_fills(a_history("a1"));
        QVERIFY(added.is_ok());
        QCOMPARE(added.value(), 128);
        int n = 0;
        wait_for_book(Ledger::Live);
        const char* setups[] = {"Opening range", "Pullback", "Breakout", ""};
        const auto book = journal().book(Ledger::Live);
        for (const Trade& t : book->trades) {
            Note note;
            note.setup = QString::fromLatin1(setups[n++ % 4]);
            if (t.has_result() && !note.setup.isEmpty()) {
                note.stop = t.avg_entry * (t.is_long ? 0.99 : 1.01);
                QVERIFY(journal().save_note(t, note).is_ok());
            }
        }
        wait_for_book(Ledger::Live);

        TradeJournalScreen screen;
        screen.restore_state({{"period", "all"}});
        screen.resize(1500, 900);
        screen.show();
        QTRY_VERIFY(tile(screen, "TRADES").toInt() >= 60);
        const int count = tile(screen, "TRADES").toInt();
        QVERIFY(tile(screen, "WON").endsWith(QLatin1Char('%'))); // enough of them for a rate
        shoot(screen, "7_trades");

        QVERIFY(screen.open_section(QStringLiteral("reports"), {}));
        const auto* report = named<QTableView>(screen, "Breakdown of the results");
        auto* by = named<QComboBox>(screen, "Break the results down by");
        for (int i = 0; i < by->count(); ++i) {
            by->setCurrentIndex(i);
            int sum = 0;
            for (const QString& trades : column(report, 1))
                sum += trades.toInt();
            QCOMPARE(sum, count);
        }
        by->setCurrentIndex(0);
        shoot(screen, "8_reports");
        // A group's trades alone.
        auto* reports = screen.findChild<screens::JournalReportsView*>();
        emit reports->group_chosen(GroupBy::Setup, QStringLiteral("Pullback"));
        QVERIFY(tile(screen, "TRADES").toInt() < count);
        QVERIFY(button(screen, "SETUP: Pullback  ×"));
        button(screen, "SETUP: Pullback  ×")->click();
        QCOMPARE(tile(screen, "TRADES").toInt(), count);

        QVERIFY(screen.open_section(QStringLiteral("calendar"), {}));
        auto* calendar = screen.findChild<screens::JournalCalendarView*>();
        calendar->set_month(QDate(2026, 10, 1));
        double month = 0;
        int days = 0;
        const auto* grid = calendar->findChild<ui::HeatmapGrid*>();
        QCOMPARE(grid->format_value(-250), QString("-₹250.00")); // the grid's own format is a percentage
        for (const ui::TreemapItem& day : grid->items()) {
            month += std::isnan(day.value) ? 0 : day.value;
            days += day.sublabel.isEmpty() ? 0 : 1;
        }
        QCOMPARE(days, 20);
        QVERIFY(std::abs(month + 9440.15) < 0.005);
        shoot(screen, "9_calendar");
        emit calendar->day_chosen(QDate(2026, 10, 6));
        QVERIFY(tile(screen, "TRADES").toInt() > 0);
        QVERIFY(tile(screen, "TRADES").toInt() <= 3);
        QCOMPARE(screen.save_state().value("period").toString(), QString("custom"));
        QCOMPARE(screen.save_state().value("from").toString(), QString("2026-10-06"));

        screen.restore_state({{"period", "all"}, {"tab", "curve"}});
        QTRY_COMPARE(tile(screen, "TRADES").toInt(), count);
        shoot(screen, "10_curve");
        QEvent language(QEvent::LanguageChange);
        QCoreApplication::sendEvent(&screen, &language);
        QCOMPARE(tile(screen, "TRADES").toInt(), count);
    }

  private:
    QTemporaryDir dir_;
    QDate day_;
};

QTEST_MAIN(TstTradeJournalScreen)
#include "tst_trade_journal_screen.moc"
