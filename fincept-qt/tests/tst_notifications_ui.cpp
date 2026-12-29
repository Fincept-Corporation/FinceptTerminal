// tst_notifications_ui — what the user sees of a notification: the pop-ups (DesktopNotifier,
// NotifToast), the bell in the status bar (NotifBell) and its list (NotifPanel).
//
// Real: those four, WindowRegistry, ToastService and the notification history with its
// deliveries (NotificationOutbox). Stood in for: the main window, the lock and the settings
// (tests/stubs), and NotificationService's list of channels (below).

#include "app/WindowFrame.h"
#include "auth/InactivityGuard.h"
#include "core/window/WindowRegistry.h"
#include "services/notifications/NotificationOutbox.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/notifications/DesktopNotifier.h"
#include "ui/notifications/NotificationService.h"
#include "ui/widgets/NotifBell.h"
#include "ui/widgets/NotifPanel.h"
#include "ui/widgets/NotifToast.h"

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>
#include <QtTest>

using namespace fincept;
using namespace fincept::notifications;
using fincept::ui::DesktopNotifier;
using fincept::ui::NotifBell;
using fincept::ui::NotifPanel;
using fincept::ui::NotifToast;
using fincept::ui::ToastService;

namespace {

/// A channel whose answer the test chooses.
class FakeChannel : public INotificationProvider {
  public:
    FakeChannel(QString id, QString name) : id_(std::move(id)), name_(std::move(name)) {}
    QString provider_id() const override { return id_; }
    QString display_name() const override { return name_; }
    QString icon() const override { return {}; }
    bool is_configured() const override { return true; }
    bool is_enabled() const override { return true; }
    void send(const NotificationRequest&, DeliveryCallback cb) override {
        if (answer)
            cb(*answer);
        else
            open.append(std::move(cb));
    }
    void load_config() override {}
    void save_config() override {}

    std::optional<DeliveryOutcome> answer;
    QList<DeliveryCallback> open; ///< asked while there was no answer
  private:
    QString id_;
    QString name_;
};

FakeChannel* slack = nullptr;
FakeChannel* mail = nullptr;

NotificationRecord old_record() {
    NotificationRecord r;
    r.request.title = QStringLiteral("From the last run");
    r.request.message = QStringLiteral("TSLA: Price at or below 200.00");
    r.received_at = QDateTime::currentDateTime().addDays(-3);
    r.request.timestamp = r.received_at;
    return r;
}

} // namespace

// NotificationService over its real outbox, with the channels of this test.
namespace fincept::notifications {

NotificationService& NotificationService::instance() {
    static NotificationService s;
    return s;
}
NotificationService::NotificationService() {
    outbox_ = std::make_unique<NotificationOutbox>(NotificationOutbox::Environment{
        [this](const QString& id) { return provider(id); },
        [] { return Result<QString>::ok(NotificationOutbox::to_json({old_record()})); },
        [](const QString&) { return Result<void>::ok(); }});
    connect(outbox_.get(), &NotificationOutbox::delivery_changed, this, &NotificationService::delivery_changed);
}
NotificationService::~NotificationService() = default;
void NotificationService::send(const NotificationRequest& req) {
    const NotificationRecord record = outbox_->add(req, providers(), false);
    emit notification_received(record);
    emit unread_count_changed(outbox_->unread_count());
}
const QVector<NotificationRecord>& NotificationService::history() const {
    return outbox_->history();
}
int NotificationService::unread_count() const {
    return outbox_->unread_count();
}
void NotificationService::mark_read(int id) {
    if (outbox_->mark_read(id))
        emit unread_count_changed(outbox_->unread_count());
}
void NotificationService::mark_all_read() {
    outbox_->mark_all_read();
    emit unread_count_changed(0);
}
void NotificationService::clear_history() {
    if (!outbox_->clear())
        return;
    emit history_cleared();
    emit unread_count_changed(outbox_->unread_count());
}
QVector<INotificationProvider*> NotificationService::providers() const {
    QVector<INotificationProvider*> out;
    for (FakeChannel* c : {slack, mail}) {
        if (c)
            out.append(c);
    }
    return out;
}
INotificationProvider* NotificationService::provider(const QString& id) const {
    for (INotificationProvider* p : providers()) {
        if (p->provider_id() == id)
            return p;
    }
    return nullptr;
}

} // namespace fincept::notifications

