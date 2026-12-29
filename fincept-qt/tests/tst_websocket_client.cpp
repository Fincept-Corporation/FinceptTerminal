// tst_websocket_client — src/network/websocket/WebSocketClient.{h,cpp} against a loopback
// server that misbehaves on purpose (no outside network): refusals that end the retries,
// failures that never do, a server that accepts and hangs up, links that die without a
// close, a handshake that is never answered, and an owner that acts from its handlers.
// The waits are shortened through ws_policy::Timing; the real ones are checked in
// tst_ws_reconnect_policy.
#include "core/net/NetworkWatch.h"
#include "network/websocket/WebSocketClient.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QtTest/QtTest>

#include <memory>

using fincept::WebSocketClient;
using fincept::net::NetworkWatch;
using State = fincept::WebSocketClient::State;

namespace {

/// Speaks just enough of RFC 6455 to be a bad server.
class RawServer : public QObject {
  public:
    enum class Mode {
        Refuse,          ///< answer the handshake with `refusal`
        HangUp,          ///< close without an answer
        NeverAnswer,     ///< take the request and stay silent
        Accept,          ///< complete the handshake
        AcceptThenHangUp ///< complete the handshake and close at once
    };

    RawServer() {
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = server_.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [this, s]() { read(s); });
                connect(s, &QTcpSocket::disconnected, this, [this, s]() {
                    in_.remove(s);
                    open_.remove(s);
                    s->deleteLater();
                });
            }
        });
        started_ = server_.listen(QHostAddress::LocalHost, 0);
    }

    bool started() const { return started_; }
    QString url() const { return QStringLiteral("ws://127.0.0.1:%1/feed?token=secret").arg(server_.serverPort()); }

    void send_text(const QByteArray& text) {
        for (auto it = open_.cbegin(); it != open_.cend(); ++it)
            write_frame(it.key(), 0x1, text);
    }
    void hang_up() {
        const auto sockets = open_.keys();
        for (QTcpSocket* s : sockets)
            s->abort();
    }

    Mode mode = Mode::Accept;
    QByteArray refusal = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    bool answer_pings = true;
    int handshakes = 0; ///< requests received
    int pings = 0;
    QByteArray last_request; ///< head of the newest one, as sent

  private:
    static void write_frame(QTcpSocket* s, quint8 opcode, const QByteArray& payload) {
        QByteArray f;
        f.append(char(0x80 | opcode));
        f.append(char(payload.size())); // the tests send short frames only
        f.append(payload);
        s->write(f);
    }

    void read(QTcpSocket* s) {
        QByteArray& in = in_[s];
        in += s->readAll();
        if (!open_.contains(s)) {
            const qsizetype end = in.indexOf("\r\n\r\n");
            if (end < 0)
                return;
            const QByteArray head = in.left(end);
            in.remove(0, end + 4);
            ++handshakes;
            last_request = head;
            answer_handshake(s, head);
            return;
        }
        while (in.size() >= 6) { // client frames are masked: 2 + 4 + payload
            const quint8 opcode = quint8(in.at(0)) & 0x0f;
            const int len = quint8(in.at(1)) & 0x7f;
            if (in.size() < 6 + len)
                return;
            QByteArray payload = in.mid(6, len);
            for (int i = 0; i < len; ++i)
                payload[i] = char(payload.at(i) ^ in.at(2 + i % 4));
            in.remove(0, 6 + len);
            if (opcode == 0x9) {
                ++pings;
                if (answer_pings)
                    write_frame(s, 0xA, payload);
            } else if (opcode == 0x1) {
                write_frame(s, 0x1, payload); // echo
            } else if (opcode == 0x8) {
                write_frame(s, 0x8, payload);
                s->disconnectFromHost();
                return;
            }
        }
    }

    void answer_handshake(QTcpSocket* s, const QByteArray& head) {
        if (mode == Mode::NeverAnswer)
            return;
        if (mode == Mode::HangUp) {
            s->abort();
            return;
        }
        if (mode == Mode::Refuse) {
            s->write(refusal);
            s->disconnectFromHost();
            return;
        }
        QByteArray key;
        for (const QByteArray& line : head.split('\n')) {
            if (line.toLower().startsWith("sec-websocket-key:"))
                key = line.mid(line.indexOf(':') + 1).trimmed();
        }
        const QByteArray accept =
            QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
        s->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: " +
                 accept + "\r\n\r\n");
        open_.insert(s, true);
        if (mode == Mode::AcceptThenHangUp) {
            s->flush();
            s->disconnectFromHost();
        }
    }

    bool started_ = false;
    QHash<QTcpSocket*, QByteArray> in_;
    QHash<QTcpSocket*, bool> open_;
    QTcpServer server_; // last: its sockets close while the tables above still exist
};

