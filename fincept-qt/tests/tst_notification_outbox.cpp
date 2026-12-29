// Unit tests for src/services/notifications/NotificationOutbox.{h,cpp}: what happens to a
// notification between "raised" and "delivered or given up" — repeated attempts, services
// that ask to wait, a terminal that closes in between — with fake channels, a string for the
// database and waits a thousand times shorter.

#include "services/notifications/NotificationOutbox.h"

#include <QSignalSpy>
#include <QTest>

#include <functional>
#include <memory>

using fincept::Result;
using namespace fincept::notifications;

namespace {

DeliveryOutcome delivered() {
    DeliveryOutcome o;
    o.delivered = true;
    return o;
}

DeliveryOutcome temporary(const QString& reason, int retry_after_s = 0) {
    DeliveryOutcome o;
    o.reason = reason;
    o.temporary = true;
    o.retry_after_s = retry_after_s;
    return o;
}

DeliveryOutcome refused(const QString& reason) {
    DeliveryOutcome o;
    o.reason = reason;
    return o;
}

/// Answers each attempt with script(attempt number), or keeps the callback when there is none.
class FakeChannel : public INotificationProvider {
  public:
    explicit FakeChannel(const QString& id) : id_(id) {}
    QString provider_id() const override { return id_; }
    QString display_name() const override { return id_.toUpper(); }
    QString icon() const override { return {}; }
    bool is_configured() const override { return configured; }
    bool is_enabled() const override { return enabled; }
    void load_config() override { ++config_loads; }
    void save_config() override {}
    int max_parallel() const override { return parallel; }
    void send(const NotificationRequest& req, DeliveryCallback cb) override {
        requests.append(req);
        if (script)
            cb(script(static_cast<int>(requests.size())));
        else
            waiting.append(std::move(cb));
    }

    std::function<DeliveryOutcome(int)> script;
    QVector<NotificationRequest> requests;
    QVector<DeliveryCallback> waiting;
    bool enabled = true;
    bool configured = true;
    int parallel = 4;
    int config_loads = 0;

  private:
    QString id_;
};

/// What outlives a terminal: the channels' settings and the database row.
struct World {
    FakeChannel a{QStringLiteral("a")};
    FakeChannel b{QStringLiteral("b")};
    QString stored;
    int saves = 0;
    bool readable = true;

    std::unique_ptr<NotificationOutbox> start(double retry_scale = 0.0001) {
        NotificationOutbox::Environment env;
        env.provider = [this](const QString& id) -> INotificationProvider* {
            return id == a.provider_id() ? &a : id == b.provider_id() ? &b : nullptr;
        };
        env.load = [this]() {
            return readable ? Result<QString>::ok(stored) : Result<QString>::err("database is locked");
        };
        env.save = [this](const QString& json) {
            ++saves;
            stored = json;
            return Result<void>::ok();
        };
        auto box = std::make_unique<NotificationOutbox>(env);
        NotificationOutbox::Timing t;
        t.retry_scale = retry_scale;
        t.resume_delay_ms = 20;
        t.save_delay_ms = 1;
        box->set_timing(t);
        return box;
    }
};

NotificationRequest request(const QString& title, const QString& key = QStringLiteral("key-1")) {
    NotificationRequest r;
    r.title = title;
    r.message = QStringLiteral("text of ") + title;
    r.level = NotifLevel::Alert;
    r.trigger = NotifTrigger::PriceAlert;
    r.dedup_key = key;
    return r;
}

const NotificationDelivery& delivery(const NotificationOutbox& box, int record = 0, int channel = 0) {
    return box.history().at(record).deliveries.at(channel);
}

} // namespace

class TstNotificationOutbox : public QObject {
    Q_OBJECT

  private slots:
    // Attempts
    void a_record_is_stored_before_the_first_attempt();
    void a_delivered_notification_says_so();
    void a_temporary_failure_is_repeated_six_times_at_most();
    void a_temporary_failure_that_passes_ends_delivered();
    void a_refusal_is_final();
    void waits_grow_and_respect_the_service();
    void one_channel_failing_does_not_touch_the_other();
    void a_rate_limited_service_is_left_alone_until_its_wait_is_over();
    void no_more_than_max_parallel_are_under_way();
    void a_channel_switched_off_while_waiting_gets_nothing();
    void credentials_are_read_again_before_an_attempt_without_them();
    void a_second_answer_changes_nothing();

