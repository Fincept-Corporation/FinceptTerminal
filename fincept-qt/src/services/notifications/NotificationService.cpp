#include "services/notifications/NotificationService.h"

#include "core/logging/Logger.h"
#include "services/notifications/NotificationOutbox.h"
#include "storage/repositories/SettingsRepository.h"

// Provider includes
#include "services/notifications/providers/DiscordProvider.h"
#include "services/notifications/providers/EmailProvider.h"
#include "services/notifications/providers/GotifyProvider.h"
#include "services/notifications/providers/MattermostProvider.h"
#include "services/notifications/providers/NtfyProvider.h"
#include "services/notifications/providers/OpsgenieProvider.h"
#include "services/notifications/providers/PagerDutyProvider.h"
#include "services/notifications/providers/PushbulletProvider.h"
#include "services/notifications/providers/PushoverProvider.h"
#include "services/notifications/providers/SMSProvider.h"
#include "services/notifications/providers/SlackProvider.h"
#include "services/notifications/providers/TeamsProvider.h"
#include "services/notifications/providers/TelegramProvider.h"
#include "services/notifications/providers/WebhookProvider.h"
#include "services/notifications/providers/WhatsAppProvider.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>
#include <QUuid>

namespace fincept::notifications {

namespace {

/// Where the history is stored. Not under "notifications.": those settings are synced to
/// the user's cloud account, and order and alert texts stay on this computer.
constexpr const char* kNotifHistoryKey = "notification_history";

NotificationRequest notif_with_dedup_key(NotificationRequest req) {
    if (req.dedup_key.isEmpty())
        req.dedup_key = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return req;
}

} // namespace

// ── Singleton ─────────────────────────────────────────────────────────────────

NotificationService& NotificationService::instance() {
    static NotificationService inst;
    return inst;
}

NotificationService::NotificationService() {
    register_providers();
    outbox_ = std::make_unique<NotificationOutbox>(NotificationOutbox::Environment{
        [this](const QString& id) { return provider(id); },
        [] { return SettingsRepository::instance().get(QLatin1String(kNotifHistoryKey)); },
        [](const QString& json) {
            return SettingsRepository::instance().set(QLatin1String(kNotifHistoryKey), json,
                                                      QLatin1String(kNotifHistoryKey));
        }});
    connect(outbox_.get(), &NotificationOutbox::delivery_changed, this, &NotificationService::delivery_changed);
    // The database is still open while aboutToQuit runs.
    if (auto* app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, [this]() { outbox_->close(); });
}

NotificationService::~NotificationService() = default;

void NotificationService::start() {
    outbox_->resume();
}

void NotificationService::register_providers() {
    providers_.clear();
    providers_.emplace_back(std::make_unique<TelegramProvider>());
    providers_.emplace_back(std::make_unique<DiscordProvider>());
    providers_.emplace_back(std::make_unique<SlackProvider>());
    providers_.emplace_back(std::make_unique<EmailProvider>());
    providers_.emplace_back(std::make_unique<WhatsAppProvider>());
    providers_.emplace_back(std::make_unique<PushoverProvider>());
    providers_.emplace_back(std::make_unique<NtfyProvider>());
    providers_.emplace_back(std::make_unique<PushbulletProvider>());
    providers_.emplace_back(std::make_unique<GotifyProvider>());
    providers_.emplace_back(std::make_unique<MattermostProvider>());
    providers_.emplace_back(std::make_unique<TeamsProvider>());
    providers_.emplace_back(std::make_unique<WebhookProvider>());
    providers_.emplace_back(std::make_unique<PagerDutyProvider>());
    providers_.emplace_back(std::make_unique<OpsgenieProvider>());
    providers_.emplace_back(std::make_unique<SMSProvider>());

    for (auto& p : providers_)
        p->load_config();

    LOG_DEBUG("NotificationService", "Registered 15 notification providers");
}

// ── Send ──────────────────────────────────────────────────────────────────────

void NotificationService::send(const NotificationRequest& req) {
    // The history (SQLite) and every provider's HttpClient call (a QNetworkAccessManager
    // owned by the main thread) belong to this object's thread. Callers such as
    // workflow nodes and background services can be on a worker — hop over rather
    // than touch them from there.
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this, req]() { send(req); }, Qt::QueuedConnection);
        return;
    }

    // Read per-trigger filter from settings
    auto& repo = SettingsRepository::instance();
    auto get_bool = [&](const QString& key, bool def) -> bool {
        auto r = repo.get(key);
        // A trigger the user never saved reads as empty: use the default (the
        // Settings UI shows it ON), not "off" — otherwise price-alert and order-fill
        // notifications stay silent until the Notifications page is saved once.
        return r.is_ok() && !r.value().isEmpty() ? (r.value() == "1") : def;
    };

    // Check trigger-level filter (in-app always on unless globally disabled)
    const bool inapp_on = get_bool("notifications.inapp", true);
    const bool price_on = get_bool("notifications.price_alerts", true);
    const bool orders_on = get_bool("notifications.order_fills", true);
    const bool news_on = get_bool("notifications.news_alerts", false);
    const bool news_rules_on = get_bool("notifications.news_monitors", true);

    bool trigger_allowed = true;
    switch (req.trigger) {
        case NotifTrigger::PriceAlert:
            trigger_allowed = price_on;
            break;
        case NotifTrigger::OrderFill:
            trigger_allowed = orders_on;
            break;
        case NotifTrigger::NewsAlert:
            trigger_allowed = news_on;
            break;
        case NotifTrigger::NewsRule:
            trigger_allowed = news_rules_on;
            break;
        case NotifTrigger::Manual:
        case NotifTrigger::WorkflowNode:
            trigger_allowed = true;
            break;
    }

    if (!trigger_allowed) {
        LOG_DEBUG("NotificationService",
                  QString("Trigger suppressed by filter: %1").arg(req.title).toStdString().c_str());
        return;
    }

    // Every channel the user switched on, configured or not: one that lacks its credentials
    // leaves a failed delivery with that reason in the history instead of nothing at all.
    QVector<INotificationProvider*> channels;
    for (const auto& p : providers_) {
        if (p->is_enabled())
            channels.append(p.get());
    }

    // Always recorded; with in-app notifications off it does not count as unread.
    const NotificationRecord record = outbox_->add(notif_with_dedup_key(req), channels, /*read=*/!inapp_on);
    if (inapp_on) {
        emit notification_received(record);
        emit unread_count_changed(outbox_->unread_count());
    }
}

