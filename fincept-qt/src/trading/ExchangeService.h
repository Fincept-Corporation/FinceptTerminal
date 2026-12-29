#pragma once
// ExchangeService — what the crypto side needs across all exchanges: whether the exchange daemon is
// up, and the price feed of the paper accounts. Everything about one exchange (requests, account
// changes, its live stream) goes through its session: ExchangeSessionManager::instance().session(id);
// streaming data comes from the hub (`ws:<exchange>:*`).

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

namespace fincept::trading {

class ExchangeService : public QObject {
    Q_OBJECT
  public:
    static ExchangeService& instance();

    bool wait_for_daemon_ready(int timeout_ms = 8000);

  signals:
    /// Forwarded from ExchangeDaemonPool::ready() — first time the daemon
    /// finishes its cold-boot. Subsequent daemon restarts also emit this.
    void daemon_ready();

  public:
    /// Once at startup: from then on the open positions and resting orders of every crypto paper
    /// account are priced with one request per exchange, whichever screen is open. No request (and
    /// no Python process) while nothing is open. GUI thread.
    void start_price_feed(int interval_seconds = 5);

    ExchangeService(const ExchangeService&) = delete;
    ExchangeService& operator=(const ExchangeService&) = delete;

  private:
    ExchangeService();

    void poll_prices();
    /// `holders`: symbol -> the paper accounts with something open in it.
    void price_paper_accounts(const QString& exchange, const QHash<QString, QSet<QString>>& holders);

    // GUI thread only.
    QTimer* feed_timer_ = nullptr;
    bool listing_ = false;  // the books are being read
    QSet<QString> polling_; // exchanges with a poll in flight
};

} // namespace fincept::trading