    // Closing and starting again
    void an_undelivered_notification_survives_a_crash();
    void leftovers_wait_for_resume();
    void a_day_old_leftover_is_given_up_with_the_reason();
    void a_late_message_names_its_time();
    void close_stores_what_is_known_and_ignores_later_answers();
    void a_history_that_cannot_be_read_is_not_overwritten();
    void an_unreadable_history_starts_empty();

    // History
    void read_marks_survive_a_restart();
    void the_history_is_bounded_and_keeps_what_is_pending();
    void clearing_keeps_what_is_pending();
    void json_round_trip();
};

// ── Attempts ──────────────────────────────────────────────────────────────────

void TstNotificationOutbox::a_record_is_stored_before_the_first_attempt() {
    World w;
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QCOMPARE(w.saves, 1);
    QCOMPARE(w.a.requests.size(), 0);
    const auto stored = NotificationOutbox::from_json(w.stored);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).deliveries.at(0).state, DeliveryState::Pending);
    QTRY_COMPARE(w.a.requests.size(), 1);
}

void TstNotificationOutbox::a_delivered_notification_says_so() {
    World w;
    w.a.script = [](int) { return delivered(); };
    auto box = w.start();
    QSignalSpy changed(box.get(), &NotificationOutbox::delivery_changed);
    const NotificationRecord record = box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QCOMPARE(record.deliveries.size(), 1);
    QCOMPARE(record.deliveries.at(0).provider_name, QStringLiteral("A"));
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Delivered);
    QCOMPARE(delivery(*box).attempts, 1);
    QVERIFY(delivery(*box).reason.isEmpty());
    QVERIFY(delivery(*box).at.isValid());
    QVERIFY(!delivery(*box).next_attempt_at.isValid());
    QCOMPARE(changed.size(), 2); // started, accepted
    QCOMPARE(changed.at(0).at(0).toInt(), record.id);
    // Stored as well, without another notification to trigger it.
    QTRY_COMPARE(NotificationOutbox::from_json(w.stored).at(0).deliveries.at(0).state, DeliveryState::Delivered);
}

void TstNotificationOutbox::a_temporary_failure_is_repeated_six_times_at_most() {
    World w;
    w.a.script = [](int n) { return temporary(QStringLiteral("no answer %1").arg(n)); };
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(delivery(*box).attempts, 1);
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Failed);
    QCOMPARE(delivery(*box).attempts, NotificationOutbox::kMaxAttempts);
    QCOMPARE(delivery(*box).reason, QStringLiteral("no answer 6"));
    QTest::qWait(300);
    QCOMPARE(w.a.requests.size(), NotificationOutbox::kMaxAttempts);
    for (const NotificationRequest& r : std::as_const(w.a.requests))
        QCOMPARE(r.dedup_key, QStringLiteral("key-1"));
}

void TstNotificationOutbox::a_temporary_failure_that_passes_ends_delivered() {
    World w;
    w.a.script = [](int n) { return n < 3 ? temporary(QStringLiteral("busy")) : delivered(); };
    auto box = w.start(0.01); // the first wait is 150 ms
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(delivery(*box).attempts, 1);
    // Between two attempts: pending, with the reason and the time of the next one.
    QCOMPARE(delivery(*box).state, DeliveryState::Pending);
    QCOMPARE(delivery(*box).reason, QStringLiteral("busy"));
    QVERIFY(delivery(*box).next_attempt_at > delivery(*box).at);
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Delivered);
    QCOMPARE(delivery(*box).attempts, 3);
    QVERIFY(delivery(*box).reason.isEmpty());
}

void TstNotificationOutbox::a_refusal_is_final() {
    World w;
    w.a.script = [](int) { return refused(QStringLiteral("Rejected (HTTP 401): bad token")); };
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Failed);
    QCOMPARE(delivery(*box).reason, QStringLiteral("Rejected (HTTP 401): bad token"));
    QTest::qWait(100);
    QCOMPARE(w.a.requests.size(), 1);
}

