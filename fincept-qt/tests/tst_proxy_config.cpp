// src/core/net/ProxyConfig — which way goes what? A server on this computer plays the proxy and notes what it
// is asked for; no test needs a network. The environment of the test is the one child programs get.

#include "core/net/ProxyConfig.h"

#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QWebSocket>

#include <atomic>
#include <memory>

using namespace fincept::net;
using Mode = ProxySettings::Mode;

namespace {

constexpr const char* const kNames[] = {"HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY", "FINCEPT_PROXY_SET",
#ifndef Q_OS_WIN
                                        "https_proxy", "http_proxy", "all_proxy", "no_proxy"
#endif
};

void clear_environment() {
    for (const char* name : kNames)
        qunsetenv(name);
}

/// Answers every request with `answer`.
class Server : public QTcpServer {
  public:
    explicit Server(QByteArray answer) : answer_(std::move(answer)) {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                    const QByteArray text = s->readAll();
                    asked << QString::fromLatin1(text.left(text.indexOf("\r\n")));
                    if (const qsizetype at = text.toLower().indexOf("proxy-authorization: "); at >= 0)
                        credentials = text.mid(at + 21, text.indexOf("\r\n", at) - at - 21);
                    s->write(answer_);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QStringList asked;
    QByteArray credentials;

  private:
    QByteArray answer_;
};

const QByteArray kDenied = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
const QByteArray kFine = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";

ProxySettings through(const QTcpServer& server) {
    ProxySettings s;
    s.mode = Mode::Manual;
    s.host = QStringLiteral("127.0.0.1");
    s.port = server.serverPort();
    return s;
}

QNetworkReply::NetworkError fetch(const QString& url) {
    QNetworkAccessManager manager;
    QNetworkRequest request{QUrl(url)};
    request.setTransferTimeout(5000);
    std::unique_ptr<QNetworkReply> reply(manager.get(request));
    QSignalSpy done(reply.get(), &QNetworkReply::finished);
    if (!reply->isFinished())
        done.wait(8000);
    return reply->error();
}

QNetworkProxy proxy_for(const QString& url) {
    return QNetworkProxyFactory::proxyForQuery(QNetworkProxyQuery(QUrl(url))).constFirst();
}

} // namespace

class TstProxyConfig : public QObject {
    Q_OBJECT
  private slots:

    void init() { clear_environment(); }
    void cleanup() {
        clear_environment();
        QNetworkProxyFactory::setUseSystemConfiguration(false);
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }

    // ── What people type ──

    void addresses_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("address"); // empty: refused
        QTest::addColumn<QString>("user");
        QTest::newRow("plain") << "proxy.corp:8080" << "proxy.corp:8080" << "";
        QTest::newRow("with scheme") << " http://Proxy.corp:3128/ " << "proxy.corp:3128" << "";
        QTest::newRow("number") << "10.1.2.3:8080" << "10.1.2.3:8080" << "";
        QTest::newRow("ipv6") << "http://[fd00::1]:8080" << "[fd00::1]:8080" << "";
        QTest::newRow("with name") << "http://us%40er:p%3Aw@proxy.corp:8080" << "proxy.corp:8080" << "us@er|p:w";
        QTest::newRow("no port") << "proxy.corp" << "" << "";
        QTest::newRow("socks") << "socks5://127.0.0.1:1080" << "" << "";
        QTest::newRow("https") << "https://proxy.corp:8080" << "" << "";
        QTest::newRow("nothing") << "  " << "" << "";
        QTest::newRow("nonsense") << "http://:8080" << "" << "";
    }
    void addresses() {
        QFETCH(QString, text);
        QFETCH(QString, address);
        QFETCH(QString, user);
        ProxySettings s;
        const QString problem = s.set_address(text);
        QCOMPARE(problem.isEmpty(), !address.isEmpty());
        QCOMPARE(s.address(), address);
        QCOMPARE(s.user.isEmpty() ? QString() : s.user + QLatin1Char('|') + s.password, user);
        if (!address.isEmpty()) { // what is stored reads back
            ProxySettings again;
            QVERIFY(again.set_address(s.address()).isEmpty());
            QCOMPARE(again.address(), address);
        }
    }

    // ── Exceptions ──