namespace {

QList<NotifToast*> popups() {
    QList<NotifToast*> out;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* t = qobject_cast<NotifToast*>(w); t && t->isVisible())
            out.append(t);
    }
    std::sort(out.begin(), out.end(), [](QWidget* a, QWidget* b) { return a->y() < b->y(); });
    return out;
}

QString text_of(QWidget* w, const char* name) {
    const auto* l = w->findChild<QLabel*>(QLatin1String(name));
    return l ? l->text() : QString();
}

QStringList texts_of(QWidget* w, const char* name) {
    QStringList out;
    for (const QLabel* l : w->findChildren<QLabel*>(QLatin1String(name)))
        out << l->text();
    return out;
}

void raise_notification(const QString& title, const QString& message, NotifTrigger trigger = NotifTrigger::PriceAlert) {
    NotificationRequest req;
    req.title = title;
    req.message = message;
    req.level = NotifLevel::Alert;
    req.trigger = trigger;
    NotificationService::instance().send(req);
}

void post(const QString& message, const QString& source = QStringLiteral("test")) {
    ToastService::instance().post(ToastService::Severity::Warning, message, source);
}

} // namespace

class TstNotificationsUi : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void cleanup();

    void the_bell_counts_what_the_last_run_left();
    void a_message_pops_up_inside_the_window_in_use();
    void it_follows_the_user_to_another_window();
    void pop_ups_stack_and_the_sixth_waits();
    void an_alert_of_the_watchlist_shows_once_and_obeys_its_switch();
    void a_scan_that_arrives_twice_shows_once();
    void a_scan_obeys_the_switches();
    void a_locked_terminal_hides_the_account();
    void a_click_closes_it_and_marks_it_read();
    void a_pop_up_is_as_tall_as_its_text();
    void a_message_for_the_system_shows_without_a_tray();
    void the_list_shows_dates_and_deliveries();
    void a_row_is_read_by_clicking_it();
    void a_click_on_the_bell_closes_the_list();
    void clearing_asks_first();
    void old_ones_are_shown_on_request();
    void the_list_follows_a_delivery(); // last: its notification keeps waiting, so it cannot be cleared

  private:
    void close_popups();
    NotifPanel* open_list();

    WindowFrame first_{1};
    WindowFrame second_{2};
    NotifBell* bell_ = nullptr;
};

void TstNotificationsUi::initTestCase() {
    for (WindowFrame* w : {&first_, &second_}) {
        w->setCentralWidget(new QWidget);
        WindowRegistry::instance().register_frame(w);
    }
    // Side by side on the one (offscreen) monitor.
    const QRect room = QGuiApplication::primaryScreen()->availableGeometry();
    QVERIFY(room.width() >= 800);
    first_.setGeometry(0, 0, 400, room.height());
    second_.setGeometry(400, 0, 400, room.height());
    bell_ = new NotifBell(first_.centralWidget());
    bell_->setGeometry(300, room.height() - 30, 90, 24);
    second_.show();
    first_.show();
    first_.activateWindow();
    QTRY_COMPARE(QApplication::activeWindow(), static_cast<QWidget*>(&first_));
    DesktopNotifier::instance().init();
}

void TstNotificationsUi::close_popups() {
    for (NotifToast* p : popups())
        QTest::mouseClick(p, Qt::LeftButton);
}