void TstNotificationOutbox::waits_grow_and_respect_the_service() {
    QCOMPARE(NotificationOutbox::retry_wait_s(1, 0), 15);
    QCOMPARE(NotificationOutbox::retry_wait_s(2, 0), 60);
    QCOMPARE(NotificationOutbox::retry_wait_s(3, 0), 300);
    QCOMPARE(NotificationOutbox::retry_wait_s(4, 0), 900);
    QCOMPARE(NotificationOutbox::retry_wait_s(5, 0), 1800);
    QCOMPARE(NotificationOutbox::retry_wait_s(1, 5), 15);
    QCOMPARE(NotificationOutbox::retry_wait_s(1, 120), 120);
    QCOMPARE(NotificationOutbox::retry_wait_s(1, 86400), NotificationOutbox::kMaxRetryAfterS);
}

void TstNotificationOutbox::one_channel_failing_does_not_touch_the_other() {
    World w;
    w.a.script = [](int) { return refused(QStringLiteral("no")); };
    w.b.script = [](int) { return delivered(); };
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a, &w.b}, false);
    QTRY_COMPARE(delivery(*box, 0, 0).state, DeliveryState::Failed);
    QTRY_COMPARE(delivery(*box, 0, 1).state, DeliveryState::Delivered);
    QCOMPARE(w.b.requests.size(), 1);
}

void TstNotificationOutbox::a_rate_limited_service_is_left_alone_until_its_wait_is_over() {
    World w;
    w.a.script = [](int n) { return n == 1 ? temporary(QStringLiteral("Rate limited"), 60) : delivered(); };
    w.b.script = [](int) { return delivered(); };
    auto box = w.start(0.01); // 60 s -> 600 ms
    box->add(request(QStringLiteral("first")), {&w.a}, false);
    QTRY_COMPARE(w.a.requests.size(), 1);
    QElapsedTimer since;
    since.start();
    box->add(request(QStringLiteral("second")), {&w.a, &w.b}, false);
    QTRY_COMPARE(delivery(*box, 0, 1).state, DeliveryState::Delivered); // b is not held up
    QCOMPARE(w.a.requests.size(), 1);
    QCOMPARE(delivery(*box, 0, 0).attempts, 0); // waiting costs no attempt
    QTRY_COMPARE(w.a.requests.size(), 3);
    QVERIFY2(since.elapsed() >= 400, qPrintable(QString::number(since.elapsed())));
    QCOMPARE(delivery(*box, 0, 0).state, DeliveryState::Delivered);
    QCOMPARE(delivery(*box, 1, 0).state, DeliveryState::Delivered);
}

void TstNotificationOutbox::no_more_than_max_parallel_are_under_way() {
    World w;
    w.a.parallel = 1;
    auto box = w.start();
    for (int i = 0; i < 3; ++i)
        box->add(request(QString::number(i)), {&w.a}, false);
    QTRY_COMPARE(w.a.requests.size(), 1);
    QTest::qWait(50);
    QCOMPARE(w.a.requests.size(), 1);
    QCOMPARE(w.a.requests.at(0).title, QStringLiteral("0")); // oldest first
    w.a.waiting.takeFirst()(delivered());
    QTRY_COMPARE(w.a.requests.size(), 2);
    QCOMPARE(w.a.requests.at(1).title, QStringLiteral("1"));
    w.a.waiting.takeFirst()(refused(QStringLiteral("no")));
    QTRY_COMPARE(w.a.requests.size(), 3);
}

void TstNotificationOutbox::a_channel_switched_off_while_waiting_gets_nothing() {
    World w;
    w.a.script = [](int) { return temporary(QStringLiteral("busy")); };
    auto box = w.start(0.01);
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(w.a.requests.size(), 1);
    w.a.enabled = false;
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Failed);
    QCOMPARE(w.a.requests.size(), 1);
    QVERIFY(delivery(*box).reason.contains(QStringLiteral("switched off")));
}

void TstNotificationOutbox::credentials_are_read_again_before_an_attempt_without_them() {
    World w;
    w.a.configured = false;
    w.a.script = [](int) { return refused(QStringLiteral("Not configured")); };
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Failed);
    QCOMPARE(w.a.config_loads, 1);
    QCOMPARE(delivery(*box).reason, QStringLiteral("Not configured"));
}

