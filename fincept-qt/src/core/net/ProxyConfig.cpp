#include "core/net/ProxyConfig.h"

#include "core/logging/Logger.h"

#include <QFutureWatcher>
#include <QHostAddress>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#ifdef Q_OS_WIN
#    include <QSettings>
#endif

namespace fincept::net {

namespace {

constexpr const char* pxc_kTag = "Network";
/// Set beside the variables that are ours, not the user's: an update starts the new version from this one.
constexpr const char* pxc_kOurs = "FINCEPT_PROXY_SET";
/// Always reached directly: local model servers, the terminal's own MCP server.
constexpr const char* pxc_kThisComputer = "localhost,127.0.0.1,::1";

QList<QByteArray> pxc_names() {
    QList<QByteArray> out{"HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY"};
#ifndef Q_OS_WIN
    // Two variables each here; some programs read only the one, some only the other.
    out << "https_proxy" << "http_proxy" << "all_proxy" << "no_proxy";
#endif
    return out;
}

/// For Qt: the proxy, except where it does not apply.
class NamedProxy : public QNetworkProxyFactory {
  public:
    NamedProxy(const QNetworkProxy& proxy, QStringList direct) : proxy_(proxy), direct_(std::move(direct)) {}
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override {
        const auto type = query.queryType();
        // It passes connections on that go out, nothing else: a server of ours listens without it.
        const bool out = type == QNetworkProxyQuery::UrlRequest || type == QNetworkProxyQuery::TcpSocket;
        if (!out || goes_direct(query.peerHostName(), direct_))
            return {QNetworkProxy(QNetworkProxy::NoProxy)};
        return {proxy_};
    }

