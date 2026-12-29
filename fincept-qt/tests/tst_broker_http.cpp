// BrokerHttp against a small local server: an order must never be sent twice.

#include "trading/brokers/BrokerHttp.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using fincept::trading::BrokerHttp;

namespace {

/// Counts requests; answers with `reply`, or closes the connection without a word when it is empty.
class LocalServer : public QTcpServer {
  public:
    LocalServer() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                received[socket] += socket->readAll();
                const QByteArray& all = received[socket];
                const auto head = all.indexOf("\r\n\r\n");
                if (head < 0 || all.size() < head + 4 + body_size)
                    return;
                ++requests;
                last = all;
                received.remove(socket);
                if (!reply.isEmpty())
                    socket->write(reply);
                socket->disconnectFromHost();
            });
        });
    }
    QString url() const { return QString("http://127.0.0.1:%1/orders").arg(serverPort()); }

    int requests = 0;
    qsizetype body_size = 0;
    QByteArray reply;
    QByteArray last;
    QHash<QTcpSocket*, QByteArray> received;
};

const QByteArray kOk = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 16\r\n"
                       "Connection: close\r\n\r\n{\"order_id\":\"7\"}";

} // namespace

class TstBrokerHttp : public QObject {
    Q_OBJECT

  private slots:
    void an_order_that_gets_no_answer_is_sent_once() {
        LocalServer server;
        const QJsonObject order{{"symbol", "RELIANCE"}, {"quantity", 10}};
        server.body_size = QJsonDocument(order).toJson(QJsonDocument::Compact).size();
        for (const char* method : {"POST", "PUT", "PATCH", "DELETE"}) {
            server.requests = 0;
            const auto answer = BrokerHttp::instance().send(
                method, server.url(), QJsonDocument(order).toJson(QJsonDocument::Compact), "application/json");
            QTest::qWait(200); // a repeat would arrive now
            QVERIFY2(!answer.success, method);
            QVERIFY2(answer.error.contains("outcome unknown"), qPrintable(answer.error));
            QCOMPARE(server.requests, 1);
        }
    }

    void an_answered_order_carries_its_body() {
        LocalServer server;
        server.reply = kOk;
        const QJsonObject order{{"symbol", "RELIANCE"}, {"quantity", 10}};
        server.body_size = QJsonDocument(order).toJson(QJsonDocument::Compact).size();
        const auto answer = BrokerHttp::instance().post_json(server.url(), order);
        QVERIFY2(answer.success, qPrintable(answer.error));
        QCOMPARE(server.requests, 1);
        QVERIFY(server.last.startsWith("POST /orders "));
        QVERIFY(server.last.endsWith(R"({"quantity":10,"symbol":"RELIANCE"})"));
        QVERIFY(server.last.contains("application/json"));
    }

    void a_refused_connection_never_reached_the_broker() {
        QString url;
        {
            LocalServer gone;
            url = gone.url();
        }
        const auto answer = BrokerHttp::instance().post_json(url, {{"a", 1}});
        QVERIFY(!answer.success);
        QVERIFY(!answer.error.contains("outcome unknown"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerHttp)
#include "tst_broker_http.moc"
