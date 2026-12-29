#include "services/options/OISnapshotter.h"

#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "datahub/TopicPolicy.h"
#include "services/options/OptionChainService.h"
#include "services/options/OptionExpiry.h"
#include "storage/repositories/OISnapshotsRepository.h"

#include <QDateTime>
#include <QVariant>
#include <QVector>

#include <algorithm>
#include <utility>

namespace fincept::services::options {

namespace {

constexpr int kFlushIntervalMs = 60'000;             // 60s — minute-aligned writes
constexpr int kHousekeepingIntervalMs = 60 * 60'000; // hourly
constexpr int kRetentionDays = 7;
constexpr qint64 kUnchangedStoreSecs = 5LL * 60; // a contract that does not move is stored this often
constexpr int kHistoryRequestsPerSec = 10; // SQLite reads — generous

const QString kHistoryPrefix = QStringLiteral("oi:history:");

qint64 floor_to_minute_secs(qint64 ms) {
    qint64 secs = ms / 1000;
    return (secs / 60) * 60;
}

/// From 15:25 IST on the figures are the session's closing ones, which the next session's
/// open-interest change is measured from (previous_close_span): always stored.
bool oisnap_is_closing_minute(qint64 ts_minute) {
    return (ts_minute + 5LL * 3600 + 30LL * 60) % 86400 >= (15LL * 60 + 25) * 60;
}

} // namespace

OISnapshotter& OISnapshotter::instance() {
    static OISnapshotter s;
    return s;
}

OISnapshotter::OISnapshotter() {
    flush_timer_.setSingleShot(false);
    flush_timer_.setInterval(kFlushIntervalMs);
    connect(&flush_timer_, &QTimer::timeout, this, &OISnapshotter::flush_to_disk);

    housekeeping_timer_.setSingleShot(false);
    housekeeping_timer_.setInterval(kHousekeepingIntervalMs);
    connect(&housekeeping_timer_, &QTimer::timeout, this, &OISnapshotter::run_housekeeping);
}

void OISnapshotter::ensure_registered_with_hub() {
    if (registered_)
        return;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);

    fincept::datahub::TopicPolicy hist_pol;
    hist_pol.ttl_ms = kFlushIntervalMs;
    hist_pol.min_interval_ms = kFlushIntervalMs / 2; // 30s — query is cheap, but no point flooding
    hub.set_policy_pattern(QStringLiteral("oi:history:*"), hist_pol);

    // Subscribe to every chain publish — feed the in-memory tick map.
    hub.subscribe_pattern(this, QStringLiteral("option:chain:*"),
                          [this](const QString& topic, const QVariant& v) { on_chain_published(topic, v); });

    flush_timer_.start();
    housekeeping_timer_.start();
    // Run a startup prune so the first session-of-the-day doesn't carry
    // last week's stale rows for too long.
    run_housekeeping();

    registered_ = true;
    LOG_DEBUG("OISnapshotter", QString("Registered with DataHub (oi:history:*) — flush every %1s, retention %2d")
                                  .arg(kFlushIntervalMs / 1000)
                                  .arg(kRetentionDays));
}

QString OISnapshotter::history_topic(const QString& broker_id, qint64 token, const QString& window) {
    return kHistoryPrefix + broker_id + ":" + QString::number(token) + ":" + window;
}

QStringList OISnapshotter::topic_patterns() const {
    return {QStringLiteral("oi:history:*")};
}

int OISnapshotter::max_requests_per_sec() const {
    return kHistoryRequestsPerSec;
}

void OISnapshotter::refresh(const QStringList& topics) {
    auto& hub = fincept::datahub::DataHub::instance();
    for (const auto& topic : topics) {
        QString broker;
        qint64 token = 0;
        QString window;
        if (!parse_history_topic(topic, broker, token, window)) {
            LOG_WARN("OISnapshotter", QString("malformed history topic: %1").arg(topic));
            hub.publish_error(topic, "malformed topic");
            continue;
        }
        const qint64 now_secs = QDateTime::currentSecsSinceEpoch();
        auto r = OISnapshotsRepository::instance().get_window(token, window_start(broker, window, now_secs), now_secs);
        if (r.is_err()) {
            LOG_WARN("OISnapshotter",
                     QString("get_window failed for %1: %2").arg(topic).arg(QString::fromStdString(r.error())));
            hub.publish_error(topic, QString::fromStdString(r.error()));
            continue;
        }
        const QVector<OISample> samples = r.value();
        hub.publish(topic, QVariant::fromValue(samples));
        LOG_DEBUG("OISnapshotter",
                  QString("Published %1 samples for %2 (window=%3)").arg(samples.size()).arg(topic).arg(window));
    }
}