void TstNotificationsUi::cleanup() {
    while (!popups().isEmpty())
        close_popups();
    if (auto* list = first_.findChild<NotifPanel*>())
        list->hide();
    auth::InactivityGuard::instance().locked = false;
    SettingsRepository::instance().remove(QStringLiteral("notifications.inapp"));
    SettingsRepository::instance().remove(QStringLiteral("notifications.price_alerts"));
    delete slack;
    delete mail;
    slack = mail = nullptr;
    NotificationService::instance().mark_all_read();
}

void TstNotificationsUi::the_bell_counts_what_the_last_run_left() {
    QCOMPARE(bell_->text(), QStringLiteral("ALERTS [1]"));
    QVERIFY(bell_->accessibleName().contains(QLatin1Char('1')));
    NotificationService::instance().mark_all_read();
    QCOMPARE(bell_->text(), QStringLiteral("ALERTS"));
}

void TstNotificationsUi::a_message_pops_up_inside_the_window_in_use() {
    post(QStringLiteral("Inside"));
    QCOMPARE(popups().size(), 1);
    const NotifToast* popup = popups().constFirst();
    QCOMPARE(text_of(popups().constFirst(), "notifToastText"), QStringLiteral("Inside"));
    const QWidget* inside = first_.centralWidget();
    const QRect area(inside->mapToGlobal(QPoint(0, 0)), inside->size());
    QVERIFY2(area.contains(popup->geometry()), "the pop-up lies outside the window in use");
    QVERIFY(popup->geometry().right() > area.right() - 20);
    QVERIFY(QApplication::activeWindow() == &first_); // it took nothing away
}

void TstNotificationsUi::it_follows_the_user_to_another_window() {
    second_.activateWindow();
    QTRY_COMPARE(QApplication::activeWindow(), static_cast<QWidget*>(&second_));
    post(QStringLiteral("There"));
    QCOMPARE(popups().size(), 1);
    QVERIFY(popups().constFirst()->x() >= second_.x());
    first_.activateWindow();
    QTRY_COMPARE(QApplication::activeWindow(), static_cast<QWidget*>(&first_));
    post(QStringLiteral("Here"));
    QCOMPARE(popups().size(), 2);
    int here = 0;
    for (const NotifToast* p : popups())
        here += p->x() < second_.x() ? 1 : 0;
    QCOMPARE(here, 1); // the first one stayed where it was
}

void TstNotificationsUi::pop_ups_stack_and_the_sixth_waits() {
    for (int i = 0; i < 7; ++i)
        post(QStringLiteral("Alert %1").arg(i));
    const QList<NotifToast*> shown = popups();
    QCOMPARE(shown.size(), 5);
    for (int i = 0; i < shown.size(); ++i) {
        QCOMPARE(text_of(shown.at(i), "notifToastText"), QStringLiteral("Alert %1").arg(i));
        if (i > 0)
            QVERIFY(shown.at(i)->geometry().top() > shown.at(i - 1)->geometry().bottom());
    }
    QTest::mouseClick(shown.at(1), Qt::LeftButton);
    // The next one takes the free place; the others did not move.
    QCOMPARE(popups().size(), 5);
    QCOMPARE(text_of(popups().at(0), "notifToastText"), QStringLiteral("Alert 0"));
    QCOMPARE(text_of(popups().at(1), "notifToastText"), QStringLiteral("Alert 5"));
    QCOMPARE(text_of(popups().at(2), "notifToastText"), QStringLiteral("Alert 2"));
}

void TstNotificationsUi::an_alert_of_the_watchlist_shows_once_and_obeys_its_switch() {
    // WatchlistAlertService tells both services; the switch only stops the second.
    const QString text = QStringLiteral("AAPL: Price at or above 180.00 — last 181.20 (+1.10%)");
    raise_notification(QStringLiteral("Watchlist alert: AAPL"), text);
    post(text, QStringLiteral("scan:watchlist-alert:7"));
    QCOMPARE(popups().size(), 1);
    QCOMPARE(text_of(popups().constFirst(), "notifToastTitle"), QStringLiteral("Watchlist alert: AAPL"));
    close_popups();
    post(QStringLiteral("MSFT: New 52-week high"), QStringLiteral("scan:watchlist-alert:8"));
    post(QStringLiteral("ALERT \"oil\"\nOPEC cuts"), QStringLiteral("scan:news-rule:3"));
    QVERIFY(popups().isEmpty());
}

