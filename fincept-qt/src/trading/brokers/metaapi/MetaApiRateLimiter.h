#pragma once
// MetaApiRateLimiter — the credits MetaApi grants an account: 18,000 an hour and 43,200 in six
// hours (https://metaapi.cloud/docs/client/rateLimiting). An order costs 10 of them, but reading
// the positions once costs 50: a terminal that does so every few seconds would lock itself out
// within the hour, orders included. Candles have an allowance of their own and cost next to nothing.

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QString>

#include <algorithm>

namespace fincept::trading {

namespace metaapi_credits {
inline constexpr double kTrade = 10;
inline constexpr double kRead = 50;
inline constexpr double kHistory = 75;
inline constexpr double kHistoryRow = 0.65;
inline constexpr double kSymbolList = 500;
} // namespace metaapi_credits

class MetaApiRateLimiter {
  public:
    // What can be saved up and what comes in during six hours are the 43,200 together.
    static constexpr double kFull = 7'200;
    static constexpr double kPerSecond = (43'200 - kFull) / (6 * 3'600);
    static constexpr double kTight = 2'400;   // less than this: what is known already is read less often
    static constexpr double kForOrders = 400; // the last ones are for orders alone

    static MetaApiRateLimiter& instance() {
        static MetaApiRateLimiter s;
        return s;
    }

    void spend(const QString& account_id, double credits) {
        QMutexLocker lock(&mutex_);
        level(account_id) -= credits;
    }

    bool may_read(const QString& account_id) {
        QMutexLocker lock(&mutex_);
        return level(account_id) > kForOrders;
    }

    bool tight(const QString& account_id) {
        QMutexLocker lock(&mutex_);
        return level(account_id) < kTight;
    }

    /// MetaApi has refused a request: there was less than was thought.
    void refused(const QString& account_id) {
        QMutexLocker lock(&mutex_);
        double& left = level(account_id);
        left = std::min(left, kForOrders);
    }

  private:
    MetaApiRateLimiter() { clock_.start(); }

    struct Credits {
        double left = kFull;
        qint64 at_ms = 0;
    };

    // As it is now. The caller holds the mutex.
    double& level(const QString& account_id) {
        const qint64 now = clock_.elapsed();
        const auto it = accounts_.find(account_id);
        Credits& credits = it != accounts_.end() ? *it : *accounts_.insert(account_id, {kFull, now});
        credits.left = std::min(kFull, credits.left + double(now - credits.at_ms) / 1000.0 * kPerSecond);
        credits.at_ms = now;
        return credits.left;
    }

    QMutex mutex_;
    QElapsedTimer clock_;
    QHash<QString, Credits> accounts_;
};

} // namespace fincept::trading
