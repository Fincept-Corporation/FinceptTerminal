#include "trading/ExchangeService.h"

#include "core/logging/Logger.h"
#include "storage/repositories/PaperTradingRepository.h"
#include "trading/ExchangeDaemonPool.h"
#include "trading/ExchangeSession.h"
#include "trading/ExchangeSessionManager.h"
#include "trading/OrderMatcher.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"

#include <QPointer>
#include <QtConcurrent/QtConcurrent>

#include <exception>

namespace fincept::trading {

namespace {
const QString kServiceTag = "ExchangeService";

using ExsHolders = QHash<QString, QSet<QString>>; // symbol -> paper accounts with something open in it

/// What the crypto paper accounts have open, by exchange. Worker thread: SQLite reads.
QHash<QString, ExsHolders> exs_open_paper_symbols() {
    const QStringList& exchanges = ExchangeSessionManager::supported_exchange_ids();
    QHash<QString, ExsHolders> open;
    for (const auto& book : pt_list_portfolios()) {
        if (!exchanges.contains(book.exchange))
            continue;
        for (const auto& p : pt_get_positions(book.id))
            open[book.exchange][p.symbol].insert(book.id);
        const auto orders = PaperTradingRepository::instance().get_open_orders(book.id);
        if (orders.is_ok()) {
            for (const auto& o : orders.value())
                open[book.exchange][o.symbol].insert(book.id);
        }
    }
    return open;
}

/// Marks the positions and matches the resting orders in `holders` at prices fetched now. Worker
/// thread: these are SQLite writes.
void exs_price_paper_accounts(ExchangeSession& session, const ExsHolders& holders) {
    for (const auto& ticker : session.fetch_tickers(holders.keys())) {
        const auto it = holders.constFind(ticker.symbol);
        if (it == holders.constEnd() || ticker.last <= 0.0)
            continue;
        PriceData pd;
        pd.last = ticker.last;
        pd.bid = ticker.bid;
        pd.ask = ticker.ask;
        pd.high = ticker.high;
        pd.low = ticker.low;
        pd.volume = ticker.base_volume;
        pd.change = ticker.change;
        pd.change_percent = ticker.percentage;
        pd.timestamp = ticker.timestamp;
        for (const auto& portfolio_id : *it) {
            // A fill books cash at the pair's FX factor (quote asset -> the paper
            // book's currency). Without a real rate (and no factor from one earlier
            // in this run) the pair is marked but not matched on this poll — never
            // filled at 1:1; its orders stay armed for the next poll.
            pt_update_position_price(portfolio_id, ticker.symbol, ticker.last);
            if (PaperMarkService::fill_fx_ready(portfolio_id, ticker.symbol, QStringLiteral("CRYPTO"))) {
                OrderMatcher::instance().check_orders(ticker.symbol, pd, portfolio_id);
                pt_liquidate(portfolio_id, ticker.symbol, ticker.last); // first: a stop past it cannot save more
                OrderMatcher::instance().check_sl_tp_triggers(portfolio_id, ticker.symbol, ticker.last);
            }
        }
    }
}
} // namespace

// ============================================================================
// Singleton
// ============================================================================

ExchangeService& ExchangeService::instance() {
    static ExchangeService s;
    return s;
}

ExchangeService::ExchangeService() {
    feed_timer_ = new QTimer(this);
    connect(feed_timer_, &QTimer::timeout, this, &ExchangeService::poll_prices);

    connect(&ExchangeDaemonPool::instance(), &ExchangeDaemonPool::ready, this, [this]() { emit daemon_ready(); });
}

bool ExchangeService::wait_for_daemon_ready(int timeout_ms) {
    return ExchangeDaemonPool::instance().wait_for_ready(timeout_ms);
}

// ============================================================================
// Price feed of the crypto paper accounts
// ============================================================================

void ExchangeService::start_price_feed(int interval_seconds) {
    feed_timer_->start(interval_seconds * 1000);
    LOG_DEBUG(kServiceTag, QString("Price feed started (interval=%1s)").arg(interval_seconds));
}

void ExchangeService::poll_prices() {
    // Every crypto paper account, not only the one on screen: a position or a resting order
    // stays where it was opened when the user moves on, and after a restart.
    if (listing_)
        return;
    listing_ = true;
    QPointer<ExchangeService> self = this;
    (void)QtConcurrent::run([self]() {
        QHash<QString, ExsHolders> open;
        try {
            open = exs_open_paper_symbols();
        } catch (...) {
            LOG_WARN_RL(kServiceTag, QStringLiteral("paper_books"), 300000,
                        QStringLiteral("The crypto paper accounts could not be read"));
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, open]() {
                if (!self)
                    return;
                self->listing_ = false;
                for (auto it = open.constBegin(); it != open.constEnd(); ++it)
                    self->price_paper_accounts(it.key(), it.value());
            },
            Qt::QueuedConnection);
    });
}

void ExchangeService::price_paper_accounts(const QString& exchange, const QHash<QString, QSet<QString>>& holders) {
    if (polling_.contains(exchange))
        return; // the previous poll still waits for this exchange
    polling_.insert(exchange);
    QPointer<ExchangeService> self = this;
    QPointer<ExchangeSession> session = ExchangeSessionManager::instance().session(exchange);
    (void)QtConcurrent::run([self, session, exchange, holders]() {
        // Whatever happens, the exchange must leave polling_: one left in it would never be
        // priced again.
        try {
            if (session)
                exs_price_paper_accounts(*session, holders);
        } catch (const std::exception& e) {
            LOG_WARN(kServiceTag, logf("Pricing the paper account failed",
                                       {{"exchange", exchange}, {"error", QString::fromUtf8(e.what())}}));
        } catch (...) {
            LOG_WARN(kServiceTag, logf("Pricing the paper account failed", {{"exchange", exchange}}));
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, exchange]() {
                if (self)
                    self->polling_.remove(exchange);
            },
            Qt::QueuedConnection);
    });
}

} // namespace fincept::trading
