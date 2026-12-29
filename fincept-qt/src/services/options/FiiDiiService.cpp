#include "services/options/FiiDiiService.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "datahub/TopicPolicy.h"
#include "services/options/FiiDiiMath.h"
#include "storage/repositories/FiiDiiRepository.h"

#include <QDate>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QVariant>
#include <QVector>

#include <algorithm>

namespace fincept::services::options {

namespace {

const QString kTopic = QStringLiteral("fno:fii_dii:daily");
// The exchange's own figures. An answer covers its last session only: the days before are the
// ones stored on earlier days.
const QString kUrl = QStringLiteral("https://www.nseindia.com/api/fiidiiTradeReact");
constexpr int kPublishWindowDays = 30;
constexpr int kTtlMs = 60 * 60 * 1000;         // 1 h
constexpr int kMinIntervalMs = 30 * 60 * 1000; // 30 min
constexpr int kTimeoutMs = 15000;

} // namespace

FiiDiiService& FiiDiiService::instance() {
    static FiiDiiService s;
    return s;
}

FiiDiiService::FiiDiiService() = default;

void FiiDiiService::ensure_registered_with_hub() {
    if (registered_)
        return;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);

    fincept::datahub::TopicPolicy pol;
    pol.ttl_ms = kTtlMs;
    pol.min_interval_ms = kMinIntervalMs;
    hub.set_policy(kTopic, pol);

    registered_ = true;
    LOG_DEBUG("FiiDii", "Registered with DataHub (fno:fii_dii:daily)");
}

QStringList FiiDiiService::topic_patterns() const {
    return {kTopic};
}

void FiiDiiService::refresh(const QStringList& topics) {
    Q_UNUSED(topics);
    if (in_flight_) {
        LOG_DEBUG("FiiDii", "refresh skipped — already in flight");
        return;
    }
    kick_off_refresh();
}

void FiiDiiService::kick_off_refresh() {
    in_flight_ = true;
    LOG_DEBUG("FiiDii", "Fetching FII/DII data from NSE");

    auto* nam = new QNetworkAccessManager(this);
    QUrl url(kUrl);
    QNetworkRequest req(url);
    req.setRawHeader(QByteArray("User-Agent"), QByteArray("Mozilla/5.0 (compatible; FinceptTerminal)"));
    req.setRawHeader(QByteArray("Accept"), QByteArray("application/json"));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QVariant::fromValue(QNetworkRequest::NoLessSafeRedirectPolicy));
    req.setTransferTimeout(kTimeoutMs);

    QNetworkReply* reply = nam->get(req);
    QPointer<FiiDiiService> self = this;

    connect(reply, &QNetworkReply::finished, this, [self, reply, nam]() {
        reply->deleteLater();
        nam->deleteLater();
        if (!self)
            return;
        self->in_flight_ = false;

        if (reply->error() != QNetworkReply::NoError) {
            const QString err = tr("NSE did not answer: %1").arg(reply->errorString());
            LOG_WARN("FiiDii", err);
            fincept::datahub::DataHub::instance().publish_error(kTopic, err);
            emit self->failed(err);
            return;
        }

        const std::optional<FiiDiiDay> latest = fii_dii_from_nse(QJsonDocument::fromJson(reply->readAll()).array());
        // An answer without the figures is a dead source, not "no new data": the stored days are
        // still published below with their real dates, then flagged as an error.
        const bool source_empty = !latest;
        if (source_empty)
            LOG_WARN("FiiDii", "NSE's answer had no FII/DII figures: showing stored days only");

        if (latest) {
            auto upr = fincept::FiiDiiRepository::instance().upsert(*latest);
            if (upr.is_err())
                LOG_WARN("FiiDii", QString("upsert failed: %1").arg(QString::fromStdString(upr.error())));
        }

        auto qr = fincept::FiiDiiRepository::instance().get_recent(kPublishWindowDays);
        if (qr.is_err()) {
            // Must publish_error so the hub clears the in-flight state for kTopic;
            // otherwise subscribers spin on "loading" until the ~30s watchdog.
            const QString err = QString("get_recent failed: %1").arg(QString::fromStdString(qr.error()));
            LOG_WARN("FiiDii", err);
            fincept::datahub::DataHub::instance().publish_error(kTopic, err);
            return;
        }
        QVector<FiiDiiDay> rows = qr.value();
        std::reverse(rows.begin(), rows.end());

        fincept::datahub::DataHub::instance().publish(kTopic, QVariant::fromValue(rows));
        emit self->published(rows);
        LOG_DEBUG("FiiDii", QString("Published %1 days (latest: %2)")
                               .arg(rows.size())
                               .arg(rows.isEmpty() ? QString("—") : rows.last().date_iso));
        if (source_empty) {
            const QString err = tr("NSE's answer had no figures");
            fincept::datahub::DataHub::instance().publish_error(kTopic, err);
            emit self->failed(err);
        }
    });
}

} // namespace fincept::services::options
