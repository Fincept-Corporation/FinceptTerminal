#include "services/prediction/PredictionExchangeRegistry.h"

#include "core/logging/Logger.h"
#include "services/notifications/NotificationService.h"
#include "services/prediction/PredictionExchangeAdapter.h"
#include "storage/repositories/SettingsRepository.h"

#include <QLocale>
#include <QTimer>

namespace fincept::services::prediction {

namespace {

constexpr int kTellAfterStartMs = 10'000; // when the window is up

/// The unanswered order of one exchange, in the settings table.
PredictionExchangeAdapter::OrderMemory per_order_memory(const QString& exchange) {
    const QString key = QStringLiteral("prediction.unanswered_order.") + exchange;
    PredictionExchangeAdapter::OrderMemory memory;
    memory.load = [key]() {
        const auto stored = SettingsRepository::instance().get(key);
        if (stored.is_err())
            LOG_ERROR(
                "PredictionRegistry",
                QString("Unanswered order not readable (%1): %2").arg(key, QString::fromStdString(stored.error())));
        return stored.is_ok() ? stored.value() : QString();
    };
    memory.save = [key](const QString& text) {
        auto& settings = SettingsRepository::instance();
        const auto written =
            text.isEmpty() ? settings.remove(key) : settings.set(key, text, QStringLiteral("prediction"));
        if (written.is_err())
            LOG_ERROR("PredictionRegistry",
                      QString("Unanswered order not kept (%1): %2").arg(key, QString::fromStdString(written.error())));
    };
    return memory;
}

} // namespace

PredictionExchangeRegistry& PredictionExchangeRegistry::instance() {
    static PredictionExchangeRegistry s;
    return s;
}

PredictionExchangeRegistry::PredictionExchangeRegistry() : QObject(nullptr) {}
PredictionExchangeRegistry::~PredictionExchangeRegistry() = default;

void PredictionExchangeRegistry::register_adapter(std::unique_ptr<PredictionExchangeAdapter> adapter) {
    if (!adapter)
        return;
    const QString id = adapter->id();
    for (const auto& e : entries_) {
        if (e.id == id) {
            LOG_WARN("PredictionRegistry", "Adapter already registered: " + id);
            return;
        }
    }
    if (active_id_.isEmpty())
        active_id_ = id;
    adapter->use_memory(per_order_memory(id));
    if (adapter->pending_order()) {
        LOG_WARN("PredictionRegistry", "An order of the last run has no answer: " + id);
        QTimer::singleShot(kTellAfterStartMs, this, [this, id]() { tell_unanswered(id); });
    }
    entries_.push_back({id, std::move(adapter)});
    LOG_DEBUG("PredictionRegistry", "Registered adapter: " + id);
}

void PredictionExchangeRegistry::tell_unanswered(const QString& id) {
    const auto* a = adapter(id);
    if (!a)
        return;
    const auto order = a->pending_order();
    if (!order || !order->from_last_run)
        return; // looked up meanwhile
    notifications::NotificationRequest request;
    request.title = tr("%1: an order without an answer").arg(a->display_name());
    request.message = tr("An order sent on %1 had no answer when the terminal was closed: it may have been placed. "
                         "Open Prediction Markets, it is looked up there.")
                          .arg(QLocale().toString(order->sent_at.toLocalTime(), QLocale::ShortFormat));
    request.level = notifications::NotifLevel::Alert;
    request.trigger = notifications::NotifTrigger::OrderFill;
    notifications::NotificationService::instance().send(request);
}

QStringList PredictionExchangeRegistry::available_ids() const {
    QStringList out;
    out.reserve(entries_.size());
    for (const auto& e : entries_)
        out.push_back(e.id);
    return out;
}

PredictionExchangeAdapter* PredictionExchangeRegistry::adapter(const QString& id) const {
    for (const auto& e : entries_) {
        if (e.id == id)
            return e.adapter.get();
    }
    return nullptr;
}

PredictionExchangeAdapter* PredictionExchangeRegistry::active() const {
    return adapter(active_id_);
}

QString PredictionExchangeRegistry::active_id() const {
    return active_id_;
}

void PredictionExchangeRegistry::set_active(const QString& id) {
    if (id == active_id_)
        return;
    if (!adapter(id)) {
        LOG_WARN("PredictionRegistry", "Attempt to activate unknown adapter: " + id);
        return;
    }
    active_id_ = id;
    LOG_DEBUG("PredictionRegistry", "Active exchange: " + id);
    emit active_changed(id);
}

} // namespace fincept::services::prediction
