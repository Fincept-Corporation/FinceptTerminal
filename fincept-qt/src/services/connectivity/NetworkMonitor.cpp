#include "services/connectivity/NetworkMonitor.h"

#include "core/config/AppConfig.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "ui/formatting/DateFormat.h"

#include <QDateTime>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkInformation>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <algorithm>

namespace fincept::services {

using NetmonReach = net::NetworkWatch::Reach;

namespace {

constexpr const char* netmon_kTag = "Network";
constexpr int netmon_kAnswerMs = 5'000;
/// Offline, we ask with every tick (10 s). Where the system doubts a connection that works, now and then.
constexpr int netmon_kDoubtTicks = 12;

NetmonReach netmon_reach(QNetworkInformation::Reachability r) {
    switch (r) {
        case QNetworkInformation::Reachability::Disconnected:
            return NetmonReach::None;
        case QNetworkInformation::Reachability::Local:
        case QNetworkInformation::Reachability::Site:
            return NetmonReach::Limited;
        case QNetworkInformation::Reachability::Online:
            return NetmonReach::Full;
        case QNetworkInformation::Reachability::Unknown:
            break;
    }
    return NetmonReach::Unknown;
}

/// Encrypted addresses only: the sign-in page of a hotel network would answer for any other.
QList<QUrl> netmon_servers() {
    QList<QUrl> out{QUrl(QStringLiteral("https://query1.finance.yahoo.com/"))};
    const QUrl api(AppConfig::instance().api_base_url());
    if (api.scheme() == QLatin1String("https") && !QHostAddress(api.host()).isLoopback())
        out.prepend(QUrl(QStringLiteral("https://%1/").arg(api.authority())));
    return out;
}

} // namespace

NetworkMonitor& NetworkMonitor::instance() {
    static NetworkMonitor monitor;
    return monitor;
}

NetworkMonitor::NetworkMonitor() {
    ticks_.setInterval(net::NetworkWatch::kTickMs);
    connect(&ticks_, &QTimer::timeout, this, &NetworkMonitor::on_tick);
}

QString NetworkMonitor::offline_text() {
    const qint64 since = net::NetworkWatch::instance().offline_since_ms();
    if (since <= 0)
        return {};
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(since);
    return tr("No internet connection since %1")
        .arg(at.date() == QDate::currentDate() ? ui::formatting::time(at)
                                               : ui::formatting::date_time(at, ui::formatting::DateStyle::Short));
}

void NetworkMonitor::start() {
    if (std::exchange(started_, true))
        return;
    auto& watch = net::NetworkWatch::instance();
    connect(&watch, &net::NetworkWatch::check_needed, this, &NetworkMonitor::ask_around);
    connect(&watch, &net::NetworkWatch::offline_changed, this, [](bool offline) {
        if (!offline)
            return; // back() follows
        LOG_WARN(netmon_kTag, "No internet connection");
        datahub::DataHub::instance().set_offline(offline_text());
    });
    connect(&watch, &net::NetworkWatch::back, this, [](bool after_sleep) {
        LOG_INFO(netmon_kTag,
                 after_sleep ? "The computer slept: checking open connections" : "The internet connection is back");
        if (!after_sleep) // the hub finds out about a sleep by itself
            datahub::DataHub::instance().resume();
    });

    system_reports_ = QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability);
    if (auto* info = system_reports_ ? QNetworkInformation::instance() : nullptr) {
        connect(info, &QNetworkInformation::reachabilityChanged, this, [](QNetworkInformation::Reachability r) {
            LOG_INFO(netmon_kTag, logf("The system reports a change", {{"reachability", static_cast<int>(r)}}));
            net::NetworkWatch::instance().set_reach(netmon_reach(r));
        });
        watch.set_reach(netmon_reach(info->reachability()));
    } else {
        look_at_interfaces();
    }
    watch.tick();
    ticks_.start();
}

void NetworkMonitor::on_tick() {
    auto& watch = net::NetworkWatch::instance();
    watch.tick();
    if (!system_reports_)
        look_at_interfaces();
    if (watch.in_doubt() && (watch.offline() || ++ticks_since_asked_ >= netmon_kDoubtTicks))
        ask_around();
}

void NetworkMonitor::look_at_interfaces() {
    const auto all = QNetworkInterface::allInterfaces();
    const bool any = std::any_of(all.cbegin(), all.cend(), [](const QNetworkInterface& i) {
        const auto flags = i.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack))
            return false;
        const auto addresses = i.addressEntries();
        return std::any_of(addresses.cbegin(), addresses.cend(),
                           [](const QNetworkAddressEntry& a) { return !a.ip().isLinkLocal(); });
    });
    const NetmonReach reach = any ? NetmonReach::Full : NetmonReach::None;
    if (std::exchange(interfaces_, reach) != reach)
        net::NetworkWatch::instance().set_reach(reach);
}

void NetworkMonitor::ask_around() {
    if (waiting_for_ > 0)
        return;
    if (!nam_)
        nam_ = new QNetworkAccessManager(this);
    ticks_since_asked_ = 0;
    answered_ = false;
    const auto servers = netmon_servers();
    waiting_for_ = static_cast<int>(servers.size());
    for (const QUrl& url : servers) {
        QNetworkRequest request(url);
        request.setTransferTimeout(netmon_kAnswerMs);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        QNetworkReply* reply = nam_->head(request);
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            --waiting_for_;
            // "Not found" is an answer too.
            const bool status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() > 0;
            if (status && !std::exchange(answered_, true))
                net::NetworkWatch::instance().set_answered(true);
            else if (waiting_for_ == 0 && !answered_)
                net::NetworkWatch::instance().set_answered(false);
        });
    }
}

} // namespace fincept::services
