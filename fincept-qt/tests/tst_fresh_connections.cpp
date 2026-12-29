// src/network/http/FreshConnections.h — after an outage or a sleep requests go out on new connections,
// and those under way still end. Against a loopback server (no outside network).

#include "network/http/FreshConnections.h"

#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using fincept::net::NetworkWatch;

namespace {

/// Answers every request but those for /slow, keeps connections open and counts them.
class KeepAliveServer : public QObject {
  public:
    KeepAliveServer() {
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = server_.nextPendingConnection()) {
                ++connections;
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                    const QByteArray request = s->readAll();
                    if (request.startsWith("GET /slow"))
                        slow = s;
                    else if (request.contains("\r\n\r\n"))
                        answer(s);
                });
            }
        });
        server_.listen(QHostAddress::LocalHost, 0);
    }
    static void answer(QTcpSocket* s) { s->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"); }
    QUrl url(const char* path) const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(server_.serverPort()).arg(QLatin1String(path)));
    }

    int connections = 0;
    QPointer<QTcpSocket> slow;

  private:
    QTcpServer server_;
};

} // namespace

class TestFreshConnections : public QObject {
    Q_OBJECT
  private slots:

    void a_return_of_the_network_means_new_connections() {
        KeepAliveServer server;
        QObject owner;
        QNetworkAccessManager* nam = nullptr;
        fincept::net::keep_connections_fresh(&owner, nam, [&owner]() { return new QNetworkAccessManager(&owner); });
        const QPointer<QNetworkAccessManager> first = nam;
        const auto get = [&](const char* path) {
            std::unique_ptr<QNetworkReply> reply(nam->get(QNetworkRequest(server.url(path))));
            return QTest::qWaitFor([&reply]() { return reply->isFinished(); }, 3000) ? reply->readAll() : QByteArray();
        };
        QCOMPARE(get("/a"), QByteArray("ok"));
        QCOMPARE(get("/b"), QByteArray("ok"));
        QCOMPARE(server.connections, 1); // kept open

        emit NetworkWatch::instance().back(true);
        QVERIFY(nam && nam != first);
        QCOMPARE(get("/c"), QByteArray("ok"));
        QCOMPARE(server.connections, 2);
        QTRY_VERIFY(first.isNull());
    }

    void a_request_under_way_is_left_alone() {
        KeepAliveServer server;
        QObject owner;
        QNetworkAccessManager* nam = nullptr;
        fincept::net::keep_connections_fresh(&owner, nam, [&owner]() { return new QNetworkAccessManager(&owner); });
        const QPointer<QNetworkAccessManager> first = nam;
        QNetworkReply* slow = nam->get(QNetworkRequest(server.url("/slow")));
        QNetworkReply* done = nam->get(QNetworkRequest(server.url("/a")));
        QTRY_VERIFY(server.slow && done->isFinished());

        emit NetworkWatch::instance().back(false);
        emit NetworkWatch::instance().back(false);
        done->deleteLater();
        QTest::qWait(50);
        QVERIFY(first); // still has a reply to deliver
        KeepAliveServer::answer(server.slow);
        QTRY_VERIFY(slow->isFinished());
        QCOMPARE(slow->error(), QNetworkReply::NoError);
        QCOMPARE(slow->readAll(), QByteArray("ok"));
        slow->deleteLater();
        QTRY_VERIFY(first.isNull());
    }

    void nothing_happens_once_the_owner_is_gone() {
        auto owner = std::make_unique<QObject>();
        QNetworkAccessManager* nam = nullptr;
        fincept::net::keep_connections_fresh(owner.get(), nam,
                                             [o = owner.get()]() { return new QNetworkAccessManager(o); });
        QNetworkAccessManager* const last = nam;
        owner.reset();
        emit NetworkWatch::instance().back(false);
        QCOMPARE(nam, last);
    }
};

QTEST_GUILESS_MAIN(TestFreshConnections)
#include "tst_fresh_connections.moc"