void TstNotificationsUi::a_scan_that_arrives_twice_shows_once() {
    post(QStringLiteral("NVDA — RSI below 30"), QStringLiteral("scan:w1"));
    raise_notification(QStringLiteral("Alert: Oversold"), QStringLiteral("NVDA — RSI below 30"));
    QCOMPARE(popups().size(), 1);
}

void TstNotificationsUi::a_scan_obeys_the_switches() {
    auto& settings = SettingsRepository::instance();
    settings.set(QStringLiteral("notifications.price_alerts"), QStringLiteral("0"));
    post(QStringLiteral("AMD — crossed its 50-day average"), QStringLiteral("scan:w2"));
    QVERIFY(popups().isEmpty());
    settings.set(QStringLiteral("notifications.price_alerts"), QStringLiteral("1"));
    settings.set(QStringLiteral("notifications.inapp"), QStringLiteral("0"));
    post(QStringLiteral("AMD — crossed its 50-day average"), QStringLiteral("scan:w2"));
    QVERIFY(popups().isEmpty());
    // Not an alert: an error is told whatever the alert switches say.
    post(QStringLiteral("The report could not be saved"));
    QCOMPARE(popups().size(), 1);
}

void TstNotificationsUi::a_locked_terminal_hides_the_account() {
    auth::InactivityGuard::instance().locked = true;
    raise_notification(QStringLiteral("Order filled"), QStringLiteral("BUY 10 AAPL at 180.00"), NotifTrigger::OrderFill);
    QCOMPARE(popups().size(), 1);
    NotifToast* order = popups().constFirst();
    QVERIFY(!text_of(order, "notifToastTitle").contains(QLatin1String("Order")));
    QVERIFY(!text_of(order, "notifToastText").contains(QLatin1String("AAPL")));
    QVERIFY(!order->accessibleDescription().contains(QLatin1String("AAPL")));
    QVERIFY(!order->toolTip().contains(QLatin1String("AAPL")));
    raise_notification(QStringLiteral("Watchlist alert: AAPL"), QStringLiteral("AAPL: Price at or above 180.00"));
    QCOMPARE(popups().size(), 2);
    QVERIFY(text_of(popups().at(1), "notifToastText").contains(QLatin1String("180.00")));
}

void TstNotificationsUi::a_click_closes_it_and_marks_it_read() {
    raise_notification(QStringLiteral("One"), QStringLiteral("first"));
    raise_notification(QStringLiteral("Two"), QStringLiteral("second"));
    QCOMPARE(NotificationService::instance().unread_count(), 2);
    QCOMPARE(bell_->text(), QStringLiteral("ALERTS [2]"));
    QTest::mouseClick(popups().constFirst(), Qt::LeftButton);
    QCOMPARE(popups().size(), 1);
    QCOMPARE(NotificationService::instance().unread_count(), 1);
    QVERIFY(NotificationService::instance().history().at(1).read);
}

