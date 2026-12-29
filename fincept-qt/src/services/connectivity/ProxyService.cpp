#include "services/connectivity/ProxyService.h"

#include "core/logging/Logger.h"
#include "core/net/NetworkWatch.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QUrl>

namespace fincept::services {

using net::ProxySettings;
using PxsMode = ProxySettings::Mode;

namespace {

constexpr const char* pxs_kTag = "Network";
constexpr int pxs_kTestMs = 15'000;

QString pxs_key(const char* name) {
    return QStringLiteral("network/proxy_") + QLatin1String(name);
}

QString pxs_mode_text(PxsMode mode) {
    switch (mode) {
        case PxsMode::None:
            return QStringLiteral("none");
        case PxsMode::Manual:
            return QStringLiteral("manual");
        case PxsMode::System:
            break;
    }
    return QStringLiteral("system");
}

} // namespace

ProxyService& ProxyService::instance() {
    static ProxyService service;
    return service;
}

void ProxyService::start() {
    if (std::exchange(started_, true))
        return;
    auto& repo = SettingsRepository::instance();
    const auto read = [&repo](const char* name) {
        const auto r = repo.get(pxs_key(name));
        if (r.is_err())
            LOG_ERROR(pxs_kTag, logf(QStringLiteral("Proxy setting unreadable, using the system's"),
                                     {{"setting", pxs_key(name)}, {"error", QString::fromStdString(r.error())}}));
        return r.is_ok() ? r.value() : QString();
    };
    ProxySettings s;
    const QString mode = read("mode");
    if (mode == QLatin1String("none"))
        s.mode = PxsMode::None;
    s.set_address(read("address"));
    s.user = read("user");
    s.direct = read("direct").split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (mode == QLatin1String("manual") && !s.host.isEmpty())
        s.mode = PxsMode::Manual;
    if (!s.user.isEmpty()) {
        const SecretRead password = SecureStorage::instance().read(pxs_key("password"));
        if (password.found())
            s.password = password.value;
        else
            password_lost_ = password.failed();
    }
    net::ProxyConfig::instance().apply(s);
    // Another network can have another proxy.
    connect(&net::NetworkWatch::instance(), &net::NetworkWatch::back, this,
            []() { net::ProxyConfig::instance().look_again(); });
}

Result<void> ProxyService::save(const ProxySettings& s) {
    auto& repo = SettingsRepository::instance();
    auto& secrets = SecureStorage::instance();
    // The password first: without it the rest would lead into a proxy that lets nobody through.
    if (s.password.isEmpty()) {
        if (const auto r = secrets.remove(pxs_key("password")); r.is_err() && password_lost_)
            LOG_WARN(pxs_kTag, "The proxy password that cannot be read could not be removed");
    } else if (const auto r = secrets.store(pxs_key("password"), s.password); r.is_err()) {
        return r;
    }
    const std::pair<const char*, QString> values[] = {{"address", s.address()},
                                                      {"user", s.user},
                                                      {"direct", s.direct.join(QLatin1Char(','))},
                                                      {"mode", pxs_mode_text(s.mode)}};
    for (const auto& [name, value] : values) {
        if (const auto r = repo.set(pxs_key(name), value, QStringLiteral("network")); r.is_err())
            return r;
    }
    password_lost_ = false;
    net::ProxyConfig::instance().apply(s);
    // What waits for a connection tries it the new way at once.
    net::NetworkWatch::instance().route_changed();
    return Result<void>::ok();
}

void ProxyService::test(const ProxySettings& settings, QObject* context,
                        std::function<void(bool works, const QString& text)> done) {
    auto* manager = new QNetworkAccessManager(this);
    manager->setProxyFactory(net::proxy_factory(settings).release());
    const QUrl url(QStringLiteral("https://query1.finance.yahoo.com/"));
    QNetworkRequest request(url);
    request.setTransferTimeout(pxs_kTestMs);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    QElapsedTimer clock;
    clock.start();
    QNetworkReply* reply = manager->head(request);
    const bool manual = settings.mode == PxsMode::Manual;
    connect(reply, &QNetworkReply::finished, this,
            [reply, manager, clock, manual, address = settings.address(), context = QPointer<QObject>(context),
             done = std::move(done)]() {
                manager->deleteLater(); // and the reply with it
                if (!context)
                    return;
                using E = QNetworkReply::NetworkError;
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                QString text;
                bool works = false;
                switch (reply->error()) {
                    case E::ProxyAuthenticationRequiredError:
                        text = manual
                                   ? tr("The proxy refused the user name or the password.")
                                   : tr("The proxy of this computer wants a user name and a password. Name the proxy "
                                        "here and enter them.");
                        break;
                    case E::ProxyNotFoundError:
                        text = manual
                                   ? tr("There is no computer called %1.").arg(address.section(QLatin1Char(':'), 0, -2))
                                   : tr("The proxy of this computer was not found.");
                        break;
                    case E::ProxyConnectionRefusedError:
                    case E::ProxyConnectionClosedError:
                    case E::ProxyTimeoutError:
                        text = tr("The proxy does not answer. Check its address and port.");
                        break;
                    default:
                        // Any answer of the server will do: this is about the way there.
                        works = status > 0 && status != 407;
                        text = works ? tr("It works: Yahoo Finance answered after %1 ms.").arg(clock.elapsed())
                                     : tr("No connection to Yahoo Finance: %1").arg(reply->errorString());
                        break;
                }
                done(works, text);
            });
}

} // namespace fincept::services