  private:
    QNetworkProxy proxy_;
    QStringList direct_;
};

class SystemProxy : public QNetworkProxyFactory {
  public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override {
        return goes_direct(query.peerHostName(), {}) ? QList<QNetworkProxy>{QNetworkProxy(QNetworkProxy::NoProxy)}
                                                     : systemProxyForQuery(query);
    }
};

std::unique_ptr<QNetworkProxyFactory> pxc_direct() {
    return std::make_unique<NamedProxy>(QNetworkProxy(QNetworkProxy::NoProxy), QStringList());
}

QString pxc_url(const QString& host, quint16 port, const QString& user = {}, const QString& password = {}) {
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(host);
    url.setPort(port);
    if (!user.isEmpty()) {
        url.setUserName(user, QUrl::DecodedMode);
        url.setPassword(password, QUrl::DecodedMode);
    }
    return url.toString(QUrl::FullyEncoded);
}

/// The variables that lead programs through `url`.
QHash<QByteArray, QByteArray> pxc_through(const QString& url, const QStringList& direct) {
    QStringList without{QString::fromLatin1(pxc_kThisComputer)};
    for (QString entry : direct) {
        entry = entry.trimmed();
        if (entry.startsWith(QLatin1String("*.")))
            entry.remove(0, 1);
        if (!entry.isEmpty())
            without << entry;
    }
    QHash<QByteArray, QByteArray> out;
    for (const QByteArray& name : pxc_names()) {
        const QByteArray upper = name.toUpper();
        if (upper == "NO_PROXY")
            out.insert(name, without.join(QLatin1Char(',')).toUtf8());
        else if (upper != "ALL_PROXY")
            out.insert(name, url.toUtf8());
    }
    return out;
}

/// The proxy the terminal was started with, if any, for Qt: it reads some of these variables, on Linux only.
std::unique_ptr<QNetworkProxyFactory> pxc_from(const QHash<QByteArray, QByteArray>& environment, QString* address) {
    const auto value = [&environment](const char* upper) {
        const QByteArray v = environment.value(upper);
        return QString::fromUtf8(v.isEmpty() ? environment.value(QByteArray(upper).toLower()) : v).trimmed();
    };
    for (const char* name : {"HTTPS_PROXY", "ALL_PROXY", "HTTP_PROXY"}) {
        const QString text = value(name);
        const QUrl url(text.contains(QLatin1String("://")) ? text : QStringLiteral("http://") + text);
        if (text.isEmpty() || url.host().isEmpty())
            continue;
        const bool socks = url.scheme().startsWith(QLatin1String("socks"));
        QNetworkProxy proxy(socks ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy, url.host(),
                            static_cast<quint16>(url.port(socks ? 1080 : 8080)), url.userName(QUrl::FullyDecoded),
                            url.password(QUrl::FullyDecoded));
        *address = QStringLiteral("%1:%2").arg(proxy.hostName()).arg(proxy.port());
        return std::make_unique<NamedProxy>(proxy, value("NO_PROXY").split(QLatin1Char(','), Qt::SkipEmptyParts));
    }
    return nullptr;
}

QStringList pxc_system_exceptions() {
#ifdef Q_OS_WIN
    const QSettings internet(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings"),
        QSettings::NativeFormat);
    return direct_from_windows(internet.value(QStringLiteral("ProxyOverride")).toString());
#else
    return {QStringLiteral(".local")};
#endif
}

} // namespace

QString ProxySettings::set_address(const QString& text) {
    const QString typed = text.trimmed();
    if (typed.isEmpty())
        return tr("Enter the address of the proxy, for example proxy.example.com:8080.");
    if (typed.startsWith(QLatin1String("socks"), Qt::CaseInsensitive))
        return tr("SOCKS proxies cannot be used here: several data scripts do not support them. Most programs that "
                  "offer one have an HTTP port as well.");
    if (typed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
        return tr("Leave out https://. The terminal talks to the proxy without encryption; what it sends through it to "
                  "secure addresses stays encrypted all the way.");
    const QUrl url(typed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ? typed
                                                                                   : QStringLiteral("http://") + typed);
    if (!url.isValid() || url.host().isEmpty())
        return tr("This is not an address. Example: proxy.example.com:8080");
    if (url.port() <= 0)
        return tr("Add the port, for example %1:8080.").arg(url.host());
    host = url.host();
    port = static_cast<quint16>(url.port());
    if (!url.userName().isEmpty()) {
        user = url.userName(QUrl::FullyDecoded);
        password = url.password(QUrl::FullyDecoded);
    }
    return {};
}

QString ProxySettings::address() const {
    if (host.isEmpty() || port == 0)
        return {};
    return (host.contains(QLatin1Char(':')) ? QStringLiteral("[%1]:%2") : QStringLiteral("%1:%2")).arg(host).arg(port);
}

bool goes_direct(const QString& host, const QStringList& direct) {
    const QString name = host.toLower();
    const QHostAddress address(name);
    if (name == QLatin1String("localhost") || name.endsWith(QLatin1String(".localhost")) || address.isLoopback())
        return true;
    for (QString entry : direct) {
        entry = entry.trimmed().toLower();
        if (entry == QLatin1String("*"))
            return true;
        if (!address.isNull()) {
            const auto subnet = QHostAddress::parseSubnet(entry);
            if (subnet.second >= 0 && address.isInSubnet(subnet))
                return true;
            continue;
        }
        if (entry.startsWith(QLatin1Char('*')))
            entry.remove(0, 1);
        if (entry.startsWith(QLatin1Char('.')))
            entry.remove(0, 1);
        if (!entry.isEmpty() && (name == entry || name.endsWith(QLatin1Char('.') + entry)))
            return true;
    }
    return false;
}

QStringList direct_from_windows(const QString& list) {
    QStringList out;
    for (QString entry : list.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        entry = entry.trimmed().toLower();
        if (const qsizetype scheme = entry.indexOf(QLatin1String("://")); scheme >= 0)
            entry.remove(0, scheme + 3);
        if (entry.startsWith(QLatin1String("*.")))
            entry.remove(0, 1);
        if (entry.endsWith(QLatin1String(".*"))) { // 10.*, 192.168.*, 192.168.178.*, 10.*.*.*
            while (entry.endsWith(QLatin1String(".*")))
                entry.chop(2);
            QStringList parts = entry.split(QLatin1Char('.'));
            const qsizetype bits = 8 * parts.size();
            while (parts.size() < 4)
                parts << QStringLiteral("0");
            entry = parts.join(QLatin1Char('.')) + QLatin1Char('/') + QString::number(bits);
            if (QHostAddress::parseSubnet(entry).second < 0)
                continue;
        }
        if (!entry.isEmpty() && !entry.contains(QLatin1Char('*')) && !entry.contains(QLatin1Char('<')))
            out << entry;
    }
    return out;
}

std::unique_ptr<QNetworkProxyFactory> proxy_factory(const ProxySettings& s) {
    switch (s.mode) {
        case ProxySettings::Mode::Manual:
            return std::make_unique<NamedProxy>(
                QNetworkProxy(QNetworkProxy::HttpProxy, s.host, s.port, s.user, s.password), s.direct);
        case ProxySettings::Mode::None:
            break;
        case ProxySettings::Mode::System:
            return std::make_unique<SystemProxy>();
    }
    return pxc_direct();
}

ProxyConfig& ProxyConfig::instance() {
    static ProxyConfig config;
    return config;
}

ProxyConfig::ProxyConfig(QObject* parent) : QObject(parent) {
    if (!qEnvironmentVariableIsEmpty(pxc_kOurs))
        return; // from the terminal that started this one, not from the user
    for (const QByteArray& name : pxc_names()) {
        if (const QByteArray value = qgetenv(name.constData()); !value.isEmpty())
            inherited_.insert(name, value);
    }
}

void ProxyConfig::apply(const ProxySettings& settings) {
    settings_ = settings;
    system_.clear();
    ++question_;
    switch (settings.mode) {
        case ProxySettings::Mode::Manual:
            QNetworkProxyFactory::setApplicationProxyFactory(proxy_factory(settings).release());
            set_environment(
                pxc_through(pxc_url(settings.host, settings.port, settings.user, settings.password), settings.direct));
            LOG_INFO(pxc_kTag, logf(QStringLiteral("Proxy set"), {{"mode", "manual"}, {"proxy", settings.address()}}));
            break;
        case ProxySettings::Mode::None: {
            QNetworkProxyFactory::setApplicationProxyFactory(pxc_direct().release());
            QHash<QByteArray, QByteArray> values;
            values.insert("NO_PROXY", "*"); // programs that look at the system's settings would find a proxy there
#ifndef Q_OS_WIN
            values.insert("no_proxy", "*");
#endif
            set_environment(values);
            LOG_INFO(pxc_kTag, logf(QStringLiteral("Proxy set"), {{"mode", "none"}}));
            break;
        }
        case ProxySettings::Mode::System: {
            set_environment(inherited_);
            auto given = pxc_from(inherited_, &system_);
            environment_decides_ = given != nullptr;
            if (!given) {
                QNetworkProxyFactory::setUseSystemConfiguration(true);
                ask_system();
                return;
            }
            QNetworkProxyFactory::setApplicationProxyFactory(given.release());
            LOG_INFO(pxc_kTag, logf(QStringLiteral("Proxy set"), {{"mode", "environment"}, {"proxy", system_}}));
            break;
        }
    }
    settled();
}

void ProxyConfig::look_again() {
    if (settings_.mode == ProxySettings::Mode::System && known_ && !environment_decides_)
        ask_system();
}

void ProxyConfig::ask_system() {
    const int question = ++question_;
    known_ = false;
    // The answer can take seconds: the system may look for a configuration script in the network.
    auto query = query_ ? query_ : []() {
        return QNetworkProxyFactory::systemProxyForQuery(
            QNetworkProxyQuery(QUrl(QStringLiteral("https://query1.finance.yahoo.com/"))));
    };
    auto* answer = new QFutureWatcher<QList<QNetworkProxy>>(this);
    connect(answer, &QFutureWatcherBase::finished, this, [this, answer, question]() {
        answer->deleteLater();
        if (question != question_)
            return;
        QNetworkProxy found(QNetworkProxy::NoProxy);
        for (const QNetworkProxy& p : answer->result()) {
            if (p.type() != QNetworkProxy::NoProxy && !p.hostName().isEmpty()) {
                found = p;
                break;
            }
        }
        const QString before = std::exchange(
            system_,
            found.hostName().isEmpty() ? QString() : QStringLiteral("%1:%2").arg(found.hostName()).arg(found.port()));
        const bool http = found.type() == QNetworkProxy::HttpProxy || found.type() == QNetworkProxy::HttpCachingProxy;
        const QStringList exceptions =
            pxc_system_exceptions() + QString::fromUtf8(inherited_.value("NO_PROXY")).split(QLatin1Char(','));
        set_environment(http ? pxc_through(pxc_url(found.hostName(), found.port()), exceptions) : inherited_);
        if (before != system_)
            LOG_INFO(pxc_kTag, logf(QStringLiteral("The proxy of this computer"),
                                    {{"proxy", system_.isEmpty() ? QStringLiteral("none") : system_},
                                     {"programs_use_it", http}}));
        settled();
    });
    answer->setFuture(QtConcurrent::run(query));
    QTimer::singleShot(kWaitMs, this, [this, question]() {
        if (question != question_ || known_)
            return;
        LOG_WARN(pxc_kTag, "The system has not said yet which proxy it uses, going on without");
        settled();
    });
}

void ProxyConfig::settled() {
    known_ = true;
    const auto waiting = std::exchange(waiting_, {});
    for (const auto& [context, fn] : waiting) {
        if (context)
            fn();
    }
    emit known_changed();
}

void ProxyConfig::when_known(QObject* context, std::function<void()> fn) {
    if (known_)
        fn();
    else
        waiting_.emplace_back(context, std::move(fn));
}

void ProxyConfig::set_environment(const QHash<QByteArray, QByteArray>& values) {
    bool changed = false;
    for (const QByteArray& name : pxc_names()) {
        const QByteArray value = values.value(name);
        if (qgetenv(name.constData()) == value)
            continue;
        changed = true;
        if (value.isEmpty())
            qunsetenv(name.constData());
        else
            qputenv(name.constData(), value);
    }
    if (values == inherited_)
        qunsetenv(pxc_kOurs);
    else
        qputenv(pxc_kOurs, "1");
    if (changed)
        emit environment_changed();
}

} // namespace fincept::net