    void exceptions_data() {
        QTest::addColumn<QString>("host");
        QTest::addColumn<QStringList>("direct");
        QTest::addColumn<bool>("without");
        const QStringList corp{".corp.example", "*.lan", "printer", "10.0.0.0/8", "192.168.1.7"};
        QTest::newRow("this computer") << "localhost" << QStringList() << true;
        QTest::newRow("this computer, number") << "127.0.0.1" << QStringList() << true;
        QTest::newRow("this computer, ipv6") << "::1" << QStringList() << true;
        QTest::newRow("the internet") << "example.com" << corp << false;
        QTest::newRow("under a domain") << "wiki.corp.example" << corp << true;
        QTest::newRow("the domain") << "Corp.Example" << corp << true;
        QTest::newRow("looks similar") << "notcorp.example" << corp << false;
        QTest::newRow("star") << "nas.lan" << corp << true;
        QTest::newRow("name") << "printer" << corp << true;
        QTest::newRow("in the subnet") << "10.200.1.1" << corp << true;
        QTest::newRow("not in the subnet") << "11.0.0.1" << corp << false;
        QTest::newRow("one address") << "192.168.1.7" << corp << true;
        QTest::newRow("its neighbour") << "192.168.1.8" << corp << false;
        QTest::newRow("all") << "example.com" << QStringList{"*"} << true;
        QTest::newRow("empty entries") << "example.com" << QStringList{"", " "} << false;
    }
    void exceptions() {
        QFETCH(QString, host);
        QFETCH(QStringList, direct);
        QFETCH(bool, without);
        QCOMPARE(goes_direct(host, direct), without);
    }

    void exceptions_of_windows() {
        QCOMPARE(
            direct_from_windows(QStringLiteral("localhost;10.*;192.168.*;172.16.5.*;*.Corp.example;"
                                               "http://intra;*mail*;<local>; ;300.*")),
            (QStringList{QStringLiteral("localhost"), QStringLiteral("10.0.0.0/8"), QStringLiteral("192.168.0.0/16"),
                         QStringLiteral("172.16.5.0/24"), QStringLiteral(".corp.example"), QStringLiteral("intra")}));
        QVERIFY(goes_direct(QStringLiteral("192.168.7.7"), direct_from_windows(QStringLiteral("192.168.*"))));
        QVERIFY(direct_from_windows({}).isEmpty());
    }

    // ── A proxy the user names ──

    void qt_goes_through_it() {
        Server proxy(kDenied);
        Server here(kFine);
        ProxyConfig config;
        config.apply(through(proxy));
        fetch(QStringLiteral("http://proxy-test.invalid/a"));
        fetch(QStringLiteral("https://proxy-test.invalid/b"));
        QWebSocket socket;
        socket.open(QUrl(QStringLiteral("wss://proxy-test.invalid/c")));
        QTRY_COMPARE(proxy.asked.size(), 3);
        QCOMPARE(proxy.asked, (QStringList{QStringLiteral("GET http://proxy-test.invalid/a HTTP/1.1"),
                                           QStringLiteral("CONNECT proxy-test.invalid:443 HTTP/1.1"),
                                           QStringLiteral("CONNECT proxy-test.invalid:443 HTTP/1.1")}));
        // Not for this computer.
        QCOMPARE(fetch(QStringLiteral("http://127.0.0.1:%1/x").arg(here.serverPort())), QNetworkReply::NoError);
        QCOMPARE(here.asked.size(), 1);
        QCOMPARE(proxy.asked.size(), 3);
        // A server of ours can still listen, and the web views are told the same.
        QTcpServer open;
        QVERIFY2(open.listen(QHostAddress::Any), qPrintable(open.errorString()));
        QCOMPARE(QNetworkProxy::applicationProxy().port(), proxy.serverPort());

        // Another choice counts from the next request on.
        ProxySettings none;
        none.mode = Mode::None;
        config.apply(none);
        fetch(QStringLiteral("https://proxy-test.invalid/d"));
        QCOMPARE(proxy.asked.size(), 3);
        QCOMPARE(QNetworkProxy::applicationProxy().type(), QNetworkProxy::NoProxy);
    }

    void the_name_and_the_password_reach_it() {
        Server proxy("HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"x\"\r\n"
                     "Content-Length: 0\r\nConnection: close\r\n\r\n");
        ProxySettings s = through(proxy);
        s.user = QStringLiteral("us@er");
        s.password = QStringLiteral("p:w/%");
        QNetworkAccessManager manager; // as the TEST button does it
        manager.setProxyFactory(proxy_factory(s).release());
        std::unique_ptr<QNetworkReply> reply(
            manager.get(QNetworkRequest(QUrl(QStringLiteral("http://proxy-test.invalid/")))));
        QSignalSpy done(reply.get(), &QNetworkReply::finished);
        QVERIFY(done.wait(8000));
        QCOMPARE(reply->error(), QNetworkReply::ProxyAuthenticationRequiredError);
        QCOMPARE(proxy.credentials, "Basic " + QByteArray("us@er:p:w/%").toBase64());
        QCOMPARE(proxy_for(QStringLiteral("https://example.com")).type(),
                 QNetworkProxy::NoProxy); // nothing else changed
    }

