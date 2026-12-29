// src/algo_engine/PublicQuoteFeed.cpp
#include "algo_engine/PublicQuoteFeed.h"

#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "services/markets/MarketDataService.h"
#include "trading/PaperTrading.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>
#include <QPointer>

#include <cmath>
#include <utility>

namespace fincept::algo {

namespace {

fincept::trading::BrokerQuote public_feed_quote(const fincept::services::QuoteData& q,
                                                const fincept::core::market::Venue* venue, qint64 now_ms) {
    fincept::trading::BrokerQuote out;
    out.symbol = q.symbol;
    out.ltp = q.price;
    out.high = q.high;
    out.low = q.low;
    out.change = q.change;
    out.change_pct = q.change_pct;
    // A coin's figure is that of the last 24 hours: it also falls, and says nothing about a bar.
    // Bars without it get their volume from the price history (DeploymentRunner::refine_bars).
    out.volume = venue && venue->is_24x7() ? 0.0 : q.volume;
    out.timestamp = q.market_time > 0 ? q.market_time * 1000 : now_ms;
    return out;
}

} // namespace

PublicQuoteFeed& PublicQuoteFeed::instance() {
    // Deployments start on the engine thread; the hub's subscribers live on the GUI thread.
    static PublicQuoteFeed* feed = []() {
        auto* f = new PublicQuoteFeed;
        if (auto* app = QCoreApplication::instance())
            f->moveToThread(app->thread());
        return f;
    }();
    return *feed;
}

void PublicQuoteFeed::open(QObject* owner, const QString& consumer_id, const QString& yahoo_symbol,
                           std::function<void(const fincept::trading::BrokerQuote&)> cb) {
    QPointer<QObject> guard(owner);
    QMetaObject::invokeMethod(
        this,
        [this, guard, consumer_id, yahoo_symbol, cb = std::move(cb)]() {
            if (!guard)
                return;
            delete feeds_.take(consumer_id);
            auto* subscriber = new QObject(this);
            feeds_.insert(consumer_id, subscriber);
            connect(guard, &QObject::destroyed, subscriber, [this, consumer_id]() { close(consumer_id); });

            const QString topic = services::MarketDataService::quote_topic(yahoo_symbol);
            auto& hub = datahub::DataHub::instance();
            const auto* venue = core::market::venue_for_symbol(yahoo_symbol);
            hub.subscribe(subscriber, topic, [topic, guard, cb, venue](const QVariant& v) {
                if (!guard || !v.canConvert<services::QuoteData>())
                    return;
                const auto q = v.value<services::QuoteData>();
                if (q.stale || !std::isfinite(q.price) || !(q.price > 0))
                    return; // from before the provider stopped answering
                const qint64 now = QDateTime::currentMSecsSinceEpoch();
                const qint64 fetched = services::MarketDataService::quote_fetched_ms(
                    q, datahub::DataHub::instance().last_publish_ms(topic));
                // The hub hands a new subscriber the last value it has. While the exchange trades,
                // one from minutes ago is no price to act on.
                const bool session_open =
                    !venue || core::market::session_status(*venue, QDateTime::currentDateTimeUtc()).state ==
                                  core::market::SessionState::Open;
                if (session_open && fetched > 0 && now - fetched > fincept::trading::kPtDelayedQuoteMaxAgeMs)
                    return;
                QMetaObject::invokeMethod(
                    guard,
                    [guard, cb, quote = public_feed_quote(q, venue, now)]() {
                        if (guard)
                            cb(quote);
                    },
                    Qt::QueuedConnection);
            });
            hub.request(topic);
            LOG_DEBUG("AlgoEngine", QString("Public quote feed '%1' opened for %2").arg(consumer_id, yahoo_symbol));
        },
        Qt::QueuedConnection);
}

void PublicQuoteFeed::close(const QString& consumer_id) {
    QMetaObject::invokeMethod(this, [this, consumer_id]() { delete feeds_.take(consumer_id); }, Qt::QueuedConnection);
}

} // namespace fincept::algo
