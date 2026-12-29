// tst_ws_reconnect_policy — src/network/websocket/WsReconnectPolicy.h: when a dropped
// WebSocket is tried again, and which refusals end the attempts. Pure, no socket.
#include "network/websocket/WsReconnectPolicy.h"

#include <QtTest/QtTest>

using namespace fincept::ws_policy;

class TestWsReconnectPolicy : public QObject {
    Q_OBJECT
  private slots:

    void the_fast_phase_doubles_up_to_thirty_seconds() {
        const QVector<int> want{1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000, 30000, 30000};
        QCOMPARE(int(want.size()), kFastAttempts);
        for (int i = 0; i < want.size(); ++i) {
            QCOMPARE(reconnect_delay_ms(i, 0.0), want.at(i));
            QCOMPARE(reconnect_delay_ms(i, 0.99), want.at(i)); // no spread in the fast phase
        }
        QCOMPARE(reconnect_delay_ms(-3, 0.5), 1000);
    }

    void the_slow_phase_never_ends_and_stays_in_its_band() {
        for (int retries : {kFastAttempts, kFastAttempts + 1, 100, 31, 32, 33, 1'000'000, 2'147'483'647}) {
            QCOMPARE(reconnect_delay_ms(retries, 0.0), kSlowMinMs);
            QCOMPARE(reconnect_delay_ms(retries, 1.0), kSlowMaxMs);
            const int mid = reconnect_delay_ms(retries, 0.5);
            QVERIFY(mid > kSlowMinMs && mid < kSlowMaxMs);
            QCOMPARE(reconnect_delay_ms(retries, -5.0), kSlowMinMs);
            QCOMPARE(reconnect_delay_ms(retries, 7.0), kSlowMaxMs);
        }
    }

    void the_status_is_read_from_qts_error_text_data() {
        QTest::addColumn<QString>("error");
        QTest::addColumn<int>("status");
        QTest::newRow("403") << "QWebSocketPrivate::processHandshake: Unhandled http status code: 403 (Forbidden)."
                             << 403;
        QTest::newRow("503") << "QWebSocketPrivate::processHandshake: Unhandled http status code: 503 (Service "
                                "Unavailable)."
                             << 503;
        QTest::newRow("no reason phrase")
            << "QWebSocketPrivate::processHandshake: Unhandled http status code: 404 ()." << 404;
        QTest::newRow("401 challenge")
            << "QWebSocketPrivate::processHandshake: Unsupported WWW-Authenticate challenge(s) encountered." << 401;
        QTest::newRow("401 basic") << "QWebSocket::processHandshake: Host requires authentication" << 401;
        QTest::newRow("400")
            << "QWebSocketPrivate::processHandshake: Unknown error condition encountered. Aborting connection." << 400;
        QTest::newRow("refused port") << "Connection refused" << 0;
        QTest::newRow("dropped") << "The remote host closed the connection" << 0;
        QTest::newRow("dns") << "Host not found" << 0;
        QTest::newRow("tls") << "The TLS/SSL connection has been closed" << 0;
        QTest::newRow("a number that is no status") << "Socket operation timed out (403 ms)" << 0;
        QTest::newRow("empty") << "" << 0;
    }
    void the_status_is_read_from_qts_error_text() {
        QFETCH(QString, error);
        QFETCH(int, status);
        QCOMPARE(handshake_refusal_status(error), status);
    }

    void only_refusals_that_time_cannot_change_are_permanent() {
        for (int s : {400, 401, 403, 404, 405, 410, 451, 499})
            QVERIFY2(is_permanent_refusal(s), qPrintable(QString::number(s)));
        for (int s : {0, 101, 200, 301, 302, 307, 408, 425, 429, 500, 502, 503, 504, 521})
            QVERIFY2(!is_permanent_refusal(s), qPrintable(QString::number(s)));
    }
};

QTEST_APPLESS_MAIN(TestWsReconnectPolicy)
#include "tst_ws_reconnect_policy.moc"
