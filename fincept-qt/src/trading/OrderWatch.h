#pragma once
// OrderWatch — tells the user what became of their live orders, with or without a trading screen
// open. An account with working orders has its order book read every few seconds while its markets
// are open; each fill, refusal, cancellation or triggered stop becomes a notification
// (Settings > Notifications, "Order fills"), and the account's positions and funds are read again.
//
// Orders of the local paper engine are not in any broker's book: OrderMatcher reports those.

#include "trading/OrderEvents.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QTimer>

namespace fincept::trading {

class OrderWatch : public QObject {
    Q_OBJECT
  public:
    static OrderWatch& instance();

    /// Once at startup, after the hub's producers are registered. From then on every account that
    /// signs in, or that an order goes out for, is watched.
    void start();

    /// Look at this account's orders now, and for as long as one of them is working.
    void watch(const QString& account_id);

  signals:
    void order_changed(const QString& account_id, const fincept::trading::OrderEvent& event);
    /// The book as just read; before the order_changed() of the same look.
    void book_read(const QString& account_id, const QVector<fincept::trading::BrokerOrderInfo>& book);

  private:
    struct Watched {
        QObject* subscription = nullptr; // owner of the hub subscription while the book is read
        QVector<BrokerOrderInfo> orders; // as last seen
        bool seen = false;
        qint64 asked_at_ms = 0;
    };

    OrderWatch();
    void on_orders(const QString& account_id, const QVector<BrokerOrderInfo>& orders);
    void review();
    void read_again(const QString& account_id);
    void listen(const QString& account_id, Watched& watched, bool on);
    void announce(const QString& account_id, const QVector<OrderEvent>& events);

    QHash<QString, Watched> watched_;
    QSet<QString> to_read_; // a look at these accounts' books is already on its way
    QTimer review_timer_;
    bool started_ = false;
};

} // namespace fincept::trading
