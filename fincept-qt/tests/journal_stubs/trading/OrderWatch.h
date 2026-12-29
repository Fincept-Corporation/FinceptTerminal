#pragma once
// Stand-in: the test says when an order was filled.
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

  signals:
    void order_changed(const QString& account_id, const fincept::trading::OrderEvent& event);
};

} // namespace fincept::trading
