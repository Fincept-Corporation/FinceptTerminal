// WatchlistAlertService over the real hub, with the database and the notification services
// replaced by tests/alert_stubs: a fired alert is handed on before it is written off, an old
// price sets nothing off, and alerts that are not being checked say so.

#include "datahub/DataHub.h"
#include "services/markets/WatchlistAlertService.h"
#include "services/notifications/NotificationService.h"

#include <QSignalSpy>
#include <QTest>

using namespace fincept;
using namespace fincept::services;

namespace {

const QString kAapl = QStringLiteral("AAPL");

WatchlistRepository& table() {
    return WatchlistRepository::instance();
}
WatchlistAlertService& service() {
    return WatchlistAlertService::instance();
}
QVector<notifications::NotificationRequest>& sent() {
    return notifications::NotificationService::instance().sent;
}

WatchlistAlert alert(qint64 id, const QString& kind, double threshold, bool repeat = false,
                     const QString& symbol = kAapl) {
    WatchlistAlert a;
    a.id = id;
    a.symbol = symbol;
    a.kind = kind;
    a.threshold = threshold;
    a.repeat = repeat;
    return a;
}

/// A quote of the session of today in New York.
QuoteData quote(double price, double change_pct = 0) {
    QuoteData q;
    q.symbol = kAapl;
    q.price = price;
    q.change_pct = change_pct;
    q.currency = QStringLiteral("USD");
    q.exchange = QStringLiteral("NMS");
    q.exchange_timezone = QStringLiteral("America/New_York");
    q.market_date =
        QDateTime::currentDateTimeUtc().toTimeZone(QTimeZone("America/New_York")).date().toString(Qt::ISODate);
    return q;
}

void publish(const QuoteData& q) {
    datahub::DataHub::instance().publish(QStringLiteral("market:quote:") + q.symbol, QVariant::fromValue(q));
    QCoreApplication::processEvents();
}

void fail(const QString& reason, const QString& symbol = kAapl) {
    datahub::DataHub::instance().publish_error(QStringLiteral("market:quote:") + symbol, reason);
    QCoreApplication::processEvents();
}

/// Start over with these alerts and an empty hub.
void load(const QVector<WatchlistAlert>& alerts) {
    table().rows.clear();
    service().remove(0); // reads the empty table: every subscription and memory goes
    QCoreApplication::processEvents();
    for (const QString& s : {kAapl, QStringLiteral("MSFT")})
        datahub::DataHub::instance().retire_topic(QStringLiteral("market:quote:") + s);
    table().rows = alerts;
    service().remove(0);
    QCoreApplication::processEvents();
    test_log().clear();
    sent().clear();
}

} // namespace

class TstWatchlistAlertService : public QObject {
    Q_OBJECT

  private slots:
    void a_fired_alert_is_handed_on_before_it_is_written_off();
    void a_repeating_alert_stays_on();
    void an_old_price_sets_nothing_off();
    void a_failing_feed_is_said_with_reason_and_time();
    void a_new_alert_on_a_watched_symbol_is_judged_at_once();
    void a_new_alert_hears_of_a_failing_feed_at_once();
    void a_missing_figure_is_said();
    void a_price_of_an_earlier_day_is_dated();
    void a_slot_may_remove_alerts_while_one_is_told();
    void nothing_is_watched_once_the_last_alert_is_gone();
};

void TstWatchlistAlertService::a_fired_alert_is_handed_on_before_it_is_written_off() {
    load({alert(1, QStringLiteral("price_above"), 180)});
    publish(quote(179));
    QVERIFY(test_log().isEmpty());

    QSignalSpy fired(&service(), &WatchlistAlertService::alert_fired);
    publish(quote(181));
    // Stopped after "notify": the message is stored and the alert still on, so it is told again. The other way
    // round it would be off and nobody told.
    QCOMPARE(test_log(),
             QStringList({QStringLiteral("notify"), QStringLiteral("mark 1 off"), QStringLiteral("toast")}));
    QCOMPARE(fired.count(), 1);
    QCOMPARE(sent().size(), 1);
    QCOMPARE(sent().first().trigger, notifications::NotifTrigger::PriceAlert);
    QCOMPARE(sent().first().level, notifications::NotifLevel::Alert);
    QVERIFY(sent().first().message.contains(QStringLiteral("181")));

    QVERIFY(!service().alerts_for(kAapl).first().enabled);
    QVERIFY(WatchlistAlertService::fired_today(service().alerts_for(kAapl).first()));
    publish(quote(182));
    QCOMPARE(sent().size(), 1);
}

void TstWatchlistAlertService::a_repeating_alert_stays_on() {
    load({alert(1, QStringLiteral("change_up"), 5, true)});
    publish(quote(181, 5.2));
    QCOMPARE(test_log(), QStringList({QStringLiteral("notify"), QStringLiteral("mark 1"), QStringLiteral("toast")}));
    QVERIFY(service().alerts_for(kAapl).first().enabled);
    // Read from the database again, as after a restart later the same day.
    const QVector<WatchlistAlert> stored = table().rows;
    load(stored);
    publish(quote(181, 5.3));
    QVERIFY(sent().isEmpty());
}

void TstWatchlistAlertService::an_old_price_sets_nothing_off() {
    load({alert(1, QStringLiteral("price_below"), 100)});
    QSignalSpy checks(&service(), &WatchlistAlertService::checks_changed);
    QuoteData old = quote(95);
    old.stale = true;
    old.fetched_at = QDateTime::currentSecsSinceEpoch() - 86400;
    publish(old);
    QVERIFY(sent().isEmpty());
    QCOMPARE(checks.count(), 1);
    QCOMPARE(service().unchecked().size(), 1);
    QVERIFY(service().unchecked().first().problem.contains(kAapl));
    publish(old); // nothing new to say
    QCOMPARE(checks.count(), 1);

    publish(quote(95)); // now it is the price
    QCOMPARE(sent().size(), 1);
    QVERIFY(service().unchecked().isEmpty());
}

