#pragma once
// DataStreamManager — manages all active AccountDataStream instances.
// Singleton that creates/destroys per-account data streams and forwards
// their signals as aggregated signals for the UI to consume.

#include "datahub/Producer.h"
#include "trading/AccountDataStream.h"
#include "trading/BrokerAccount.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>

namespace fincept::trading {

class DataStreamManager : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    static DataStreamManager& instance();

    // --- Stream lifecycle ---
    AccountDataStream* stream_for(const QString& account_id);
    void start_stream(const QString& account_id);
    void stop_stream(const QString& account_id);
    // Tear down and recreate a stream so AccountDataStream::ws_init() reloads the
    // latest credentials. Use after a token re-auth/refresh — plain start_stream()
    // only resume()s an existing stream and would keep the stale cached token.
    void restart_stream(const QString& account_id);
    void start_all_active();
    void stop_all();

    // --- Visibility control (P3) ---
    void pause_all();  // the trading screen is hidden: stop polling what only it shows
    void resume_all(); // … and shown again

    // Fetch positions, holdings, orders and funds of one account now. No-op if no
    // stream exists for it. For moments after which the old ones are wrong: an order
    // went out, the account or its mode was switched, the screen opened again.
    void refresh_portfolio(const QString& account_id);

    // --- Query ---
    bool has_stream(const QString& account_id) const;
    QStringList active_stream_ids() const;

    // --- DataHub producer wiring (Phase 7) ---
    // Registers with the hub + installs broker:* policies. Idempotent.
    void ensure_registered_with_hub();

    // --- Shared quote feed (thread-safe; callable from any thread) ---
    // Give `consumer_id` a feed of `symbol` on `account_id`, live or polled every few
    // seconds: starts the account's stream if need be and forwards every quote to `cb`,
    // on `owner`'s thread (queued) and under the name `symbol`. `exchange` says which
    // listing a bare symbol means. `owner` is the lifetime guard.
    void open_quote_feed(QObject* owner, const QString& consumer_id, const QString& account_id, const QString& symbol,
                         std::function<void(const BrokerQuote&)> cb, const QString& exchange = {});
    void close_quote_feed(const QString& consumer_id, const QString& account_id);

    // fincept::datahub::Producer
    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override;

  signals:
    // Relays of the streams' own signals (AccountDataStream.h has the contracts). What has
    // a hub topic is not among them.
    void calendar_fetched(const QString& account_id, const QVector<MarketCalendarDay>& days);
    void clock_fetched(const QString& account_id, const MarketClock& clock);
    void live_feed_changed(const QString& account_id, bool connected);
    void token_expired(const QString& account_id);
    // restart_stream() replaced the account's AccountDataStream with a new object.
    // Anything that connected to the old stream's signals must reconnect to
    // stream_for(account_id); its subscriptions were already carried over.
    void stream_restarted(const QString& account_id);

    void orderbook_for_symbol(const QString& account_id, const QString& symbol,
                              const QVector<QPair<double, double>>& bids, const QVector<QPair<double, double>>& asks,
                              double spread, double spread_pct, const QVector<int>& bid_orders,
                              const QVector<int>& ask_orders);
    void time_sales_for_symbol(const QString& account_id, const QString& symbol, const QVector<BrokerTrade>& trades);
    void latest_trade_for_symbol(const QString& account_id, const QString& symbol, const BrokerTrade& trade);
    void candles_for_symbol(const QString& account_id, const QString& symbol, const QString& timeframe,
                            const QVector<BrokerCandle>& candles);
    void candles_failed(const QString& account_id, const QString& symbol, const QString& timeframe,
                        const QString& reason);
    void orderbook_failed(const QString& account_id, const QString& symbol, const QString& reason);
    void time_sales_failed(const QString& account_id, const QString& symbol, const QString& reason);
    void auctions_fetched(const QString& account_id, const QString& symbol, const QVector<BrokerAuction>& auctions);
    void condition_codes_fetched(const QString& account_id, const QMap<QString, QString>& codes);

  private:
    DataStreamManager();
    void wire_stream_signals(AccountDataStream* stream);

    // Session expiry (Phase 3 §19). Indian broker tokens expire at ~3:00 AM IST
    // daily regardless of activity. This timer fires hourly and, when the IST
    // clock is in the 3:00–3:59 AM window, proactively marks active live
    // Indian-broker accounts as ConnectionState::TokenExpired so the UI can
    // prompt re-auth even if no API call has failed yet. Crypto / international
    // brokers are exempt (24/7 or different expiry rules).
    void check_indian_token_expiry();
    QTimer* expiry_check_timer_ = nullptr;
    int last_expiry_check_day_ = -1; // QDate::dayOfYear of last proactive sweep

    // Slot-style handlers that fan the per-account signals to hub topics.
    // Connected from wire_stream_signals() so every stream publishes.
    void on_positions_for_hub(const QString& account_id, const QVector<BrokerPosition>& positions);
    void on_holdings_for_hub(const QString& account_id, const QVector<BrokerHolding>& holdings);
    void on_orders_for_hub(const QString& account_id, const QVector<BrokerOrderInfo>& orders);
    void on_funds_for_hub(const QString& account_id, const BrokerFunds& funds);
    void on_quote_for_hub(const QString& account_id, const QString& symbol, const BrokerQuote& quote);
    void on_channel_failed(const QString& account_id, const QString& channel, const QString& reason);
    // How often the hub may ask for this account's topics.
    void set_topic_policies(const AccountDataStream& stream);
    // Subscribing to broker:<id>:<account>:quote:<symbol> is all it takes to get prices:
    // the account's stream is asked for the symbol for as long as the topic has listeners.
    void on_quote_topic(const QString& topic, bool active);
    void sync_hub_symbols();
    QHash<QString /*account_id*/, QStringList /*symbols*/> hub_symbols_;
    QTimer hub_symbols_timer_; // subscriptions come in bursts

    bool hub_registered_ = false;

    QHash<QString, AccountDataStream*> streams_; // account_id -> stream (parent = this)

    // Open shared quote feeds (Stage 2): consumer_id -> its subscriber at the hub (parent = this).
    QHash<QString, QObject*> quote_feeds_;
};

} // namespace fincept::trading
