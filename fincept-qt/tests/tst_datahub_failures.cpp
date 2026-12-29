// DataHub's failure path: a producer that reports an error and one that never answers
// end the same way for everybody who listens — once.

#include "datahub/DataHub.h"

#include <QSignalSpy>
#include <QTest>

using fincept::datahub::DataHub;
using fincept::datahub::Producer;
using fincept::datahub::TopicPolicy;
using fincept::datahub::TopicStats;

namespace {

/// Counts what it is asked for and answers only when a test makes it.
class SilentProducer : public Producer {
  public:
    QStringList topic_patterns() const override { return {QStringLiteral("test:pull:*")}; }
    void refresh(const QStringList& topics) override { asked += topics; }

    QStringList asked;
};

constexpr int kTimeoutMs = 40;

QString pull_topic(const char* name) {
    return QStringLiteral("test:pull:") + QLatin1String(name);
}

TopicStats stats_of(const QString& topic) {
    const auto all = DataHub::instance().stats();
    for (const TopicStats& s : all)
        if (s.topic == topic)
            return s;
    return {};
}

} // namespace

class TstDataHubFailures : public QObject {
    Q_OBJECT

    SilentProducer producer_;

    /// Ask for `topic` and wait until the producer has been handed it.
    void ask(const QString& topic) {
        producer_.asked.clear();
        DataHub::instance().request(topic, /*force=*/true);
        QTRY_VERIFY_WITH_TIMEOUT(producer_.asked.contains(topic), 2000);
    }

    /// Ask for `topic` and let the producer's time run out.
    void ask_in_vain(const QString& topic) {
        ask(topic);
        QTest::qWait(kTimeoutMs + 20);
        DataHub::instance().tick_scheduler();
    }

  private slots:
    void initTestCase() {
        auto& hub = DataHub::instance();
        hub.set_coalesce_window_ms(0);
        hub.register_producer(&producer_);
        TopicPolicy pull;
        pull.ttl_ms = 60'000;
        pull.min_interval_ms = 10;
        pull.refresh_timeout_ms = kTimeoutMs;
        hub.set_policy_pattern(QStringLiteral("test:pull:*"), pull);
        TopicPolicy push;
        push.push_only = true;
        hub.set_policy_pattern(QStringLiteral("test:push:*"), push);
        QCoreApplication::processEvents();
    }

    void cleanupTestCase() { DataHub::instance().unregister_producer(&producer_); }

