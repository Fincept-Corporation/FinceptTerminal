#pragma once
#include "network/websocket/WebSocketClient.h"
#include "trading/brokers/kotak/KotakListing.h"
#include "trading/websocket/BrokerWebSocketBase.h"
#include "trading/websocket/KotakFeedFrames.h"

#include <QHash>
#include <QTimer>

namespace fincept::trading {

/// Kotak Neo's live prices, and on a connection of its own the news that an order has changed.
/// Messages: KotakFeedFrames.h.
///
/// It streams 3000 listings at most. The prices of what it does not stream are polled: of any beyond
/// that, and of an index whose name Kotak has not published.
class KotakWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    /// What the sign-in ended with (KotakBroker.h).
    struct Session {
        QString client_code{};
        QString token{};
        QString id{};
        QString server{};   ///< "https://cis.kotaksecurities.com"
        QString feed_url{}; ///< where the prices come from; empty = the usual address
    };
    explicit KotakWebSocket(const Session& session, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const Instrument& inst) const override;
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_depth_key_changed(const QString& old_key, const QString& new_key) override;
    void on_data_stall() override;

  private:
    void open_prices();
    void on_text(const QString& text);
    void on_signed_in();
    void on_refused(const QString& error);
    void on_prices(const QByteArray& message);
    void on_order_text(const QString& text);
    void on_orders_silent();

    Session session_;
    WebSocketClient* prices_;
    QHash<int, KotakFeedExchange> offered_;   // by an answer that need not mean we are signed in
    QHash<int, KotakFeedExchange> exchanges_; // empty = not signed in
    QHash<QString, QString> index_keys_;      // as asked for, by the same in small letters
    QTimer answer_timer_;                     // a refused sign-in may go without an answer
    QTimer retry_timer_;

    WebSocketClient* orders_;
    QTimer orders_timer_;
    bool orders_as_json_ = true;
    int orders_refusals_ = 0;
};

} // namespace fincept::trading