void TstNotificationsUi::a_pop_up_is_as_tall_as_its_text() {
    raise_notification(QStringLiteral("A title that is so long that it needs a second line of the pop-up window"),
                       QStringLiteral("word ").repeated(60) + QStringLiteral("<b>not bold</b> & co"));
    QCOMPARE(popups().size(), 1);
    NotifToast* popup = popups().constFirst();
    for (const QLabel* l : popup->findChildren<QLabel*>()) {
        QVERIFY2(l->height() >= l->heightForWidth(l->width()),
                 qPrintable(QStringLiteral("%1 is cut: %2 of %3").arg(l->objectName()).arg(l->height())
                                .arg(l->heightForWidth(l->width()))));
        QVERIFY(popup->rect().contains(l->geometry()));
    }
    QVERIFY(text_of(popup, "notifToastText").contains(QLatin1String("<b>not bold</b> & co")));
    QVERIFY(popup->toolTip().isEmpty());

    raise_notification(QStringLiteral("Long"), QStringLiteral("word ").repeated(200));
    QCOMPARE(popups().size(), 2);
    QVERIFY(text_of(popups().at(1), "notifToastText").endsWith(QChar(0x2026)));
    QVERIFY(popups().at(1)->toolTip().size() >= 1000);
}

void TstNotificationsUi::a_message_for_the_system_shows_without_a_tray() {
    DesktopNotifier::instance().notify(QStringLiteral("Agent run finished"), QStringLiteral("Done"), 1);
    QCOMPARE(popups().size(), 1);
    QCOMPARE(text_of(popups().constFirst(), "notifToastTitle"), QStringLiteral("Agent run finished"));
}

NotifPanel* TstNotificationsUi::open_list() {
    if (auto* open = first_.findChild<NotifPanel*>(); !open || !open->isVisible())
        QTest::mouseClick(bell_, Qt::LeftButton);
    return first_.findChild<NotifPanel*>();
}

void TstNotificationsUi::the_list_shows_dates_and_deliveries() {
    slack = new FakeChannel(QStringLiteral("slack"), QStringLiteral("Slack"));
    slack->answer = DeliveryOutcome{true, {}, false, 0};
    mail = new FakeChannel(QStringLiteral("email"), QStringLiteral("Email"));
    mail->answer = DeliveryOutcome{false, QStringLiteral("wrong password"), false, 0};
    raise_notification(QStringLiteral("Today"), QStringLiteral("a & b"));
    QTRY_COMPARE(NotificationService::instance().history().constFirst().deliveries.at(1).state, DeliveryState::Failed);
    QTRY_COMPARE(NotificationService::instance().history().constFirst().deliveries.at(0).state,
                 DeliveryState::Delivered);

    NotifPanel* list = open_list();
    QVERIFY(list && list->isVisible());
    QVERIFY(QGuiApplication::primaryScreen()->availableGeometry().contains(list->geometry()));
    const QStringList titles = texts_of(list, "notifRowTitle");
    QCOMPARE(titles.constFirst(), QStringLiteral("Today"));
    QCOMPARE(titles.constLast(), QStringLiteral("From the last run"));
    const QStringList times = texts_of(list, "notifRowTime");
    QCOMPARE(times.constFirst().size(), 5); // 14:35
    QVERIFY2(times.constLast().size() > 5, "a notification of another day needs its date");
    QCOMPARE(texts_of(list, "notifRowDelivered"), QStringList{QStringLiteral("Delivered to Slack")});
    QCOMPARE(texts_of(list, "notifRowFailed"),
             QStringList{QStringLiteral("Email: not delivered. Reason: wrong password")});
}

void TstNotificationsUi::the_list_follows_a_delivery() {
    slack = new FakeChannel(QStringLiteral("slack"), QStringLiteral("Slack"));
    raise_notification(QStringLiteral("Moving"), QStringLiteral("on"));
    QTRY_COMPARE(slack->open.size(), 1);
    NotifPanel* list = open_list();
    QCOMPARE(texts_of(list, "notifRowPending"), QStringList{QStringLiteral("Slack: being sent")});
    slack->open.takeFirst()(DeliveryOutcome{false, QStringLiteral("timed out"), true, 0});
    QTRY_VERIFY(texts_of(list, "notifRowPending").value(0).startsWith(
        QStringLiteral("Slack: not delivered yet, next attempt at ")));
    QVERIFY(texts_of(list, "notifRowPending").value(0).endsWith(QStringLiteral("Reason: timed out")));
}

