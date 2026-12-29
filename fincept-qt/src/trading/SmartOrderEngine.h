#pragma once

#include "BrokerInterface.h"
#include "TradingTypes.h"

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace fincept::trading {

/// The order that brings a position from `current` to `target` (negative = short); nothing when
/// it is already there. Without a position or a target it is the order's own side and quantity.
struct TargetAdjustment {
    OrderSide side = OrderSide::Buy;
    double quantity = 0;
};
inline std::optional<TargetAdjustment> target_adjustment(double current, double target, OrderSide side,
                                                         double quantity) {
    if (current == 0 && target == 0)
        return quantity > 0 ? std::optional(TargetAdjustment{side, quantity}) : std::nullopt;
    const double change = target - current;
    if (std::abs(change) < 1e-9)
        return std::nullopt;
    return TargetAdjustment{change > 0 ? OrderSide::Buy : OrderSide::Sell, std::abs(change)};
}

class SmartOrderEngine {
  public:
    static SmartOrderEngine& instance();

    ApiResponse<SmartOrderResult> execute(IBroker* broker, const BrokerCredentials& creds, const SmartOrder& order);

    void invalidate_cache(const QString& auth_token);
    void clear_all_caches();

  private:
    SmartOrderEngine() = default;

    QMutex* lock_for(const QString& key);

    struct PositionCache {
        QVector<BrokerPosition> positions;
        qint64 fetched_at_ms = 0;
    };

    // Returns the position book, carrying the fetch failure instead of hiding it.
    // A failed read MUST NOT be seen as a flat book: the caller trades a delta
    // against it, so an empty-on-error result would buy the target size on top of
    // a real position (and silently no-op a flatten). Only successful reads are
    // cached — caching an error response would poison every smart order for the
    // rest of the TTL.
    ApiResponse<QVector<BrokerPosition>> get_positions_cached(IBroker* broker, const BrokerCredentials& creds);

    std::unordered_map<std::string, std::unique_ptr<QMutex>> symbol_locks_;
    QMutex lock_registry_mutex_;

    // The position an accepted order was based on, by account, instrument and product
    struct Sent {
        double position = 0;
        qint64 at_ms = 0;
    };

    QHash<QString, PositionCache> position_cache_;
    QHash<QString, Sent> sent_;
    QMutex cache_mutex_;
    static constexpr qint64 CACHE_TTL_MS = 1000;
    static constexpr qint64 kSettleMs = 5000; // how long a broker's book may lag behind an order
};

} // namespace fincept::trading