    void programs_are_told() {
        ProxyConfig config;
        QSignalSpy changed(&config, &ProxyConfig::environment_changed);
        ProxySettings s;
        s.mode = Mode::Manual;
        s.host = QStringLiteral("proxy.corp");
        s.port = 8080;
        s.user = QStringLiteral("us@er");
        s.password = QStringLiteral("p:w/%");
        s.direct = QStringList{QStringLiteral("*.corp"), QStringLiteral(" 10.0.0.0/8 "), QString()};
        config.apply(s);
        QCOMPARE(qgetenv("HTTPS_PROXY"), QByteArray("http://us%40er:p:w%2F%25@proxy.corp:8080"));
        QCOMPARE(qgetenv("HTTP_PROXY"), qgetenv("HTTPS_PROXY"));
        QCOMPARE(qgetenv("NO_PROXY"), QByteArray("localhost,127.0.0.1,::1,.corp,10.0.0.0/8"));
        QCOMPARE(changed.size(), 1);
        config.apply(s); // the same again
        QCOMPARE(changed.size(), 1);
        QVERIFY(config.known());

        s.mode = Mode::None;
        config.apply(s);
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty() && qgetenv("HTTP_PROXY").isEmpty());
        QCOMPARE(qgetenv("NO_PROXY"), QByteArray("*"));
        QCOMPARE(changed.size(), 2);
    }

    // ── As the computer does ──

    void what_the_system_uses_is_handed_on() {
        ProxyConfig config;
        QList<QNetworkProxy> answer{QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("office.example"), 3128)};
        config.set_system_query([&answer]() {
            QThread::msleep(50);
            return answer;
        });
        bool told = false;
        config.apply({});
        QVERIFY(!config.known());
        config.when_known(this, [&told]() { told = true; });
        QVERIFY(!told);
        QTRY_VERIFY(told);
        QCOMPARE(config.system_proxy(), QStringLiteral("office.example:3128"));
        QCOMPARE(qgetenv("HTTPS_PROXY"), QByteArray("http://office.example:3128"));
        QVERIFY(qgetenv("NO_PROXY").startsWith("localhost,127.0.0.1,::1"));
        told = false;
        config.when_known(this, [&told]() { told = true; });
        QVERIFY(told); // at once

        // At home there is none.
        answer = {QNetworkProxy(QNetworkProxy::NoProxy)};
        config.look_again();
        QTRY_VERIFY(config.known());
        QVERIFY(config.system_proxy().isEmpty());
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty() && qgetenv("NO_PROXY").isEmpty());

        // An answer that comes after the user has decided otherwise does not count.
        answer = {QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("office.example"), 3128)};
        config.look_again();
        ProxySettings none;
        none.mode = Mode::None;
        config.apply(none);
        QTest::qWait(150);
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty());
        QVERIFY(config.system_proxy().isEmpty());
        config.look_again(); // nobody asks the system then
        QVERIFY(config.known());
    }

    void socks_is_for_those_who_can() {
        ProxyConfig config;
        config.set_system_query([]() {
            return QList<QNetworkProxy>{QNetworkProxy(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), 1080)};
        });
        config.apply({});
        QTRY_VERIFY(config.known());
        QCOMPARE(config.system_proxy(), QStringLiteral("127.0.0.1:1080"));
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty()); // the scripts would fail
    }

    void the_environment_of_the_user_comes_first() {
        qputenv("HTTPS_PROXY", "http://bob:secret@env.example:3128");
        qputenv("NO_PROXY", ".corp,10.0.0.0/8");
        ProxyConfig config;
        std::atomic<bool> asked{false};
        config.set_system_query([&asked]() {
            asked = true;
            return QList<QNetworkProxy>();
        });
        config.apply({});
        QVERIFY(config.known());
        QCOMPARE(config.system_proxy(), QStringLiteral("env.example:3128"));
        const QNetworkProxy p = proxy_for(QStringLiteral("https://example.com/"));
        QCOMPARE(p.hostName(), QStringLiteral("env.example"));
        QCOMPARE(p.user() + QLatin1Char(':') + p.password(), QStringLiteral("bob:secret"));
        QCOMPARE(proxy_for(QStringLiteral("https://wiki.corp/")).type(), QNetworkProxy::NoProxy);

        // Another choice, and back again.
        ProxySettings none;
        none.mode = Mode::None;
        config.apply(none);
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty());
        config.apply({});
        QCOMPARE(qgetenv("HTTPS_PROXY"), QByteArray("http://bob:secret@env.example:3128"));
        QCOMPARE(qgetenv("NO_PROXY"), QByteArray(".corp,10.0.0.0/8"));
        QVERIFY(qgetenv("FINCEPT_PROXY_SET").isEmpty());
        QVERIFY(!asked);

        // The variables a terminal has set are not the user's when it starts its successor.
        ProxySettings manual;
        manual.mode = Mode::Manual;
        manual.host = QStringLiteral("old.example");
        manual.port = 1;
        config.apply(manual);
        ProxyConfig successor;
        successor.set_system_query([]() { return QList<QNetworkProxy>{}; });
        successor.apply({});
        QTRY_VERIFY(successor.known());
        QVERIFY(successor.system_proxy().isEmpty());
        QVERIFY(qgetenv("HTTPS_PROXY").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstProxyConfig)
#include "tst_proxy_config.moc"