void NotificationService::send_to(const QString& provider_id, const NotificationRequest& req,
                                  std::function<void(bool, QString)> cb) {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(
            this, [this, provider_id, req, cb = std::move(cb)]() mutable { send_to(provider_id, req, std::move(cb)); },
            Qt::QueuedConnection);
        return;
    }
    auto* p = provider(provider_id);
    if (!p) {
        cb(false, QString("Provider '%1' not found").arg(provider_id));
        return;
    }
    p->send(notif_with_dedup_key(req),
            [cb = std::move(cb)](const DeliveryOutcome& outcome) { cb(outcome.delivered, outcome.reason); });
}

// ── History ───────────────────────────────────────────────────────────────────

const QVector<NotificationRecord>& NotificationService::history() const {
    return outbox_->history();
}

int NotificationService::unread_count() const {
    return outbox_->unread_count();
}

void NotificationService::mark_read(int id) {
    if (outbox_->mark_read(id))
        emit unread_count_changed(outbox_->unread_count());
}

void NotificationService::mark_all_read() {
    outbox_->mark_all_read();
    emit unread_count_changed(0);
}

void NotificationService::clear_history() {
    if (!outbox_->clear())
        return;
    emit history_cleared();
    emit unread_count_changed(outbox_->unread_count());
}

// ── Provider access ───────────────────────────────────────────────────────────

QVector<INotificationProvider*> NotificationService::providers() const {
    QVector<INotificationProvider*> out;
    out.reserve(static_cast<int>(providers_.size()));
    for (const auto& p : providers_)
        out.append(p.get());
    return out;
}

INotificationProvider* NotificationService::provider(const QString& id) const {
    for (const auto& p : providers_) {
        if (p->provider_id() == id)
            return p.get();
    }
    return nullptr;
}

void NotificationService::reload_all_configs() {
    for (auto& p : providers_)
        p->load_config();
    LOG_INFO("NotificationService", "All provider configs reloaded");
}

} // namespace fincept::notifications
