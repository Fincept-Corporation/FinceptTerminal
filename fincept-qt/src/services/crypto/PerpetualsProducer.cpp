#include "services/crypto/PerpetualsProducer.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "trading/ExchangeSessionManager.h"

#include <QDateTime>
#include <QPointer>
#include <QtConcurrent/QtConcurrent>

namespace fincept::services::crypto {

namespace {
constexpr const char* kPerpetualsTag = "Perpetuals";
constexpr QLatin1String kPerpetualsPrefix{"crypto:perpetuals:"};
constexpr int kPerpetualsTimeoutMs = 60'000; // several long lists, the first time after the market list
} // namespace

PerpetualsProducer& PerpetualsProducer::instance() {
    static PerpetualsProducer s;
    return s;
}

QString PerpetualsProducer::topic(const QString& exchange_id) {
    return kPerpetualsPrefix + exchange_id;
}

QStringList PerpetualsProducer::topic_patterns() const {
    return {kPerpetualsPrefix + QStringLiteral("*")};
}

void PerpetualsProducer::ensure_registered_with_hub() {
    if (registered_)
        return;
    registered_ = true;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);
    fincept::datahub::TopicPolicy policy;
    policy.ttl_ms = 60'000;
    policy.min_interval_ms = 30'000;
    policy.refresh_timeout_ms = kPerpetualsTimeoutMs + 5'000;
    hub.set_policy_pattern(topic_patterns().first(), policy);
}

void PerpetualsProducer::refresh(const QStringList& topics) {
    for (const QString& t : topics) {
        const QString exchange = t.mid(kPerpetualsPrefix.size());
        if (!trading::ExchangeSessionManager::supported_exchange_ids().contains(exchange)) {
            fincept::datahub::DataHub::instance().publish_error(t, tr("Unknown exchange: %1").arg(exchange));
            continue;
        }
        QPointer<PerpetualsProducer> self = this;
        (void)QtConcurrent::run([self, exchange]() {
            const QJsonObject reply = trading::ExchangeSessionManager::instance().session(exchange)->request(
                QStringLiteral("fetch_perpetuals"), {}, kPerpetualsTimeoutMs);
            if (!self)
                return;
            QMetaObject::invokeMethod(
                self,
                [self, exchange, reply]() {
                    if (self)
                        self->answer(exchange, reply);
                },
                Qt::QueuedConnection);
        });
    }
}

void PerpetualsProducer::answer(const QString& exchange_id, const QJsonObject& reply) {
    auto& hub = fincept::datahub::DataHub::instance();
    const QString venue = exchange_id.toUpper();
    if (reply.contains(QLatin1String("error"))) {
        const QString why = reply.value(QLatin1String("error")).toString();
        if (reply.value(QLatin1String("code")).toString() == QLatin1String("NOT_SUPPORTED")) {
            hub.publish_error(topic(exchange_id),
                              tr("%1 has no list of its perpetual contracts with their funding.").arg(venue),
                              fincept::datahub::DataHub::kNegativeCacheRetry);
            return;
        }
        LOG_WARN(kPerpetualsTag, QStringLiteral("%1: %2").arg(exchange_id, why));
        hub.publish_error(topic(exchange_id), tr("%1 did not answer: %2").arg(venue, why));
        return;
    }
    PerpetualList list;
    list.read_ms = QDateTime::currentMSecsSinceEpoch();
    for (const auto& v : reply.value(QLatin1String("perpetuals")).toArray())
        list.rows.append(read_perpetual(v.toObject()));
    for (const auto& v : reply.value(QLatin1String("errors")).toArray())
        list.gaps << tr("The %1 contracts could not be read: %2")
                         .arg(v.toObject().value(QLatin1String("scope")).toString(),
                              v.toObject().value(QLatin1String("error")).toString());
    FirstLook& first = first_looks_[exchange_id];
    if (first.ms == 0)
        first.ms = list.read_ms;
    for (const Perpetual& p : std::as_const(list.rows))
        if (p.open_interest > 0.0 && first.ms == list.read_ms)
            first.interest.insert(p.symbol, p.open_interest);
    list.compared_with_ms = first.ms;
    list.first_interest = first.interest;
    hub.publish(topic(exchange_id), QVariant::fromValue(list));
}

} // namespace fincept::services::crypto
