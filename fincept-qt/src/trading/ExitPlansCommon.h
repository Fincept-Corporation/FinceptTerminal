#pragma once
// What the parts of ExitPlans share (ExitPlans.h). Not for anybody else.

#include "core/market/MarketSessions.h"
#include "services/notifications/NotificationService.h"
#include "trading/AccountManager.h"
#include "trading/ExitPlans.h"
#include "ui/formatting/NumberFormat.h"

namespace fincept::trading {

inline constexpr const char* kExitPlansTag = "ExitPlans";
inline constexpr double kNoQuantity = 1e-9;    // less than anybody trades
inline constexpr qint64 kClockSkewMs = 60'000; // between this computer and a broker

inline bool exit_account_live(const QString& account_id) {
    return AccountManager::instance().get_account(account_id).trading_mode != QLatin1String("paper");
}

/// Any thread.
inline void exit_notify(const QString& title, const QString& text, notifications::NotifLevel level) {
    notifications::NotificationRequest request;
    request.title = title;
    request.message = text;
    request.level = level;
    request.trigger = notifications::NotifTrigger::OrderFill;
    notifications::NotificationService::instance().send(request);
}

inline QString exit_words(const ExitPlan& plan) {
    namespace fmt = fincept::ui::formatting;
    QStringList levels;
    if (plan.stop > 0)
        levels << (plan.trail > 0 ? ExitPlans::tr("stop %1, following the price at %2")
                                        .arg(fmt::price(plan.stop), fmt::price(plan.trail))
                                  : ExitPlans::tr("stop %1").arg(fmt::price(plan.stop)));
    if (plan.target > 0)
        levels << ExitPlans::tr("target %1").arg(fmt::price(plan.target));
    return levels.join(QStringLiteral(" · "));
}

inline bool exit_market_open(const ExitPlan& plan, const QDateTime& now) {
    namespace mk = fincept::core::market;
    const mk::Venue* venue = mk::venue_by_code(plan.exchange);
    return !venue || mk::session_status(*venue, now).state == mk::SessionState::Open;
}

/// Plans of the same key protect the same position.
inline QString exit_position_key(const QString& symbol, const QString& exchange, const QString& product) {
    return exchange.toUpper() + QLatin1Char(':') + symbol.toUpper() + QLatin1Char('|') +
           (product.isEmpty() ? QString()
                              : QString::fromLatin1(product_to_broker_str(product_from_broker_str(product))));
}
inline QString exit_position_key(const ExitPlan& plan) {
    return exit_position_key(plan.symbol, plan.exchange, plan.product);
}

inline bool exits_at_work(const ExitPlan& plan) {
    return plan.covered > kNoQuantity && (plan.state == ExitState::Active || plan.state == ExitState::Taking);
}

} // namespace fincept::trading