void OISnapshotter::on_chain_published(const QString& /*topic*/, const QVariant& v) {
    if (!v.canConvert<OptionChain>())
        return;
    const OptionChain chain = v.value<OptionChain>();
    if (chain.timestamp_ms <= 0)
        return;
    const qint64 ts_minute = floor_to_minute_secs(chain.timestamp_ms);

    auto record_leg = [&](qint64 token, const fincept::trading::BrokerQuote& q, double iv) {
        if (token == 0)
            return;
        // Only treat the leg as "live" when there's at least an LTP. Empty
        // quotes (deep OTM with no recent trade) shouldn't pollute history.
        if (q.ltp <= 0 && q.oi <= 0)
            return;
        LastTick& lt = last_tick_[token];
        lt.sample.ts_minute = ts_minute;
        lt.sample.oi = q.oi;
        lt.sample.ltp = q.ltp;
        lt.sample.vol = qint64(q.volume);
        lt.sample.iv = iv;
        lt.dirty = true;
    };

    for (const auto& row : chain.rows) {
        record_leg(row.ce_token, row.ce_quote, row.ce_iv);
        record_leg(row.pe_token, row.pe_quote, row.pe_iv);
    }
}

void OISnapshotter::flush_to_disk() {
    if (last_tick_.isEmpty())
        return;

    QVector<QPair<qint64, OISample>> batch;
    for (auto it = last_tick_.cbegin(); it != last_tick_.cend(); ++it) {
        const OISample& s = it->sample;
        const OISample& old = it->stored;
        const bool unchanged = s.oi == old.oi && s.ltp == old.ltp && s.vol == old.vol;
        if (it->dirty &&
            (!unchanged || s.ts_minute - old.ts_minute >= kUnchangedStoreSecs || oisnap_is_closing_minute(s.ts_minute)))
            batch.append({it.key(), s});
    }
    if (batch.isEmpty())
        return;
    // One transaction for the whole minute: this runs on the UI thread.
    if (auto r = OISnapshotsRepository::instance().upsert_batch(batch); r.is_err()) {
        LOG_WARN("OISnapshotter", QString("Snapshots of %1 contracts not written, trying again in a minute: %2")
                                      .arg(batch.size())
                                      .arg(QString::fromStdString(r.error())));
        return;
    }
    for (const auto& [token, sample] : std::as_const(batch)) {
        LastTick& lt = last_tick_[token];
        lt.stored = sample;
        lt.dirty = false;
    }
    LOG_DEBUG("OISnapshotter", QString("Flushed %1 token snapshots to oi_snapshots").arg(batch.size()));
}

void OISnapshotter::run_housekeeping() {
    const qint64 now_secs = QDateTime::currentSecsSinceEpoch();
    const qint64 cutoff = now_secs - qint64(kRetentionDays) * 86400;
    auto r = OISnapshotsRepository::instance().delete_older_than(cutoff);
    if (r.is_err()) {
        LOG_WARN("OISnapshotter", QString("housekeeping failed: %1").arg(QString::fromStdString(r.error())));
        return;
    }
    const int n = r.value();
    if (n > 0)
        LOG_DEBUG("OISnapshotter", QString("Pruned %1 oi_snapshots rows older than %2 days").arg(n).arg(kRetentionDays));
}

bool OISnapshotter::parse_history_topic(const QString& topic, QString& broker, qint64& token, QString& window) {
    if (!topic.startsWith(kHistoryPrefix))
        return false;
    const QString tail = topic.mid(kHistoryPrefix.size());
    const QStringList parts = tail.split(QLatin1Char(':'));
    if (parts.size() != 3)
        return false;
    broker = parts.at(0);
    bool ok = false;
    token = parts.at(1).toLongLong(&ok);
    window = parts.at(2);
    return ok && !broker.isEmpty() && !window.isEmpty();
}

qint64 OISnapshotter::window_start(const QString& broker, const QString& window, qint64 now_secs) {
    if (window == QLatin1String("5d"))
        return now_secs - 5LL * 86400;
    if (window == QLatin1String("7d"))
        return now_secs - 7LL * 86400;
    const ExpiryVenue venue = OptionChainService::expiry_venue(broker);
    const auto* calendar =
        core::market::venue_by_code(venue == ExpiryVenue::US ? QStringLiteral("NYSE") : QStringLiteral("NSE"));
    const QDateTime open =
        option_session_start(QDateTime::fromSecsSinceEpoch(now_secs, QTimeZone::UTC), venue,
                             [calendar](QDate d) { return calendar && core::market::is_trading_day(*calendar, d); });
    return open.isValid() ? open.toSecsSinceEpoch() : now_secs - 86400;
}

} // namespace fincept::services::options
