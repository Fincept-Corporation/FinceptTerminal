#pragma once
// MotilalPoller — Motilal Oswal market-data adapter (REST polling, not a WS).
//
// Motilal Oswal's market-data WebSocket uses an opaque binary protocol that the
// OpenAlgo reference can only partially decode, and it provides no reliable
// real-time push for most field types. OpenAlgo's adapter therefore polls the
// REST quote endpoint. We do the same: kPollPauseMs after a round of (background)
// REST calls through the registered MotilalBroker the next one starts, and each
// quote is emitted as tick_received(BrokerQuote). Motilal takes one call per symbol,
// so a round lasts as long as the list is. With the markets shut a round a minute is
// enough.
//
// This subclasses BrokerWebSocketBase so AccountDataStream can treat it like any
// other streaming adapter (same tick_received / depth_received / connected
// signals), even though no socket is involved.
//
// Threading: the REST call is wrapped in QtConcurrent::run with a QPointer guard
// (P8) so a slow/blocking broker call never freezes the UI thread, and results
// are posted back via QMetaObject::invokeMethod (Qt::QueuedConnection).

#include "trading/TradingTypes.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QString>
#include <QStringList>
#include <QTimer>

namespace fincept::trading {

class MotilalPoller : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    /// creds: stored so the poller can call MotilalBroker::get_quotes itself.
    explicit MotilalPoller(const BrokerCredentials& creds, QObject* parent = nullptr);

    void open() override;  // starts polling
    void close() override; // stops it
    bool is_connected() const override { return polling_; }

  protected:
    // "NSE:RELIANCE": what get_quotes() is asked for and answers under.
    QString feed_key(const fincept::trading::Instrument& inst) const override { return inst.canonical_topic_id(); }
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;

  private slots:
    void poll_once();

  private:
    BrokerCredentials creds_;
    QTimer poll_timer_; // single shot, armed when a round is over
    QStringList symbols_;
    bool polling_ = false;
    bool fetching_ = false; // a round is under way on a worker thread

    static constexpr int kPollPauseMs = 1500;
    static constexpr int kPollPauseClosedMs = 60'000;
};

} // namespace fincept::trading