void TstWatchlistAlertService::a_failing_feed_is_said_with_reason_and_time() {
    load({alert(1, QStringLiteral("price_above"), 180),
          alert(2, QStringLiteral("price_above"), 400, false, QStringLiteral("MSFT"))});
    const QDateTime start = service().check_of(service().alerts_for(kAapl).first()).checked_at;
    QVERIFY(start.isValid());
    QVERIFY(service().unchecked().isEmpty()); // no answer yet is no problem yet

    QSignalSpy checks(&service(), &WatchlistAlertService::checks_changed);
    fail(QStringLiteral("Could not reach Yahoo Finance"));
    QCOMPARE(checks.count(), 1);
    QCOMPARE(service().unchecked().size(), 1); // MSFT is fine
    WatchlistAlertService::AlertCheck c = service().unchecked().first();
    QCOMPARE(c.alert_id, qint64(1));
    QCOMPARE(c.symbol, kAapl);
    QCOMPARE(c.problem, QStringLiteral("Could not reach Yahoo Finance"));
    QCOMPARE(c.checked_at, start); // never judged: since this run began to watch it

    QTest::qWait(20);
    publish(quote(170));
    QVERIFY(service().unchecked().isEmpty());
    const QDateTime judged = service().check_of(service().alerts_for(kAapl).first()).checked_at;
    QVERIFY(judged > start);
    QCOMPARE(checks.count(), 2);

    fail(QStringLiteral("No answer"));
    c = service().unchecked().first();
    QCOMPARE(c.problem, QStringLiteral("No answer"));
    QCOMPARE(c.checked_at, judged); // "not checked since"
}

void TstWatchlistAlertService::a_new_alert_on_a_watched_symbol_is_judged_at_once() {
    load({alert(1, QStringLiteral("price_above"), 500)});
    publish(quote(181));
    QVERIFY(sent().isEmpty());
    // The market is closed: no further quote comes. The hub still holds this one.
    QVERIFY(service().save(alert(0, QStringLiteral("price_above"), 180)).is_ok());
    QTRY_COMPARE(sent().size(), 1);
    QVERIFY(service().alerts_for(kAapl).first().enabled); // the other one was not reached
}

void TstWatchlistAlertService::a_new_alert_hears_of_a_failing_feed_at_once() {
    load({alert(1, QStringLiteral("price_above"), 500)});
    fail(QStringLiteral("AAPL: symbol not found"));
    QVERIFY(service().save(alert(0, QStringLiteral("price_below"), 10)).is_ok());
    QTRY_COMPARE(service().unchecked().size(), 2);
    QCOMPARE(service().unchecked().last().problem, QStringLiteral("AAPL: symbol not found"));
}

void TstWatchlistAlertService::a_missing_figure_is_said() {
    load({alert(1, QStringLiteral("volume_spike"), 3), alert(2, QStringLiteral("price_above"), 500)});
    publish(quote(181));
    QCOMPARE(service().unchecked().size(), 1); // the price alert is checked
    QCOMPARE(service().unchecked().first().alert_id, qint64(1));
    QVERIFY(service().unchecked().first().problem.contains(kAapl));

    QuoteData q = quote(181); // no trade yet today: nothing is wrong
    q.average_volume = 1e6;
    publish(q);
    QVERIFY(service().unchecked().isEmpty());
    q.volume = 4e6;
    publish(q);
    QCOMPARE(sent().size(), 1);
}

void TstWatchlistAlertService::a_price_of_an_earlier_day_is_dated() {
    load({alert(1, QStringLiteral("price_above"), 180)});
    QuoteData q = quote(181);
    publish(q);
    QVERIFY(!sent().first().message.contains(QStringLiteral("as of")));

    load({alert(1, QStringLiteral("price_above"), 180)});
    q.market_date = QStringLiteral("2026-01-09");
    publish(q);
    QVERIFY(sent().first().message.contains(QStringLiteral("as of")));
    QVERIFY(sent().first().message.contains(QStringLiteral("2026")));
}

void TstWatchlistAlertService::a_slot_may_remove_alerts_while_one_is_told() {
    load({alert(1, QStringLiteral("price_above"), 180), alert(2, QStringLiteral("price_above"), 170),
          alert(3, QStringLiteral("price_above"), 160)});
    QObject slot_owner;
    connect(&service(), &WatchlistAlertService::alert_fired, &slot_owner, [](qint64, const QString&, const QString&) {
        for (const qint64 id : {1, 2, 3})
            service().remove(id);
    });
    publish(quote(181));
    QCOMPARE(sent().size(), 3);
    QVERIFY(service().alerts().isEmpty());
}

void TstWatchlistAlertService::nothing_is_watched_once_the_last_alert_is_gone() {
    load({alert(1, QStringLiteral("price_above"), 180)});
    auto& hub = datahub::DataHub::instance();
    const QString topic = QStringLiteral("market:quote:AAPL");
    QCOMPARE(hub.subscribers(topic).size(), 1);
    publish(quote(181)); // one-shot: off now
    QTRY_VERIFY(hub.subscribers(topic).isEmpty());
    QSignalSpy checks(&service(), &WatchlistAlertService::checks_changed);
    fail(QStringLiteral("No answer"));
    QCOMPARE(checks.count(), 0);
    QVERIFY(service().unchecked().isEmpty());
    QVERIFY(!service().check_of(service().alerts().first()).checked_at.isValid()); // an alert that is off
}

QTEST_GUILESS_MAIN(TstWatchlistAlertService)
#include "tst_watchlist_alert_service.moc"
