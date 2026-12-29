#include "core/HealthMonitor.h"

#include "core/logging/Logger.h"
#include "core/net/NetworkWatch.h"
#include "python/PythonSetupManager.h"
#include "services/connectivity/NetworkMonitor.h"
#include "services/markets/MarketDataService.h"
#include "services/markets/MarketFallback.h"
#include "storage/LocalBackups.h"
#include "trading/AccountManager.h"
#include "ui/formatting/DateFormat.h"

#include <QDateTime>

namespace fincept {

namespace {

constexpr const char* hm_kTag = "Health";
constexpr int hm_kLookEveryMs = 30'000;
constexpr int hm_kGatherMs = 300;

bool hm_same(const QVector<HealthIssue>& a, const QVector<HealthIssue>& b) {
    return a.size() == b.size() && std::equal(a.cbegin(), a.cend(), b.cbegin(), [](const auto& x, const auto& y) {
               return x.id == y.id && x.level == y.level && x.state == y.state && x.title == y.title &&
                      x.detail == y.detail;
           });
}

} // namespace

HealthMonitor& HealthMonitor::instance() {
    static HealthMonitor monitor;
    return monitor;
}

HealthMonitor::HealthMonitor() {
    soon_.setSingleShot(true);
    soon_.setInterval(hm_kGatherMs);
    connect(&soon_, &QTimer::timeout, this, &HealthMonitor::look);
    timer_.setInterval(hm_kLookEveryMs);
    timer_.setTimerType(Qt::VeryCoarseTimer);
    connect(&timer_, &QTimer::timeout, this, &HealthMonitor::look);
    timer_.start();

    const auto soon = [this]() { soon_.start(); };
    connect(&net::NetworkWatch::instance(), &net::NetworkWatch::offline_changed, this, soon);
    auto& market = services::MarketDataService::instance();
    connect(&market, &services::MarketDataService::yahoo_state_changed, this, soon);
    connect(&market.fallback(), &services::MarketFallback::states_changed, this, soon);
    auto& python = python::PythonSetupManager::instance();
    connect(&python, &python::PythonSetupManager::health_changed, this, soon);
    connect(&python, &python::PythonSetupManager::running_changed, this, soon);
    connect(&python, &python::PythonSetupManager::repair_finished, this, soon);
    auto& accounts = trading::AccountManager::instance();
    connect(&accounts, &trading::AccountManager::connection_state_changed, this, soon);
    connect(&accounts, &trading::AccountManager::account_updated, this, soon);
    connect(&accounts, &trading::AccountManager::account_removed, this, soon);
    connect(&LocalBackups::instance(), &LocalBackups::changed, this, soon);
    soon_.start();
}

HealthFacts HealthMonitor::collect() {
    HealthFacts f;
    f.now_ms = QDateTime::currentMSecsSinceEpoch();
    f.offline = services::NetworkMonitor::offline_text();

    auto& market = services::MarketDataService::instance();
    const auto& yahoo = market.yahoo_state();
    f.market_problem = yahoo.problem;
    f.market_limited = yahoo.rate_limited;
    f.market_since_ms = yahoo.since_ms;
    const auto prices = services::MarketDataService::prices_in_use();
    f.prices = prices.count;
    f.old_prices = prices.old;
    f.elsewhere_prices = prices.elsewhere;
    if (prices.oldest_ms > 0) {
        const QDateTime at = QDateTime::fromMSecsSinceEpoch(prices.oldest_ms);
        f.oldest_price = at.date() == QDate::currentDate()
                             ? ui::formatting::time(at)
                             : ui::formatting::date_time(at, ui::formatting::DateStyle::Short);
    }
    f.has_stand_in = !services::MarketDataService::stand_in_brokers().isEmpty();
    for (const auto& s : market.fallback().states()) {
        if (s.id == services::MarketSource::Broker || !s.on || !s.ready)
            continue;
        const auto& info = services::market_source_info(s.id);
        if (s.asked_at.isValid() && s.outcome == services::provider_quotes::Outcome::KeyRefused)
            f.refused_keys.append({QString::fromLatin1(info.name), QString::fromLatin1(info.credential), s.problem});
        else
            f.has_stand_in = true;
    }

    auto& python = python::PythonSetupManager::instance();
    const auto health = python.health();
    f.python_repairing = python.is_repairing();
    f.python_damaged = health.state == python::EnvironmentHealth::State::Damaged;
    f.python_problem = health.problem;

    for (const auto& account : trading::AccountManager::instance().active_accounts()) {
        const bool expired = account.state == trading::ConnectionState::TokenExpired;
        if (expired || account.state == trading::ConnectionState::Error)
            f.brokers.append({account.display_name.isEmpty() ? account.broker_id : account.display_name, expired,
                              account.error_message});
    }
    f.backup_problem = LocalBackups::instance().daily_problem();
    return f;
}

void HealthMonitor::look() {
    soon_.stop();
    facts_ = collect();
    const auto now = HealthRules::issues(facts_);
    if (hm_same(now, issues_))
        return;
    QStringList ids;
    for (const HealthIssue& i : now) // without the names people give their accounts
        ids << i.id.section(QLatin1Char(':'), 0, 0) + QLatin1Char('=') +
                   (i.level == HealthIssue::Level::Problem ? QStringLiteral("problem") : QStringLiteral("note"));
    LOG_INFO(hm_kTag,
             logf("Data health", {{"issues", ids.isEmpty() ? QStringLiteral("none") : ids.join(QLatin1Char(','))}}));
    issues_ = now;
    emit changed();
}

} // namespace fincept
