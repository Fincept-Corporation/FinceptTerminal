// src/core/net/NetworkWatch.{h,cpp} — when the terminal says "offline", since when, and when it
// tells everybody to try again.

#include "core/net/NetworkWatch.h"

#include <QSignalSpy>
#include <QTest>
#include <QThread>

using fincept::net::NetworkWatch;
using Reach = fincept::net::NetworkWatch::Reach;

namespace {

/// A watch with a clock of its own, and everything it said.
struct Watched {
    Watched() {
        watch.set_clock([this]() { return now; });
    }
    qint64 now = 1'000'000;
    NetworkWatch watch;
    QSignalSpy changed{&watch, &NetworkWatch::offline_changed};
    QSignalSpy check{&watch, &NetworkWatch::check_needed};
    QSignalSpy back{&watch, &NetworkWatch::back};
};

} // namespace

class TestNetworkWatch : public QObject {
    Q_OBJECT
  private slots:

    void nothing_happens_while_all_is_well() {
        Watched w;
        w.watch.set_reach(Reach::Full);
        w.watch.set_reach(Reach::Unknown);
        w.watch.set_answered(true);
        w.watch.set_answered(false); // a server that is down is not a connection that is down
        QVERIFY(!w.watch.offline());
        QCOMPARE(w.changed.count() + w.check.count() + w.back.count(), 0);
    }

    void offline_needs_two_witnesses() {
        Watched w;
        w.watch.set_reach(Reach::None);
        QCOMPARE(w.check.count(), 1); // the system alone may be wrong
        QVERIFY(!w.watch.offline());
        w.now += 5'000;
        w.watch.set_answered(false);
        QVERIFY(w.watch.offline());
        QCOMPARE(w.watch.offline_since_ms(), 1'000'000); // since the system said so
        QCOMPARE(w.changed.count(), 1);
        w.watch.set_answered(false);
        w.watch.set_reach(Reach::Limited); // the network is there again, the internet is not
        QCOMPARE(w.changed.count(), 1);
        QCOMPARE(w.watch.offline_since_ms(), 1'000'000);
        QCOMPARE(w.back.count(), 0);

        w.now += 60'000;
        w.watch.set_reach(Reach::Full);
        QVERIFY(!w.watch.offline());
        QCOMPARE(w.watch.offline_since_ms(), 0);
        QCOMPARE(w.changed.count(), 2);
        QCOMPARE(w.back.count(), 1);
        QCOMPARE(w.back.first().first().toBool(), false);
        QCOMPARE(w.watch.returns(), 1);
    }

    void a_system_that_is_wrong_is_overruled() {
        Watched w;
        w.watch.set_reach(Reach::Limited); // a company network without access to Microsoft's test page
        w.watch.set_answered(true);
        QVERIFY(!w.watch.offline());
        QVERIFY(w.watch.in_doubt()); // to be asked again now and then
        w.now += 3'600'000;
        w.watch.set_answered(false);
        QVERIFY(w.watch.offline());
        QCOMPARE(w.watch.offline_since_ms(), 1'000'000 + 3'600'000); // not since an hour ago
        w.now += 20'000;
        w.watch.set_answered(true); // the system still says "limited"
        QVERIFY(!w.watch.offline());
        QCOMPARE(w.back.count(), 1);
        QVERIFY(w.watch.in_doubt());
    }

    void a_short_interruption_is_told_too() {
        Watched w;
        w.watch.set_reach(Reach::None);
        w.now += 500;
        w.watch.set_reach(Reach::Full);
        QCOMPARE(w.back.count(), 0); // nothing notices that
        w.watch.set_reach(Reach::None);
        w.now += 4'000; // another Wi-Fi: over before anybody could be asked, but the address changed
        w.watch.set_reach(Reach::Full);
        QCOMPARE(w.back.count(), 1);
        QCOMPARE(w.changed.count(), 0);
    }

    void doubt_without_an_interruption_is_no_return() {
        Watched w;
        w.watch.set_reach(Reach::Limited);
        w.watch.set_answered(true);
        w.now += 600'000;
        w.watch.set_reach(Reach::Full);
        QCOMPARE(w.back.count(), 0);
    }

    void a_live_connection_is_a_witness() {
        Watched w;
        w.watch.set_reach(Reach::Limited);
        w.now += 1'000;
        w.watch.heard();
        w.now += 4'000;
        w.watch.set_answered(false); // our own servers are blocked here, the broker is not
        QVERIFY(!w.watch.offline());

        // Heard before the connection went does not count.
        Watched x;
        x.watch.heard();
        x.now += 1'000;
        x.watch.set_reach(Reach::None);
        x.now += 4'000;
        x.watch.set_answered(false);
        QVERIFY(x.watch.offline());
        x.now += 1'000;
        x.watch.heard(); // from a socket's thread
        QTRY_VERIFY(!x.watch.offline());
        QCOMPARE(x.back.count(), 1);
    }

    void a_sleep_is_a_long_pause() {
        Watched w;
        w.watch.tick();
        for (int i = 0; i < 5; ++i) {
            w.now += NetworkWatch::kTickMs + 30'000; // a busy GUI thread
            w.watch.tick();
        }
        QCOMPARE(w.back.count(), 0);
        w.now += 8 * 3'600'000;
        w.watch.tick();
        QCOMPARE(w.back.count(), 1);
        QCOMPARE(w.watch.returns(), 1);
        QCOMPARE(w.back.first().first().toBool(), true);
        w.now += NetworkWatch::kTickMs;
        w.watch.tick();
        QCOMPARE(w.back.count(), 1);
    }

    void the_shared_one_lives_on_the_main_thread() {
        // A socket on a worker thread may be the first to ask for it.
        NetworkWatch* watch = nullptr;
        std::unique_ptr<QThread> worker(QThread::create([&watch]() { watch = &NetworkWatch::instance(); }));
        worker->start();
        QVERIFY(worker->wait(5000));
        QCOMPARE(watch, &NetworkWatch::instance());
        QCOMPARE(watch->thread(), QCoreApplication::instance()->thread());
    }
};

QTEST_GUILESS_MAIN(TestNetworkWatch)
#include "tst_network_watch.moc"
