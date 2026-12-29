#pragma once
// Stand-in: the test says what the order book looks like.
#include "trading/OrderEvents.h"

#include <QObject>

namespace fincept::trading {

class OrderWatch : public QObject {
    Q_OBJECT
  public:
    static OrderWatch& instance() {
        static OrderWatch watch;
        return watch;
    }
    void watch(const QString& account_id) { watched = account_id; }
    QString watched;

  signals:
    void order_changed(const QString& account_id, const fincept::trading::OrderEvent& event);
    void book_read(const QString& account_id, const QVector<fincept::trading::BrokerOrderInfo>& book);
};

} // namespace fincept::trading