void TstNotificationOutbox::a_second_answer_changes_nothing() {
    World w;
    auto box = w.start();
    box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
    QTRY_COMPARE(w.a.waiting.size(), 1);
    const DeliveryCallback answer = w.a.waiting.takeFirst();
    answer(delivered());
    answer(refused(QStringLiteral("too late")));
    QCOMPARE(delivery(*box).state, DeliveryState::Delivered);
    QTest::qWait(30);
    QCOMPARE(w.a.requests.size(), 1);
}

// ── Closing and starting again ────────────────────────────────────────────────

void TstNotificationOutbox::an_undelivered_notification_survives_a_crash() {
    World w;
    {
        auto box = w.start();
        box->add(request(QStringLiteral("AAPL")), {&w.a}, false);
        // Destroyed at once, without close(): the first attempt never started.
    }
    QCOMPARE(w.a.requests.size(), 0);
    w.a.script = [](int) { return delivered(); };
    auto box = w.start();
    box->resume();
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Delivered);
    QCOMPARE(w.a.requests.size(), 1);
    QCOMPARE(w.a.requests.at(0).title, QStringLiteral("AAPL"));
    QCOMPARE(w.a.requests.at(0).message, QStringLiteral("text of AAPL"));
    QCOMPARE(w.a.requests.at(0).dedup_key, QStringLiteral("key-1"));
    // Delivered once and for all: the next start sends nothing.
    box->close();
    auto again = w.start();
    again->resume();
    QTest::qWait(80);
    QCOMPARE(w.a.requests.size(), 1);
}

void TstNotificationOutbox::leftovers_wait_for_resume() {
    World w;
    { w.start()->add(request(QStringLiteral("old")), {&w.a}, false); }
    w.a.script = [](int) { return delivered(); };
    auto box = w.start();
    QCOMPARE(box->history().size(), 1);
    // A new notification goes out; the old one is not touched by it.
    box->add(request(QStringLiteral("new")), {&w.a}, false);
    QTRY_COMPARE(w.a.requests.size(), 1);
    QTest::qWait(50);
    QCOMPARE(w.a.requests.size(), 1);
    QCOMPARE(w.a.requests.at(0).title, QStringLiteral("new"));
    box->resume();
    QTRY_COMPARE(w.a.requests.size(), 2);
    QCOMPARE(w.a.requests.at(1).title, QStringLiteral("old"));
}

void TstNotificationOutbox::a_day_old_leftover_is_given_up_with_the_reason() {
    World w;
    NotificationRecord old;
    old.request = request(QStringLiteral("AAPL"));
    old.received_at = QDateTime::currentDateTime().addSecs(-25 * 3600);
    old.request.timestamp = old.received_at;
    NotificationDelivery d;
    d.provider_id = QStringLiteral("a");
    d.attempts = 2;
    old.deliveries.append(d);
    w.stored = NotificationOutbox::to_json({old});
    auto box = w.start();
    box->resume();
    QCOMPARE(delivery(*box).state, DeliveryState::Failed);
    QVERIFY(delivery(*box).reason.contains(QStringLiteral("closed")));
    QTest::qWait(60);
    QCOMPARE(w.a.requests.size(), 0);
}

void TstNotificationOutbox::a_late_message_names_its_time() {
    World w;
    w.a.script = [](int) { return delivered(); };
    NotificationRecord old;
    old.request = request(QStringLiteral("AAPL"));
    old.received_at = QDateTime::currentDateTime().addSecs(-3 * 3600);
    old.request.timestamp = old.received_at;
    NotificationDelivery d;
    d.provider_id = QStringLiteral("a");
    // Its sixth attempt was still out when the terminal closed: one more is due.
    d.attempts = NotificationOutbox::kMaxAttempts;
    old.deliveries.append(d);
    w.stored = NotificationOutbox::to_json({old});
    auto box = w.start();
    box->resume();
    QTRY_COMPARE(w.a.requests.size(), 1);
    const QString raised = old.received_at.toString(QStringLiteral("yyyy-MM-dd hh:mm"));
    QVERIFY2(w.a.requests.at(0).message.startsWith(QStringLiteral("text of AAPL\n")) &&
                 w.a.requests.at(0).message.contains(raised),
             qPrintable(w.a.requests.at(0).message));
    // The history keeps the text as it was raised.
    QCOMPARE(box->history().at(0).request.message, QStringLiteral("text of AAPL"));
    QTRY_COMPARE(delivery(*box).state, DeliveryState::Delivered);
}