/// Everything a client reports, in order.
struct Seen {
    explicit Seen(WebSocketClient& c)
        : connected(&c, &WebSocketClient::connected),
          disconnected(&c, &WebSocketClient::disconnected),
          errors(&c, &WebSocketClient::error_occurred),
          gave_up(&c, &WebSocketClient::gave_up),
          messages(&c, &WebSocketClient::message_received) {}
    QSignalSpy connected;
    QSignalSpy disconnected;
    QSignalSpy errors;
    QSignalSpy gave_up;
    QSignalSpy messages;
};

/// 1 s of the real schedule is 1 ms here; the 30-60 s of the slow phase 30-60 ms.
fincept::ws_policy::Timing quick() {
    fincept::ws_policy::Timing t;
    t.handshake_timeout_ms = 5000;
    t.ping_interval_ms = 60'000; // off unless a test is about pings
    t.stable_after_ms = 60'000;
    t.retry_scale = 0.001;
    return t;
}

} // namespace

class TestWebSocketClient : public QObject {
    Q_OBJECT
  private slots:

    void connects_talks_and_closes_on_request() {
        RawServer server;
        QVERIFY(server.started());
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        QCOMPARE(c.state(), State::Idle);
        c.connect_to(server.url());
        QCOMPARE(c.state(), State::Connecting);
        QTRY_COMPARE(c.state(), State::Connected);
        QVERIFY(c.is_connected());
        c.send(QStringLiteral("hello"));
        QTRY_COMPARE(seen.messages.count(), 1);
        QCOMPARE(seen.messages.at(0).at(0).toString(), QStringLiteral("hello"));

        c.disconnect();
        QCOMPARE(c.state(), State::Idle);
        QTRY_COMPARE(seen.disconnected.count(), 1);
        QTest::qWait(120); // the owner closed it: no attempt may follow
        QCOMPARE(server.handshakes, 1);
        QCOMPARE(c.state(), State::Idle);
        QCOMPARE(seen.errors.count(), 0);
        QCOMPARE(seen.gave_up.count(), 0);
    }

    // Some servers know the client by its request headers alone, so a reconnect that
    // leaves them out is refused.
    void handshake_headers_go_with_every_connection() {
        RawServer server;
        WebSocketClient c;
        c.set_timing(quick());
        c.set_handshake_headers({{"X-Client-Code", "C123"}, {"X-Feed-Token", "feed:abc="}});
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        const auto sent = [&server](const QByteArray& line) {
            return server.last_request.toLower().contains("\r\n" + line.toLower());
        };
        QVERIFY2(sent("X-Client-Code: C123"), server.last_request.constData());
        QVERIFY2(sent("X-Feed-Token: feed:abc="), server.last_request.constData());

        server.last_request.clear();
        server.hang_up();
        QTRY_COMPARE(server.handshakes, 2);
        QTRY_COMPARE(c.state(), State::Connected);
        QVERIFY2(sent("X-Client-Code: C123"), server.last_request.constData());

        c.set_handshake_headers({}); // another account: nothing of the old one goes along
        c.connect_to(server.url());
        QTRY_COMPARE(server.handshakes, 3);
        QVERIFY2(!sent("X-Client-Code:"), server.last_request.constData());
    }

