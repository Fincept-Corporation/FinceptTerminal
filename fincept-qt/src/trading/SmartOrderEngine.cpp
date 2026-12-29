#include "SmartOrderEngine.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentService.h"

#include <cmath>

namespace fincept::trading {

SmartOrderEngine& SmartOrderEngine::instance() {
    static SmartOrderEngine engine;
    return engine;
}

QMutex* SmartOrderEngine::lock_for(const QString& key) {
    QMutexLocker locker(&lock_registry_mutex_);
    auto& lock = symbol_locks_[key.toStdString()];
    if (!lock)
        lock = std::make_unique<QMutex>();
    return lock.get();
}

ApiResponse<QVector<BrokerPosition>> SmartOrderEngine::get_positions_cached(IBroker* broker,
                                                                            const BrokerCredentials& creds) {
    QMutexLocker locker(&cache_mutex_);
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto it = position_cache_.find(creds.access_token);
    if (it != position_cache_.end() && (now - it->fetched_at_ms) < CACHE_TTL_MS) {
        return {true, it->positions, {}};
    }
    locker.unlock();

    // Propagate a failed fetch. The old code swallowed the error, kept the empty
    // vector, and cached it with a FRESH timestamp — so a single transient
    // /positions failure made every smart order for the rest of the TTL read the
    // book as flat: "adjust to N" bought N more on top of a real long, and
    // "flatten to 0" reported "No action needed" while the exposure stayed open.
    auto resp = broker->get_positions(creds);
    if (!resp.success || !resp.data.has_value()) {
        return {false, std::nullopt,
                resp.error.isEmpty() ? QStringLiteral("Broker returned no position data") : resp.error};
    }

    locker.relock();
    position_cache_[creds.access_token] = {resp.data.value(), QDateTime::currentMSecsSinceEpoch()};
    return {true, resp.data.value(), {}};
}

void SmartOrderEngine::invalidate_cache(const QString& auth_token) {
    QMutexLocker locker(&cache_mutex_);
    position_cache_.remove(auth_token);
}

void SmartOrderEngine::clear_all_caches() {
    QMutexLocker locker(&cache_mutex_);
    position_cache_.clear();
}

ApiResponse<SmartOrderResult> SmartOrderEngine::execute(IBroker* broker, const BrokerCredentials& creds,
                                                        const SmartOrder& order) {
    UnifiedOrder unified;
    unified.symbol = order.symbol;
    unified.exchange = order.exchange;
    unified.order_type = order.order_type;
    unified.price = order.price;
    unified.stop_price = order.trigger_price;
    unified.product_type = order.product_type;
    unified.source = order.source;
    // Positions carry the listing's name; a strategy may spell it "NSE:RELIANCE" or "RELIANCE-EQ".
    const QString broker_id = broker->profile().id;
    auto& names = InstrumentService::instance();
    if (names.has_list(broker_id)) {
        names.load_from_db_worker(broker_id);
        if (const auto listing = names.resolve(order.symbol, broker_id, order.exchange)) {
            unified.symbol = listing->symbol;
            unified.exchange = listing->exchange;
        }
    }
    const QString key = QStringList{creds.access_token, creds.user_id, unified.exchange, unified.symbol,
                                    product_type_str(order.product_type)}
                            .join(QLatin1Char('|'));
    QMutexLocker locker(lock_for(key));

    // Never trade off an unverified book: a smart order is a DELTA against the
    // current position, so an unknown position must abort before any delta is
    // computed rather than default to zero.
    auto pos_resp = get_positions_cached(broker, creds);
    if (!pos_resp.success || !pos_resp.data.has_value()) {
        const QString err =
            pos_resp.error.isEmpty() ? QStringLiteral("Could not read current positions") : pos_resp.error;
        LOG_ERROR("SmartOrder", QString("Refusing smart order for %1:%2 — position fetch failed: %3")
                                    .arg(order.symbol, order.exchange, err));
        return {false, std::nullopt, "Cannot verify current position — order not sent: " + err};
    }
    double current = 0; // several rows: hedged tickets, or lots of one instrument
    for (const BrokerPosition& p : std::as_const(*pos_resp.data)) {
        const bool same_product =
            p.product_type.isEmpty() || broker->product_from_wire(p.product_type) == order.product_type;
        if (!same_product || p.symbol != unified.symbol ||
            (p.exchange != unified.exchange && !p.exchange.isEmpty() && !unified.exchange.isEmpty()))
            continue;
        current += signed_quantity(p);
        if (p.quantity != 0)
            unified.instrument_token = p.instrument_token;
    }

    const auto adjust = target_adjustment(current, order.position_size, order.action, order.quantity);
    if (!adjust)
        return {true,
                SmartOrderResult{false,
                                 {},
                                 {},
                                 0,
                                 current == 0 ? "No action needed. Position is zero and no quantity specified."
                                              : "No action needed. Position already at target."},
                {}};
    {
        // The same book again right after an accepted order is the old one: acting on it would
        // make the same adjustment twice.
        QMutexLocker lock(&cache_mutex_);
        const auto last = sent_.constFind(key);
        if (last != sent_.cend() && last->position == current &&
            QDateTime::currentMSecsSinceEpoch() - last->at_ms < kSettleMs)
            return {true,
                    SmartOrderResult{
                        false, {}, {}, 0, "The previous order for this position is not in the broker's book yet."},
                    {}};
    }
    unified.side = adjust->side;
    unified.quantity = adjust->quantity;

    // The order itself is audited by UnifiedTrading (Smart order submitted / accepted).
    LOG_DEBUG("SmartOrder", logf("Smart order adjusting position", {{"symbol", unified.symbol},
                                                                    {"exchange", unified.exchange},
                                                                    {"current", current},
                                                                    {"target", order.position_size},
                                                                    {"side", order_side_str(unified.side)},
                                                                    {"qty", unified.quantity}}));
    const auto resp = broker->place_order(creds, unified);
    invalidate_cache(creds.access_token);
    // Unless the broker clearly refused it, the order may be on its way (a timeout says nothing).
    if (resp.success || resp.error.contains(QLatin1String("timed out"), Qt::CaseInsensitive)) {
        QMutexLocker lock(&cache_mutex_);
        sent_.insert(key, {current, QDateTime::currentMSecsSinceEpoch()});
    }

    SmartOrderResult result;
    result.action_taken = true;
    result.order_id = resp.success ? resp.order_id : QString();
    result.executed_action = unified.side;
    result.executed_quantity = unified.quantity;
    result.message =
        resp.success ? QString("Adjusted position from %1 to %2").arg(current).arg(order.position_size) : resp.error;
    return {resp.success, result, resp.error};
}

} // namespace fincept::trading
