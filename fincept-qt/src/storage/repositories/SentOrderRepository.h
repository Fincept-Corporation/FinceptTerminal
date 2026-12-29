#pragma once
// SentOrderRepository — where the market was when an order went out to a broker (table sent_orders,
// v075). Together with what it filled at, that says what the execution has cost.

#include "storage/repositories/BaseRepository.h"

#include <QString>
#include <QVector>

namespace fincept {

struct SentOrder {
    QString account_id;
    QString order_id;
    qint64 sent_ms = 0;
    double arrival = 0;     // the last price then
    double limit_price = 0; // 0 = a market order
    double stop_price = 0;  // its trigger; 0 = none
};

class SentOrderRepository : public BaseRepository<SentOrder> {
  public:
    static SentOrderRepository& instance();

    Result<void> insert(const SentOrder& order);
    /// Everything sent from `since_ms` on, the oldest first.
    Result<QVector<SentOrder>> since(qint64 since_ms) const;

  private:
    SentOrderRepository() = default;
};

} // namespace fincept