    void a_permanent_refusal_ends_the_attempts_data() {
        QTest::addColumn<QByteArray>("refusal");
        QTest::addColumn<QString>("status");
        const QByteArray tail = "\r\nContent-Length: 0\r\n\r\n";
        QTest::newRow("403") << QByteArray("HTTP/1.1 403 Forbidden" + tail) << "403";
        QTest::newRow("404") << QByteArray("HTTP/1.1 404 Not Found" + tail) << "404";
        QTest::newRow("400") << QByteArray("HTTP/1.1 400 Bad Request" + tail) << "400";
        QTest::newRow("401 without a challenge") << QByteArray("HTTP/1.1 401 Unauthorized" + tail) << "401";
        QTest::newRow("401 bearer") << QByteArray("HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Bearer" + tail)
                                    << "401";
        QTest::newRow("401 basic") << QByteArray("HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"x\"" +
                                                 tail)
                                   << "401";
    }
    void a_permanent_refusal_ends_the_attempts() {
        QFETCH(QByteArray, refusal);
        QFETCH(QString, status);
        RawServer server;
        server.mode = RawServer::Mode::Refuse;
        server.refusal = refusal;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        QVector<State> after; // what each disconnected() said would follow
        connect(&c, &WebSocketClient::disconnected, &c, [&]() { after.append(c.state()); });
        c.connect_to(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::GaveUp, 10'000);
        QCOMPARE(int(after.size()), fincept::ws_policy::kMaxRefusals);
        QCOMPARE(after.takeLast(), State::GaveUp);
        for (State s : std::as_const(after))
            QCOMPARE(s, State::Waiting);
        QCOMPARE(server.handshakes, fincept::ws_policy::kMaxRefusals);
        QCOMPARE(seen.disconnected.count(), fincept::ws_policy::kMaxRefusals);
        QVERIFY(seen.errors.count() >= fincept::ws_policy::kMaxRefusals);
        QCOMPARE(seen.gave_up.count(), 1);
        QVERIFY2(seen.gave_up.at(0).at(0).toString().contains(status), qPrintable(seen.gave_up.at(0).at(0).toString()));
        QTest::qWait(120); // longer than any scaled delay
        QCOMPARE(server.handshakes, fincept::ws_policy::kMaxRefusals);

        // The owner (new credentials) starts again.
        server.mode = RawServer::Mode::Accept;
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        QCOMPARE(seen.gave_up.count(), 1);
    }

    void other_failures_are_retried_without_end_data() {
        QTest::addColumn<int>("mode");
        QTest::addColumn<QByteArray>("refusal");
        QTest::newRow("dropped before an answer") << int(RawServer::Mode::HangUp) << QByteArray();
        QTest::newRow("503") << int(RawServer::Mode::Refuse)
                             << QByteArray("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n");
        QTest::newRow("429") << int(RawServer::Mode::Refuse)
                             << QByteArray("HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\n\r\n");
    }
    void other_failures_are_retried_without_end() {
        QFETCH(int, mode);
        QFETCH(QByteArray, refusal);
        RawServer server;
        server.mode = RawServer::Mode(mode);
        server.refusal = refusal;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        c.connect_to(server.url());
        const int past_the_fast_phase = fincept::ws_policy::kFastAttempts + 5;
        QTRY_VERIFY_WITH_TIMEOUT(server.handshakes >= past_the_fast_phase, 15'000);
        QCOMPARE(seen.gave_up.count(), 0);
        QVERIFY(c.state() == State::Waiting || c.state() == State::Connecting);
        server.mode = RawServer::Mode::Accept; // the outage ends
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::Connected, 5000);
        QCOMPARE(seen.connected.count(), 1);
    }

    void refusals_do_not_add_up_over_accepted_connections() {
        RawServer server;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        server.mode = RawServer::Mode::Refuse;
        c.connect_to(server.url());
        QTRY_VERIFY(server.handshakes >= fincept::ws_policy::kMaxRefusals - 4);
        server.mode = RawServer::Mode::Accept;
        QTRY_COMPARE(c.state(), State::Connected);
        const int before = server.handshakes;
        server.mode = RawServer::Mode::Refuse;
        server.hang_up();
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::GaveUp, 10'000);
        QCOMPARE(server.handshakes - before, fincept::ws_policy::kMaxRefusals);
    }

    void a_server_that_accepts_and_hangs_up_is_not_hammered() {
        RawServer server;
        server.mode = RawServer::Mode::AcceptThenHangUp;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        QElapsedTimer t;
        t.start();
        c.connect_to(server.url());
        QTRY_VERIFY_WITH_TIMEOUT(server.handshakes >= 9, 10'000);
        // 1 + 2 + 4 + 8 + 16 + 30 + 30 + 30 ms; with a counter that every accepted
        // handshake resets it would be 8.
        QVERIFY2(t.elapsed() >= 100, qPrintable(QString::number(t.elapsed())));
        QVERIFY(seen.connected.count() >= 8);
        QCOMPARE(seen.gave_up.count(), 0);
    }

    void a_connection_that_lasted_restarts_the_fast_phase() {
        RawServer server;
        server.mode = RawServer::Mode::HangUp;
        WebSocketClient c;
        auto timing = quick();
        timing.retry_scale = 0.02; // the first delay is 20 ms, the sixth 600 ms
        timing.stable_after_ms = 20;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_VERIFY_WITH_TIMEOUT(server.handshakes >= 5, 15'000);
        server.mode = RawServer::Mode::Accept;
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::Connected, 5000);
        QTest::qWait(60);
        QElapsedTimer t;
        qint64 back_after = -1;
        connect(&c, &WebSocketClient::connected, &c, [&]() { back_after = t.elapsed(); });
        t.start();
        server.hang_up();
        QTRY_COMPARE_WITH_TIMEOUT(seen.connected.count(), 2, 5000);
        QVERIFY2(back_after < 500, qPrintable(QString::number(back_after)));
    }

    void disconnect_while_waiting_stops_the_attempts() {
        RawServer server;
        server.mode = RawServer::Mode::HangUp;
        WebSocketClient c;
        c.set_timing(quick());
        c.connect_to(server.url());
        QTRY_VERIFY(server.handshakes >= 6); // delays are 30 ms and more by now
        QTRY_COMPARE(c.state(), State::Waiting);
        c.disconnect();
        QCOMPARE(c.state(), State::Idle);
        const int seen = server.handshakes;
        QTest::qWait(120);
        QCOMPARE(server.handshakes, seen);
    }

    void stop_reconnect_leaves_an_open_connection_open() {
        RawServer server;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        c.stop_reconnect();
        QCOMPARE(c.state(), State::Connected);
        server.hang_up();
        QTRY_COMPARE(seen.disconnected.count(), 1);
        QCOMPARE(c.state(), State::Idle);
        QTest::qWait(150);
        QCOMPARE(server.handshakes, 1);
        QCOMPARE(seen.gave_up.count(), 0);
    }

    void an_owner_that_reopens_from_its_handler_gets_one_connection() {
        RawServer server;
        WebSocketClient c;
        c.set_timing(quick());
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        int reopened = 0;
        connect(&c, &WebSocketClient::disconnected, &c, [&]() {
            if (reopened++ == 0)
                c.connect_to(server.url());
        });
        server.hang_up();
        QTRY_COMPARE(server.handshakes, 2);
        QTRY_COMPARE(c.state(), State::Connected);
        QTest::qWait(150); // a retry armed behind the owner's back would fire by now
        QCOMPARE(server.handshakes, 2);
        QCOMPARE(reopened, 1);
        QCOMPARE(c.state(), State::Connected);
    }

    void an_owner_that_reopens_from_its_error_handler_gets_one_connection() {
        RawServer server;
        server.mode = RawServer::Mode::NeverAnswer;
        WebSocketClient c;
        auto timing = quick();
        timing.handshake_timeout_ms = 60;
        c.set_timing(timing);
        int reopened = 0;
        connect(&c, &WebSocketClient::error_occurred, &c, [&]() {
            if (reopened++ == 0) {
                server.mode = RawServer::Mode::Accept;
                c.connect_to(server.url());
            }
        });
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        QTest::qWait(150);
        QCOMPARE(server.handshakes, 2);
        QCOMPARE(c.state(), State::Connected);
    }

    void a_link_that_died_silently_is_found_data() {
        QTest::addColumn<bool>("busy");
        QTest::newRow("quiet feed") << false;
        QTest::newRow("busy feed") << true;
    }
    void a_link_that_died_silently_is_found() {
        QFETCH(bool, busy);
        RawServer server;
        WebSocketClient c;
        auto timing = quick();
        timing.ping_interval_ms = 50;
        c.set_timing(timing);
        Seen seen(c);
        QTimer data;
        connect(&data, &QTimer::timeout, &server, [&]() { server.send_text("tick"); });
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        if (busy)
            data.start(10);
        QTRY_VERIFY(server.pings >= 1); // asked even while data flows: that is how it learns
        QTest::qWait(120);
        QCOMPARE(seen.disconnected.count(), 0);

        // The link dies: nothing arrives any more, but nobody closes the connection.
        data.stop();
        server.answer_pings = false;
        const int pings_before = server.pings;
        connect(&c, &WebSocketClient::disconnected, &server, [&]() { server.answer_pings = true; });
        QTRY_COMPARE_WITH_TIMEOUT(seen.disconnected.count(), 1, 3000);
        QVERIFY(server.pings - pings_before >= fincept::ws_policy::kMaxUnansweredPings);
        QCOMPARE(seen.errors.count(), 1);
        QTRY_COMPARE(server.handshakes, 2); // and it reconnects by itself
        QTRY_COMPARE(c.state(), State::Connected);
        QTest::qWait(300);
        QCOMPARE(seen.disconnected.count(), 1);
    }

    void a_quiet_feed_that_answers_pings_stays_connected() {
        RawServer server;
        WebSocketClient c;
        auto timing = quick();
        timing.ping_interval_ms = 50;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        QTest::qWait(600);
        QCOMPARE(c.state(), State::Connected);
        QCOMPARE(server.handshakes, 1);
        QCOMPARE(seen.disconnected.count(), 0);
        QVERIFY(server.pings >= 3);
    }

    void a_server_that_never_answers_pings_is_not_judged() {
        RawServer server;
        server.answer_pings = false;
        WebSocketClient c;
        auto timing = quick();
        timing.ping_interval_ms = 50;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        QTest::qWait(600);
        QCOMPARE(c.state(), State::Connected);
        QCOMPARE(server.handshakes, 1);
        QCOMPARE(seen.disconnected.count(), 0);
        QCOMPARE(seen.errors.count(), 0);
    }

    void a_returning_network_ends_the_wait() {
        RawServer server;
        server.mode = RawServer::Mode::HangUp;
        WebSocketClient c;
        auto timing = quick();
        timing.retry_scale = 0.2; // the second attempt would come after 200 ms, the third 400 ms later …
        c.set_timing(timing);
        c.connect_to(server.url());
        QTRY_VERIFY(server.handshakes >= 4);
        QTRY_COMPARE(c.state(), State::Waiting);
        server.mode = RawServer::Mode::Accept;
        emit NetworkWatch::instance().back(false);
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::Connected, 500); // not after 1.6 s

        c.disconnect();
        QTRY_COMPARE(c.state(), State::Idle);
        const int before = server.handshakes;
        emit NetworkWatch::instance().back(true);
        QTest::qWait(300);
        QCOMPARE(server.handshakes, before); // the owner closed it
    }

    void a_live_connection_survives_the_return() {
        RawServer server;
        WebSocketClient c;
        auto timing = quick();
        timing.ping_interval_ms = 100;
        timing.quick_ping_ms = 40;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_VERIFY(server.pings >= 1);
        QTest::qWait(50);
        const int before = server.pings;
        emit NetworkWatch::instance().back(true);
        QTRY_VERIFY(server.pings > before); // asked at once
        QTest::qWait(400);
        QCOMPARE(seen.disconnected.count(), 0);
        QCOMPARE(server.handshakes, 1);
    }

    void a_dead_connection_is_found_quickly_after_the_return() {
        RawServer server;
        WebSocketClient c;
        auto timing = quick();
        timing.ping_interval_ms = 100;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_VERIFY(server.pings >= 1);
        QTest::qWait(50);
        timing.ping_interval_ms = 60'000; // the usual check would take minutes
        timing.quick_ping_ms = 40;
        c.set_timing(timing);
        server.answer_pings = false;
        connect(&c, &WebSocketClient::disconnected, &server, [&]() { server.answer_pings = true; });
        emit NetworkWatch::instance().back(false);
        QTRY_COMPARE_WITH_TIMEOUT(seen.disconnected.count(), 1, 1000);
        QTRY_COMPARE(server.handshakes, 2);
        QTRY_COMPARE(c.state(), State::Connected);
    }

    void a_connection_that_cannot_tell_is_renewed_after_a_sleep() {
        RawServer server;
        server.answer_pings = false;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_COMPARE(c.state(), State::Connected);
        emit NetworkWatch::instance().back(false); // it may well be alive
        QTest::qWait(100);
        QCOMPARE(seen.disconnected.count(), 0);
        emit NetworkWatch::instance().back(true);
        QTRY_COMPARE(seen.disconnected.count(), 1);
        QTRY_COMPARE(server.handshakes, 2);
        QTRY_COMPARE(c.state(), State::Connected);
    }

    void a_handshake_that_is_never_answered_is_given_up_and_retried() {
        RawServer server;
        server.mode = RawServer::Mode::NeverAnswer;
        WebSocketClient c;
        auto timing = quick();
        timing.handshake_timeout_ms = 80;
        c.set_timing(timing);
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_VERIFY(server.handshakes >= 3);
        QVERIFY(seen.disconnected.count() >= 2);
        QCOMPARE(seen.errors.count(), seen.disconnected.count()); // each with its reason
        QCOMPARE(seen.gave_up.count(), 0);
        server.mode = RawServer::Mode::Accept;
        QTRY_COMPARE_WITH_TIMEOUT(c.state(), State::Connected, 5000);
    }

    void a_handshake_the_owner_cancelled_ends_without_an_error() {
        RawServer server;
        server.mode = RawServer::Mode::NeverAnswer;
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        c.connect_to(server.url());
        QTRY_COMPARE(server.handshakes, 1);
        c.disconnect();
        QCOMPARE(c.state(), State::Idle);
        QTRY_COMPARE(seen.disconnected.count(), 1);
        QTest::qWait(100);
        QCOMPARE(seen.errors.count(), 0);
        QCOMPARE(server.handshakes, 1);
        QCOMPARE(c.state(), State::Idle);
    }

    void an_unusable_address_is_not_retried_data() {
        QTest::addColumn<QString>("url");
        QTest::newRow("other scheme") << "http://127.0.0.1/";
        QTest::newRow("no scheme") << "127.0.0.1";
        QTest::newRow("empty") << "";
    }
    void an_unusable_address_is_not_retried() {
        QFETCH(QString, url);
        WebSocketClient c;
        c.set_timing(quick());
        Seen seen(c);
        c.connect_to(url);
        QTRY_COMPARE(c.state(), State::GaveUp);
        QCOMPARE(seen.gave_up.count(), 1);
        QCOMPARE(seen.disconnected.count(), 1);
        QCOMPARE(seen.errors.count(), 1);
        QTest::qWait(60);
        QCOMPARE(seen.errors.count(), 1);
    }

    // The timers must travel with the object: a value member without a parent stays
    // behind and is then started from the wrong thread, which Qt refuses.
    void works_on_another_thread() {
        RawServer server;
        QThread worker;
        auto* c = new WebSocketClient;
        c->set_timing(quick());
        c->moveToThread(&worker);
        connect(&worker, &QThread::finished, c, &QObject::deleteLater);
        worker.start();
        QTest::failOnWarning(QRegularExpression(QStringLiteral("thread")));
        c->connect_to(server.url());
        QTRY_COMPARE(c->state(), State::Connected);
        server.hang_up();
        QTRY_COMPARE(server.handshakes, 2); // the reconnect timer ran over there
        QTRY_COMPARE(c->state(), State::Connected);
        c->disconnect();
        QTRY_COMPARE(c->state(), State::Idle);
        worker.quit();
        QVERIFY(worker.wait(5000));
    }

    void can_be_deleted_from_its_own_disconnected_signal() {
        RawServer server;
        auto* c = new WebSocketClient;
        c->set_timing(quick());
        QPointer<WebSocketClient> guard(c);
        c->connect_to(server.url());
        QTRY_COMPARE(c->state(), State::Connected);
        connect(c, &WebSocketClient::disconnected, c, [c]() { c->deleteLater(); });
        server.hang_up();
        QTRY_VERIFY(guard.isNull());
    }
};

QTEST_GUILESS_MAIN(TestWebSocketClient)
#include "tst_websocket_client.moc"
