#include "storage/repositories/SentOrderRepository.h"

namespace fincept {

SentOrderRepository& SentOrderRepository::instance() {
    static SentOrderRepository repo;
    return repo;
}

Result<void> SentOrderRepository::insert(const SentOrder& order) {
    return exec_write(
        "INSERT OR REPLACE INTO sent_orders (account_id, order_id, sent_ms, arrival, limit_price, "
        "stop_price) VALUES (?, ?, ?, ?, ?, ?)",
        {order.account_id, order.order_id, order.sent_ms, order.arrival, order.limit_price, order.stop_price});
}

Result<QVector<SentOrder>> SentOrderRepository::since(qint64 since_ms) const {
    return query_list("SELECT account_id, order_id, sent_ms, arrival, limit_price, stop_price FROM sent_orders "
                      "WHERE sent_ms >= ? ORDER BY sent_ms",
                      {since_ms}, [](QSqlQuery& q) {
                          return SentOrder{q.value(0).toString(), q.value(1).toString(), q.value(2).toLongLong(),
                                           q.value(3).toDouble(), q.value(4).toDouble(), q.value(5).toDouble()};
                      });
}

} // namespace fincept