void TstNotificationsUi::a_row_is_read_by_clicking_it() {
    raise_notification(QStringLiteral("Unread"), QStringLiteral("text"));
    NotifPanel* list = open_list();
    auto* row = list->findChild<QFrame*>(QStringLiteral("notifRow"));
    QVERIFY(row && row->property("unread").toBool());
    QTest::mouseClick(row, Qt::LeftButton, {}, QPoint(20, 10));
    QCOMPARE(NotificationService::instance().unread_count(), 0);
    QTRY_VERIFY(!list->findChild<QFrame*>(QStringLiteral("notifRow"))->property("unread").toBool());
}

void TstNotificationsUi::a_click_on_the_bell_closes_the_list() {
    NotifPanel* list = open_list();
    QVERIFY(list->isVisible());
    // Qt closes a popup on a press outside it and hands the press to what is under it, unless
    // the popup says no. Handed to the bell it would open the list again. The offscreen
    // platform never hands a press on, so what is tested is the popup's answer.
    const auto press_outside = [&](const QPoint& in_window) {
        QTest::mousePress(first_.windowHandle(), Qt::LeftButton, {}, in_window);
        QTest::mouseRelease(first_.windowHandle(), Qt::LeftButton, {}, in_window);
    };
    press_outside(bell_->mapTo(&first_, bell_->rect().center()));
    QVERIFY(!list->isVisible());
    QVERIFY2(list->testAttribute(Qt::WA_NoMouseReplay), "the press that closed the list goes on to the bell");

    QCOMPARE(open_list(), list);
    QVERIFY(list->isVisible());
    press_outside(QPoint(5, 5));
    QVERIFY(!list->isVisible());
    QVERIFY2(!list->testAttribute(Qt::WA_NoMouseReplay), "a press elsewhere does not reach what is under it");
}

void TstNotificationsUi::clearing_asks_first() {
    raise_notification(QStringLiteral("Keep"), QStringLiteral("me"));
    const auto answer = [](QMessageBox::StandardButton b) {
        QTimer::singleShot(0, qApp, [b]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            QVERIFY(box);
            box->button(b)->click();
        });
    };
    const auto clear_button = [this]() {
        const auto buttons = open_list()->findChildren<QPushButton*>(QStringLiteral("notifPanelButton"));
        return buttons.at(1);
    };
    QCOMPARE(clear_button()->property("fincept_agent_risk").toString(), QStringLiteral("delete"));
    answer(QMessageBox::No);
    clear_button()->click();
    QVERIFY(!NotificationService::instance().history().isEmpty());
    answer(QMessageBox::Yes);
    clear_button()->click();
    QVERIFY(NotificationService::instance().history().isEmpty());
    NotifPanel* list = open_list();
    QCOMPARE(text_of(list, "notifPanelEmpty"), QStringLiteral("No notifications"));
    QVERIFY(!clear_button()->isEnabled());
}

void TstNotificationsUi::old_ones_are_shown_on_request() {
    for (int i = 0; i < 60; ++i)
        raise_notification(QStringLiteral("Alert %1").arg(i), QStringLiteral("text"));
    NotifPanel* list = open_list();
    QCOMPARE(texts_of(list, "notifRowTitle").size(), 50);
    const qsizetype all = NotificationService::instance().history().size();
    QVERIFY(all >= 60);
    auto* scroll = list->findChild<QScrollArea*>();
    auto* more = scroll->widget()->findChild<QPushButton*>(QStringLiteral("notifPanelButton"));
    QVERIFY(more && more->text().contains(QString::number(all - 50)));
    more->click();
    QTRY_COMPARE(texts_of(list, "notifRowTitle").size(), all);
    QVERIFY(!scroll->widget()->findChild<QPushButton*>(QStringLiteral("notifPanelButton")));
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstNotificationsUi test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_notifications_ui.moc"