void TstNotificationOutbox::close_stores_what_is_known_and_ignores_later_answers() {
    World w;
    auto box = w.start();
    NotificationOutbox::Timing slow;
    slow.save_delay_ms = 60'000;
    box->set_timing(slow);
    box->add(request(QStringLiteral("AAPL")), {&w.a, &w.b}, false);
    QTRY_COMPARE(w.a.waiting.size(), 1);
    QTRY_COMPARE(w.b.waiting.size(), 1);
    w.a.waiting.takeFirst()(delivered());
    QCOMPARE(NotificationOutbox::from_json(w.stored).at(0).deliveries.at(0).state, DeliveryState::Pending);
    box->close();
    w.b.waiting.takeFirst()(refused(QStringLiteral("connection closed")));
    const auto stored = NotificationOutbox::from_json(w.stored);
    QCOMPARE(stored.at(0).deliveries.at(0).state, DeliveryState::Delivered);
    QCOMPARE(stored.at(0).deliveries.at(1).state, DeliveryState::Pending);
    QCOMPARE(stored.at(0).deliveries.at(1).attempts, 1);
    // One raised while the terminal closes is stored and left for the next start.
    box->add(request(QStringLiteral("late")), {&w.a}, false);
    QTest::qWait(30);
    QCOMPARE(w.a.requests.size(), 1);
    QCOMPARE(NotificationOutbox::from_json(w.stored).size(), 2);
}

void TstNotificationOutbox::a_history_that_cannot_be_read_is_not_overwritten() {
    World w;
    { w.start()->add(request(QStringLiteral("old")), {}, false); }
    const QString before = w.stored;
    w.readable = false;
    auto box = w.start();
    box->add(request(QStringLiteral("new")), {}, false);
    QCOMPARE(w.stored, before);
    QCOMPARE(box->history().size(), 1);
    // Readable again: the next notification brings both together.
    w.readable = true;
    box->add(request(QStringLiteral("newer")), {}, false);
    QCOMPARE(box->history().size(), 3);
    QCOMPARE(box->history().at(0).request.title, QStringLiteral("newer"));
    QCOMPARE(box->history().at(2).request.title, QStringLiteral("old"));
    QCOMPARE(NotificationOutbox::from_json(w.stored).size(), 3);
}

void TstNotificationOutbox::an_unreadable_history_starts_empty() {
    World w;
    w.stored = QStringLiteral("not json");
    auto box = w.start();
    QCOMPARE(box->history().size(), 0);
    box->add(request(QStringLiteral("AAPL")), {}, false);
    QCOMPARE(NotificationOutbox::from_json(w.stored).size(), 1);
}

// ── History ───────────────────────────────────────────────────────────────────

void TstNotificationOutbox::read_marks_survive_a_restart() {
    World w;
    {
        auto box = w.start();
        const int first = box->add(request(QStringLiteral("1")), {}, false).id;
        box->add(request(QStringLiteral("2")), {}, false);
        box->add(request(QStringLiteral("3")), {}, true); // in-app notifications were off
        QCOMPARE(box->unread_count(), 2);
        QVERIFY(box->mark_read(first));
        QVERIFY(!box->mark_read(first));
        QCOMPARE(box->unread_count(), 1);
        box->close();
    }
    auto box = w.start();
    QCOMPARE(box->history().size(), 3);
    QCOMPARE(box->unread_count(), 1);
    QCOMPARE(box->history().at(0).request.title, QStringLiteral("3"));
    QVERIFY(box->mark_all_read());
    QCOMPARE(box->unread_count(), 0);
}

