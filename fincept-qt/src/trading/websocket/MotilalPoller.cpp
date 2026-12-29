// MotilalPoller — periodic REST-quote poller masquerading as a streaming adapter.
//
// There is no usable real-time feed, so we poll MotilalBroker::get_quotes directly and
// fan each BrokerQuote out via tick_received.

#include "trading/websocket/MotilalPoller.h"

#include "core/logging/Logger.h"
#include "trading/BrokerRegistry.h"

#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent/QtConcurrent>

namespace fincept::trading {

static constexpr const char* TAG_MO_POLL = "MotilalPoller";

MotilalPoller::MotilalPoller(const BrokerCredentials& creds, QObject* parent)
    : BrokerWebSocketBase(parent), creds_(creds) {
    // P3: never start the timer in the constructor — only configure it. open()
    // starts it; close() stops it.
    poll_timer_.setSingleShot(true);
    connect(&poll_timer_, &QTimer::timeout, this, &MotilalPoller::poll_once);
}

// ─────────────────────────────────────────────────────────────────────────────
// Lifecycle
// ─────────────────────────────────────────────────────────────────────────────

void MotilalPoller::open() {
    if (polling_)
        return;
    LOG_DEBUG(TAG_MO_POLL, "Starting Motilal quote polling");
    polling_ = true;
    resubscribe_all();
    emit connected();
}

void MotilalPoller::close() {
    if (!polling_)
        return;
    LOG_DEBUG(TAG_MO_POLL, "Stopping Motilal quote polling");
    polling_ = false;
    poll_timer_.stop();
    symbols_.clear();
    emit disconnected();
}

void MotilalPoller::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (const QString& key : feed_keys) {
        symbols_.removeAll(key);
        if (subscribe)
            symbols_.append(key);
    }
    LOG_DEBUG(TAG_MO_POLL, QString("Polling %1 symbols").arg(symbols_.size()));
    poll_once(); // at once: do not wait a full pause for what was just asked for
}

// ─────────────────────────────────────────────────────────────────────────────
// Polling
// ─────────────────────────────────────────────────────────────────────────────

void MotilalPoller::poll_once() {
    if (!polling_ || fetching_ || symbols_.isEmpty())
        return;
    fetching_ = true;
    poll_timer_.stop();

    // P8: QPointer guard — the poller may be destroyed before the worker
    // lambda runs; bail out instead of dereferencing a dangling this.
    QPointer<MotilalPoller> self = this;
    (void)QtConcurrent::run([self, creds = creds_, symbols = QVector<QString>(symbols_)]() {
        IBroker* broker = BrokerRegistry::instance().get("motilal");
        ApiResponse<QVector<BrokerQuote>> resp;
        if (broker)
            resp = broker->get_quotes(creds, symbols);
        else
            resp.error = QStringLiteral("motilal broker not registered");

        if (!self)
            return; // poller gone — nothing to deliver

        QMetaObject::invokeMethod(
            self,
            [self, resp]() {
                if (!self)
                    return;
                self->fetching_ = false;
                if (!self->polling_)
                    return; // closed meanwhile
                self->poll_timer_.start(self->ticks_due(QDateTime::currentDateTimeUtc()) ? kPollPauseMs
                                                                                         : kPollPauseClosedMs);

                // Log the state once per change (WARN when polling starts failing, DEBUG
                // while it keeps failing, INFO when it works again).
                const QString state_key =
                    QStringLiteral("poll@") + QString::number(reinterpret_cast<quintptr>(self.data()), 16);
                if (!resp.success || !resp.data.has_value()) {
                    if (!resp.error.isEmpty()) {
                        if (Logger::instance().transition(TAG_MO_POLL, state_key, 1))
                            LOG_WARN(TAG_MO_POLL, logf("Motilal quote poll failing", {{"error", resp.error}}));
                        else
                            LOG_DEBUG_RL(TAG_MO_POLL, state_key, 60000,
                                         logf("Motilal quote poll still failing", {{"error", resp.error}}));
                    }
                    return;
                }
                LogTransition recovered;
                if (Logger::instance().transition_possible(0) &&
                    Logger::instance().transition(TAG_MO_POLL, state_key, 0, &recovered))
                    LOG_INFO(TAG_MO_POLL, logf("Motilal quote poll recovered",
                                               {{"failed_polls", recovered.observations_in_previous},
                                                {"duration_ms", recovered.ms_in_previous}}));

                for (const BrokerQuote& answered : resp.data.value()) {
                    const auto inst = self->listing(answered.symbol);
                    if (!inst)
                        continue; // dropped while the round was running
                    BrokerQuote q = answered;
                    q.symbol = inst->symbol;
                    q.exchange = inst->exchange;
                    const BrokerQuote merged = self->merge_tick(answered.symbol, q);
                    if (merged.ltp > 0.0)
                        emit self->tick_received(merged);
                    if (!self)
                        return; // a slot closed the account
                }
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::trading