    void timeout_reaches_every_listener_once() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("once");
        QObject owner;
        QStringList direct;
        QStringList by_pattern;
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { direct << e; });
        hub.subscribe_pattern_errors(&owner, QStringLiteral("test:pull:on*"), [&](const QString& t, const QString& e) {
            by_pattern << t + QLatin1Char('|') + e;
        });
        QSignalSpy hub_wide(&hub, &DataHub::topic_error);

        ask_in_vain(topic);

        QCOMPARE(direct.size(), 1);
        QVERIFY2(direct.first().startsWith(QStringLiteral("No answer from the data source")),
                 qPrintable(direct.first()));
        QCOMPARE(by_pattern, QStringList{topic + QLatin1Char('|') + direct.first()});
        QCOMPARE(hub_wide.count(), 1);
        QCOMPARE(hub_wide.first().at(0).toString(), topic);
        QCOMPARE(hub_wide.first().at(1).toString(), direct.first());

        const TopicStats s = stats_of(topic);
        QCOMPARE(s.last_error, direct.first());
        QVERIFY(s.last_error_ms > 0);
        QCOMPARE(s.total_errors, 1);
        QCOMPARE(s.error_streak, 1);
        QVERIFY(!s.in_flight);
        QVERIFY(s.retry_after_ms > QDateTime::currentMSecsSinceEpoch());

        // Nothing is outstanding any more: later ticks say nothing new.
        for (int i = 0; i < 3; ++i) {
            QTest::qWait(kTimeoutMs);
            hub.tick_scheduler();
        }
        QCOMPARE(direct.size(), 1);
        QCOMPARE(by_pattern.size(), 1);
        QCOMPARE(hub_wide.count(), 1);
    }

    void without_a_connection_there_is_one_reason() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("offline");
        const QString working = pull_topic("local");
        const QString reason = QStringLiteral("No internet connection since 10:42");
        QObject owner;
        QStringList errors;
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { errors << e; });
        hub.subscribe<int>(&owner, topic, [](int) {});

        hub.set_offline(reason);
        ask(topic);
        hub.publish_error(topic, QStringLiteral("HTTPSConnectionPool(host='…'): Max retries exceeded"));
        QTRY_COMPARE(errors, QStringList{reason});
        // The next try is minutes away, not seconds.
        QVERIFY(stats_of(topic).retry_after_ms > QDateTime::currentMSecsSinceEpoch() + 200'000);
        ask_in_vain(topic);
        QCOMPARE(errors, (QStringList{reason, reason}));

        // What needs no connection goes on.
        ask(working);
        hub.publish(working, QVariant(7));
        QCOMPARE(hub.peek(working).toInt(), 7);

        // Back: asked again with the next pass, and errors have their own words again.
        producer_.asked.clear();
        hub.resume();
        hub.tick_scheduler();
        QCOMPARE(producer_.asked, QStringList{topic});
        hub.publish_error(topic, QStringLiteral("no such symbol"));
        QTRY_COMPARE(errors.size(), 3);
        QCOMPARE(errors.last(), QStringLiteral("no such symbol"));
    }

    void what_failed_is_due_however_fresh_its_value() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("due");
        QObject owner;
        hub.subscribe<int>(&owner, topic, [](int) {});
        ask(topic);
        hub.publish(topic, QVariant(1)); // good for a minute
        QTest::qWait(20);
        ask(topic); // the user wants a newer one
        hub.publish_error(topic, QStringLiteral("timeout"));
        QTRY_VERIFY(!hub.last_error(topic).isEmpty());
        producer_.asked.clear();
        hub.tick_scheduler();
        QVERIFY(producer_.asked.isEmpty());
        hub.resume();
        hub.tick_scheduler();
        QCOMPARE(producer_.asked, QStringList{topic});
        hub.publish(topic, QVariant(2));
        producer_.asked.clear();
        QTest::qWait(20);
        hub.tick_scheduler();
        QVERIFY(producer_.asked.isEmpty()); // once
    }

    void an_answer_lost_in_a_sleep_is_nobodys_failure() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("sleep");
        QObject owner;
        QStringList errors;
        hub.subscribe<int>(&owner, topic, [](int) {});
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { errors << e; });
        ask(topic);
        QTest::qWait(kTimeoutMs + 20);
        producer_.asked.clear();
        hub.tick_scheduler(/*slept_ms=*/3'600'000);
        QCOMPARE(producer_.asked, QStringList{topic});
        QVERIFY(errors.isEmpty());
        QCOMPARE(stats_of(topic).total_errors, 0);
        hub.publish(topic, QVariant(1));
    }

    void whole_seconds_in_the_text() {
        auto& hub = DataHub::instance();
        const QString topic = QStringLiteral("test:pull:seconds");
        TopicPolicy p;
        p.ttl_ms = 60'000;
        p.min_interval_ms = 10;
        p.refresh_timeout_ms = 1'100;
        hub.set_policy(topic, p);
        ask(topic);
        QTest::qWait(1'150);
        hub.tick_scheduler();
        QCOMPARE(hub.last_error(topic), QStringLiteral("No answer from the data source within 1 s"));
    }

    void late_listener_hears_it_too() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("late_listener");
        ask_in_vain(topic);
        QVERIFY(!hub.last_error(topic).isEmpty());

        QObject owner;
        QStringList heard;
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { heard << e; });
        QTRY_COMPARE(heard.size(), 1);
        QCOMPARE(heard.first(), hub.last_error(topic));
        QTest::qWait(20);
        QCOMPARE(heard.size(), 1);
    }

    void a_late_value_still_lands() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("late_value");
        QObject owner;
        QStringList errors;
        QVariantList values;
        hub.subscribe(&owner, topic, [&](const QVariant& v) { values << v; });
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { errors << e; });
        ask_in_vain(topic);
        QCOMPARE(errors.size(), 1);

        hub.publish(topic, 7);
        QCOMPARE(values, QVariantList{7});
        QCOMPARE(hub.last_error(topic), QString());
        QCOMPARE(stats_of(topic).error_streak, 0);
        QCOMPARE(stats_of(topic).retry_after_ms, qint64(0));

        // The next failure starts the ladder from the bottom again.
        hub.publish_error(topic, QStringLiteral("offline"));
        QCOMPARE(stats_of(topic).error_streak, 1);
    }

    void a_late_error_is_the_same_attempt() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("late_error");
        QObject owner;
        QStringList errors;
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { errors << e; });
        ask_in_vain(topic);
        QCOMPARE(errors.size(), 1);

        // The producer's own reason replaces the timeout's; one attempt, one rung.
        hub.publish_error(topic, QStringLiteral("rate limited"));
        QCOMPARE(errors.size(), 2);
        QCOMPARE(errors.last(), QStringLiteral("rate limited"));
        QCOMPARE(hub.last_error(topic), QStringLiteral("rate limited"));
        QCOMPARE(stats_of(topic).error_streak, 1);

        // Anything after that is a failure of its own.
        hub.publish_error(topic, QStringLiteral("rate limited"));
        QCOMPARE(stats_of(topic).error_streak, 2);
    }

    void a_late_error_keeps_the_producers_wait() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("late_hint");
        ask_in_vain(topic);
        const qint64 before = QDateTime::currentMSecsSinceEpoch();
        hub.publish_error(topic, QStringLiteral("no such symbol"), DataHub::kNegativeCacheRetry);
        const qint64 wait = stats_of(topic).retry_after_ms - before;
        QVERIFY2(wait > 13 * 60'000 && wait < 17 * 60'000, qPrintable(QString::number(wait)));
    }

    void an_answer_in_time_is_not_a_timeout() {
        auto& hub = DataHub::instance();
        const QString value_topic = pull_topic("in_time_value");
        const QString error_topic = pull_topic("in_time_error");
        QObject owner;
        QStringList errors;
        hub.subscribe_errors(&owner, value_topic, [&](const QString& e) { errors << e; });
        hub.subscribe_errors(&owner, error_topic, [&](const QString& e) { errors << e; });
        ask(value_topic);
        hub.publish(value_topic, 1);
        ask(error_topic);
        hub.publish_error(error_topic, QStringLiteral("refused"));
        QTest::qWait(kTimeoutMs + 20);
        hub.tick_scheduler();
        QCOMPARE(errors, QStringList{QStringLiteral("refused")});
    }

    void asking_again_starts_a_new_attempt() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("again");
        ask_in_vain(topic);
        QCOMPARE(stats_of(topic).total_errors, 1);

        // While backing off, only a person's own request gets through.
        producer_.asked.clear();
        hub.request(topic);
        QTest::qWait(20);
        QVERIFY(producer_.asked.isEmpty());
        ask_in_vain(topic);
        QCOMPARE(stats_of(topic).total_errors, 2);
        QCOMPARE(stats_of(topic).error_streak, 1);
    }

    void pushed_topics_never_time_out() {
        auto& hub = DataHub::instance();
        const QString topic = QStringLiteral("test:push:feed");
        QObject owner;
        QStringList errors;
        hub.subscribe(&owner, topic, [](const QVariant&) {});
        hub.subscribe_errors(&owner, topic, [&](const QString& e) { errors << e; });
        QTest::qWait(kTimeoutMs + 20);
        hub.tick_scheduler();
        QVERIFY(errors.isEmpty());
    }

    void a_gone_listener_is_not_called() {
        auto& hub = DataHub::instance();
        const QString topic = pull_topic("gone");
        int heard = 0;
        auto* owner = new QObject;
        hub.subscribe_errors(owner, topic, [&](const QString&) { ++heard; });
        ask(topic);
        delete owner;
        QTest::qWait(kTimeoutMs + 20);
        hub.tick_scheduler();
        QCOMPARE(heard, 0);
        QVERIFY(!hub.last_error(topic).isEmpty());
    }

    void a_listener_may_call_back_into_the_hub() {
        auto& hub = DataHub::instance();
        const QString first = pull_topic("reenter_a");
        const QString second = pull_topic("reenter_b");
        QObject owner;
        QStringList heard;
        // Each slot drops both subscriptions and publishes: neither may deadlock, and a
        // topic is never reported twice.
        const auto slot_for = [&](const QString& topic) {
            return [&, topic](const QString&) {
                heard << topic;
                hub.unsubscribe_errors(&owner, topic);
                hub.publish(topic, 1);
            };
        };
        hub.subscribe_errors(&owner, first, slot_for(first));
        hub.subscribe_errors(&owner, second, slot_for(second));
        ask(first);
        ask(second);
        QTest::qWait(kTimeoutMs + 20);
        hub.tick_scheduler();
        heard.sort();
        QCOMPARE(heard, (QStringList{first, second}));
        QCOMPARE(hub.last_error(first), QString());
    }
};

QTEST_GUILESS_MAIN(TstDataHubFailures)
#include "tst_datahub_failures.moc"