void TstNotificationOutbox::the_history_is_bounded_and_keeps_what_is_pending() {
    World w;
    auto box = w.start();
    box->add(request(QStringLiteral("pending")), {&w.a}, false);
    for (int i = 0; i < NotificationOutbox::kMaxRecords + 20; ++i)
        box->add(request(QString::number(i)), {}, false);
    QCOMPARE(box->history().size(), NotificationOutbox::kMaxRecords);
    QCOMPARE(box->history().last().request.title, QStringLiteral("pending"));
    QCOMPARE(box->history().first().request.title, QString::number(NotificationOutbox::kMaxRecords + 19));
    // Even when everything is pending there is a limit.
    for (int i = 0; i < NotificationOutbox::kMaxRecords + 1; ++i)
        box->add(request(QString::number(i)), {&w.a}, false);
    QCOMPARE(box->history().size(), NotificationOutbox::kMaxRecords);
}

void TstNotificationOutbox::clearing_keeps_what_is_pending() {
    World w;
    auto box = w.start();
    box->add(request(QStringLiteral("done")), {}, false);
    box->add(request(QStringLiteral("pending")), {&w.a}, false);
    QVERIFY(box->clear());
    QCOMPARE(box->history().size(), 1);
    QCOMPARE(box->history().at(0).request.title, QStringLiteral("pending"));
    QCOMPARE(NotificationOutbox::from_json(w.stored).size(), 1);
    QVERIFY(!box->clear());
}

void TstNotificationOutbox::json_round_trip() {
    QVector<NotificationRecord> records;
    const QDateTime when = QDateTime::fromMSecsSinceEpoch(1'790'000'000'123);
    for (NotifTrigger trigger : {NotifTrigger::Manual, NotifTrigger::PriceAlert, NotifTrigger::OrderFill,
                                 NotifTrigger::NewsAlert, NotifTrigger::WorkflowNode, NotifTrigger::NewsRule}) {
        NotificationRecord r;
        r.request.title = QStringLiteral("T\u00fctel \"x\"");
        r.request.message = QStringLiteral("line 1\nline 2");
        r.request.level = NotifLevel::Critical;
        r.request.trigger = trigger;
        r.request.timestamp = when;
        r.request.dedup_key = QStringLiteral("k");
        r.received_at = when.addSecs(1);
        r.read = true;
        NotificationDelivery d;
        d.provider_id = QStringLiteral("slack");
        d.provider_name = QStringLiteral("Slack");
        d.state = DeliveryState::Failed;
        d.attempts = 3;
        d.reason = QStringLiteral("Rejected (HTTP 404)");
        d.at = when.addSecs(2);
        r.deliveries.append(d);
        d.state = DeliveryState::Pending;
        d.next_attempt_at = when.addSecs(60);
        r.deliveries.append(d);
        records.append(r);
    }
    const auto back = NotificationOutbox::from_json(NotificationOutbox::to_json(records));
    QCOMPARE(back.size(), records.size());
    for (int i = 0; i < back.size(); ++i) {
        const NotificationRecord& a = records.at(i);
        const NotificationRecord& b = back.at(i);
        QCOMPARE(b.request.title, a.request.title);
        QCOMPARE(b.request.message, a.request.message);
        QCOMPARE(b.request.level, a.request.level);
        QCOMPARE(b.request.trigger, a.request.trigger);
        QCOMPARE(b.request.timestamp, a.request.timestamp);
        QCOMPARE(b.request.dedup_key, a.request.dedup_key);
        QCOMPARE(b.received_at, a.received_at);
        QCOMPARE(b.received_at.timeSpec(), Qt::LocalTime);
        QCOMPARE(b.read, true);
        QCOMPARE(b.deliveries.size(), 2);
        QCOMPARE(b.deliveries.at(0).provider_id, QStringLiteral("slack"));
        QCOMPARE(b.deliveries.at(0).provider_name, QStringLiteral("Slack"));
        QCOMPARE(b.deliveries.at(0).state, DeliveryState::Failed);
        QCOMPARE(b.deliveries.at(0).attempts, 3);
        QCOMPARE(b.deliveries.at(0).reason, QStringLiteral("Rejected (HTTP 404)"));
        QCOMPARE(b.deliveries.at(0).at, when.addSecs(2));
        QVERIFY(!b.deliveries.at(0).next_attempt_at.isValid());
        QCOMPARE(b.deliveries.at(1).state, DeliveryState::Pending);
        QCOMPARE(b.deliveries.at(1).next_attempt_at, when.addSecs(60));
    }
}

QTEST_GUILESS_MAIN(TstNotificationOutbox)
#include "tst_notification_outbox.moc"
