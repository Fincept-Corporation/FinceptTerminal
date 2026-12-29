#include "trading/DataStreamManager.h"

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/BrokerTopic.h"
#include "trading/OrderValidator.h"

#include <QDateTime>
#include <QPointer>
#include <QSet>
#include <QVariant>

namespace fincept::trading {

namespace {
constexpr const char* DSM_TAG = "DataStreamManager";

// Brokers whose tokens expire daily at ~3:00 AM IST: every Indian-region broker.
// Derived from each broker's own profile (region == "IN") rather than a
// hand-maintained list, so newly-added Indian brokers (samco, flattrade, paytm,
// tradejini, icicidirect, …) are covered automatically and can't silently drift
// out of the sweep. International brokers (US/EU regions) are excluded by region.
bool is_daily_expiring_broker(const QString& broker_id) {
    auto* b = BrokerRegistry::instance().get(broker_id);
    return b != nullptr && b->profile().region == QLatin1String("IN");
}

// A currency code as an adapter may report it: 3-5 letters, upper-cased; else empty.
QString dsm_currency_code(const QString& raw) {
    const QString c = raw.trimmed().toUpper();
    if (c.size() < 3 || c.size() > 5)
        return {};
    for (const QChar ch : c)
        if (ch < QLatin1Char('A') || ch > QLatin1Char('Z'))
            return {};
    return c;
}

// The currency a broker reported its funds in: the account-currency field some
// adapters keep in raw_data (Alpaca, MetaApi, TickerAll: "currency"), else the
// broker profile's account currency; empty when neither is known (the risk gate
// then takes the account's currency, the documented fallback).
QString dsm_funds_currency(const QString& account_id, const BrokerFunds& f) {
    for (const char* key : {"currency", "Currency", "base_currency", "baseCurrency"}) {
        const QString c = dsm_currency_code(f.raw_data.value(QLatin1String(key)).toString());
        if (!c.isEmpty())
            return c;
    }
    if (IBroker* b = AccountManager::instance().broker_for(account_id))
        return dsm_currency_code(b->profile().currency);
    return {};
}

// The currency each position row's P&L is in, as far as the adapter tells: the
// row's venue ("LSE", "NASDAQ", "NSE" — core::market venue table), in its major
// unit (brokers report P&L in pounds, not pence). Empty for a venue the table does
// not know (NFO, MCX, FOREX / CFD books, a blank exchange): the funds' currency —
// MetaApi / TickerAll FOREX profit is already in the account's currency.
QStringList dsm_position_pnl_currencies(const QVector<BrokerPosition>& positions) {
    namespace mk = fincept::core::market;
    QStringList out;
    out.reserve(positions.size());
    for (const auto& p : positions) {
        const mk::Venue* v = p.exchange.trimmed().isEmpty() ? nullptr : mk::venue_by_code(p.exchange.trimmed());
        out << ((v && !v->currency.isEmpty()) ? mk::major_currency(v->currency) : QString());
    }
    return out;
}

// Hourly cadence is enough to catch the 3:00 AM IST window without polling
// the clock aggressively.
constexpr int DSM_EXPIRY_CHECK_MS = 60 * 60 * 1000;

// The consumer under which a stream is asked for the symbols of its quote topics.
constexpr const char* DSM_HUB_CONSUMER = "hub";
constexpr qint64 kOldQuoteMs = 10'000;
} // namespace

DataStreamManager& DataStreamManager::instance() {
    static DataStreamManager s;
    return s;
}

DataStreamManager::DataStreamManager() {
    // Daily IST token-expiry sweep (Phase 3 §19). This is an infrastructure
    // cadence timer on a long-lived service singleton (like the DataHub
    // scheduler), not a visibility-driven widget timer, so it runs continuously.
    expiry_check_timer_ = new QTimer(this);
    expiry_check_timer_->setInterval(DSM_EXPIRY_CHECK_MS);
    connect(expiry_check_timer_, &QTimer::timeout, this, &DataStreamManager::check_indian_token_expiry);
    expiry_check_timer_->start();

    hub_symbols_timer_.setSingleShot(true);
    connect(&hub_symbols_timer_, &QTimer::timeout, this, &DataStreamManager::sync_hub_symbols);

    // When an account's token is re-authenticated or silently refreshed, rebuild
    // its live stream so the WebSocket adapter (which captures the token at
    // construction with no setter) reconnects with the fresh token. Without this,
    // a stream started with a now-expired token keeps getting HTTP 401 on
    // resolve/subscribe and never streams ticks. Only rebuild streams that
    // already exist — don't spin up streams for accounts the user hasn't opened.
    connect(&AccountManager::instance(), &AccountManager::credentials_changed, this, [this](const QString& account_id) {
        if (!streams_.contains(account_id))
            return;
        LOG_INFO(DSM_TAG, QString("Credentials changed for %1 — rebuilding stream "
                                  "with fresh token")
                              .arg(account_id));
        restart_stream(account_id);
    });
}

void DataStreamManager::check_indian_token_expiry() {
    // Convert now → IST (UTC+5:30) without needing tz data.
    const QDateTime ist = QDateTime::currentDateTimeUtc().addSecs(5 * 3600 + 30 * 60);
    const int hour = ist.time().hour();
    const int doy = ist.date().dayOfYear();

    // Only act inside the 3:00–3:59 AM IST window, and at most once per IST day.
    if (hour != 3 || doy == last_expiry_check_day_)
        return;
    last_expiry_check_day_ = doy;

    auto& am = AccountManager::instance();
    const auto accounts = am.list_accounts();
    int marked = 0;
    for (const auto& acct : accounts) {
        if (!acct.is_active || acct.trading_mode != "live")
            continue;
        if (!is_daily_expiring_broker(acct.broker_id))
            continue;
        if (am.connection_state(acct.account_id) == ConnectionState::TokenExpired)
            continue;
        am.set_connection_state(acct.account_id, ConnectionState::TokenExpired,
                                QStringLiteral("Daily 3:00 AM IST session expiry"));
        ++marked;
    }
    if (marked > 0)
        LOG_INFO(DSM_TAG, QString("3:00 AM IST sweep: marked %1 Indian account(s) "
                                  "TokenExpired")
                              .arg(marked));
}

// ── Stream lifecycle ────────────────────────────────────────────────────────

AccountDataStream* DataStreamManager::stream_for(const QString& account_id) {
    auto it = streams_.find(account_id);
    if (it != streams_.end())
        return it.value();
    return nullptr;
}

void DataStreamManager::start_stream(const QString& account_id) {
    if (streams_.contains(account_id)) {
        // Already exists — just resume
        streams_[account_id]->resume();
        return;
    }

    // Verify account exists
    if (!AccountManager::instance().has_account(account_id)) {
        LOG_WARN(DSM_TAG, QString("Cannot start stream: account %1 not found").arg(account_id));
        return;
    }

    auto* stream = new AccountDataStream(account_id, this);
    wire_stream_signals(stream);
    set_topic_policies(*stream);
    streams_.insert(account_id, stream);
    stream->start();
    stream->subscribe_symbols(QString::fromLatin1(DSM_HUB_CONSUMER), hub_symbols_.value(account_id));

    LOG_DEBUG(DSM_TAG, QString("Started data stream for account %1").arg(account_id));
}

void DataStreamManager::stop_stream(const QString& account_id) {
    auto it = streams_.find(account_id);
    if (it == streams_.end())
        return;

    it.value()->stop();
    it.value()->deleteLater();
    streams_.erase(it);

    LOG_DEBUG(DSM_TAG, QString("Stopped data stream for account %1").arg(account_id));
}

void DataStreamManager::restart_stream(const QString& account_id) {
    // stop_stream() tears down the old AccountDataStream (and its WebSocket, which
    // caches the access token at construction); start_stream() then rebuilds it so
    // ws_init() reloads the latest credentials from AccountManager. If no stream
    // exists yet, stop_stream() is a no-op and start_stream() creates a fresh one.
    //
    // The old stream's subscriptions (consumer symbol sets, active-feed sets, the
    // selected symbol) live only on that object, so carry them onto the new one —
    // stop_stream() only deleteLater()s, so `previous` stays valid for this call.
    QPointer<AccountDataStream> previous = stream_for(account_id);
    stop_stream(account_id);
    start_stream(account_id);
    if (previous) {
        if (auto* fresh = stream_for(account_id))
            fresh->adopt_subscriptions(*previous);
    }
    emit stream_restarted(account_id);
}

void DataStreamManager::start_all_active() {
    const auto accounts = AccountManager::instance().active_accounts();
    for (const auto& account : accounts) {
        if (!streams_.contains(account.account_id))
            start_stream(account.account_id);
    }
    LOG_DEBUG(DSM_TAG, QString("Started %1 data streams for active accounts").arg(streams_.size()));
}

void DataStreamManager::stop_all() {
    for (auto it = streams_.begin(); it != streams_.end(); ++it) {
        it.value()->stop();
        it.value()->deleteLater();
    }
    streams_.clear();
    LOG_DEBUG(DSM_TAG, "All data streams stopped");
}

void DataStreamManager::pause_all() {
    for (auto* stream : streams_)
        stream->pause();
}

void DataStreamManager::resume_all() {
    for (auto* stream : streams_)
        stream->resume();
}

void DataStreamManager::refresh_portfolio(const QString& account_id) {
    if (auto* s = stream_for(account_id))
        s->refresh_portfolio_now();
}

// ── Query ───────────────────────────────────────────────────────────────────

bool DataStreamManager::has_stream(const QString& account_id) const {
    return streams_.contains(account_id);
}

QStringList DataStreamManager::active_stream_ids() const {
    return QStringList(streams_.keys().begin(), streams_.keys().end());
}

// ── Signal wiring ───────────────────────────────────────────────────────────

void DataStreamManager::wire_stream_signals(AccountDataStream* stream) {
    // Relayed directly: these have no hub topic
    connect(stream, &AccountDataStream::calendar_fetched, this, &DataStreamManager::calendar_fetched);
    connect(stream, &AccountDataStream::clock_fetched, this, &DataStreamManager::clock_fetched);
    connect(stream, &AccountDataStream::live_feed_changed, this, &DataStreamManager::live_feed_changed);
    connect(stream, &AccountDataStream::token_expired, this, &DataStreamManager::token_expired);
    connect(stream, &AccountDataStream::orderbook_for_symbol, this, &DataStreamManager::orderbook_for_symbol);
    connect(stream, &AccountDataStream::time_sales_for_symbol, this, &DataStreamManager::time_sales_for_symbol);
    connect(stream, &AccountDataStream::latest_trade_for_symbol, this, &DataStreamManager::latest_trade_for_symbol);
    connect(stream, &AccountDataStream::auctions_fetched, this, &DataStreamManager::auctions_fetched);
    connect(stream, &AccountDataStream::condition_codes_fetched, this, &DataStreamManager::condition_codes_fetched);
    connect(stream, &AccountDataStream::candles_for_symbol, this, &DataStreamManager::candles_for_symbol);
    connect(stream, &AccountDataStream::candles_failed, this, &DataStreamManager::candles_failed);
    connect(stream, &AccountDataStream::orderbook_failed, this, &DataStreamManager::orderbook_failed);
    connect(stream, &AccountDataStream::time_sales_failed, this, &DataStreamManager::time_sales_failed);

    // Thread-safe mirror for the pre-trade risk gate. Orders are placed from executor
    // threads, where these GUI-thread caches must not be read; OrderValidator keeps
    // a mutex-guarded copy of funds / positions / last prices per account.
    // Each with the currency the broker reported it in, so the gate never assumes the
    // broker profile's currency for funds, nor the account's for every position's P&L.
    connect(stream, &AccountDataStream::funds_updated, this, [](const QString& account_id, const BrokerFunds& f) {
        OrderValidator::note_funds(account_id, f.available_balance, dsm_funds_currency(account_id, f));
    });
    connect(stream, &AccountDataStream::positions_updated, this,
            [](const QString& account_id, QVector<BrokerPosition> positions) {
                // The gate compares products; some words mean another one at another broker.
                if (const IBroker* broker = AccountManager::instance().broker_for(account_id)) {
                    for (BrokerPosition& p : positions) {
                        if (!p.product_type.isEmpty())
                            p.product_type = product_to_broker_str(broker->product_from_wire(p.product_type));
                    }
                }
                OrderValidator::note_positions(account_id, positions, dsm_position_pnl_currencies(positions));
            });
    connect(stream, &AccountDataStream::holdings_updated, this, &OrderValidator::note_holdings);
    connect(stream, &AccountDataStream::quote_updated, this,
            [](const QString& account_id, const QString&, const BrokerQuote& q) {
                OrderValidator::note_quote(account_id, q);
            });

    // The same data on hub topics: broker:<id>:<account>:<channel>. The handlers do
    // nothing until ensure_registered_with_hub() has run.
    connect(stream, &AccountDataStream::positions_updated, this, &DataStreamManager::on_positions_for_hub);
    connect(stream, &AccountDataStream::holdings_updated, this, &DataStreamManager::on_holdings_for_hub);
    connect(stream, &AccountDataStream::orders_updated, this, &DataStreamManager::on_orders_for_hub);
    connect(stream, &AccountDataStream::funds_updated, this, &DataStreamManager::on_funds_for_hub);
    connect(stream, &AccountDataStream::quote_updated, this, &DataStreamManager::on_quote_for_hub);
    connect(stream, &AccountDataStream::channel_failed, this, &DataStreamManager::on_channel_failed);
    connect(stream, &AccountDataStream::quote_failed, this,
            [this](const QString& account_id, const QString& symbol, const QString& reason) {
                on_channel_failed(account_id, QStringLiteral("quote:") + symbol, reason);
            });
}

// ── DataHub producer wiring ─────────────────────────────────────────────────
//
// DataStreamManager is the single Producer for all broker:* topics.

QStringList DataStreamManager::topic_patterns() const {
    return {QStringLiteral("broker:*")};
}

void DataStreamManager::refresh(const QStringList& topics) {
    // broker:<broker_id>:<account_id>:<channel>[:<symbol>], on the main thread. A stream
    // asked again while it is still waiting for the broker answers once.
    auto& hub = fincept::datahub::DataHub::instance();
    for (const auto& topic : topics) {
        const QString account_id = topic.section(QLatin1Char(':'), 2, 2);
        const QString channel = topic.section(QLatin1Char(':'), 3, 3);
        if (!stream_for(account_id) && AccountManager::instance().has_account(account_id))
            start_stream(account_id); // someone looks at an account no screen has opened yet
        AccountDataStream* const stream = stream_for(account_id);
        if (!stream) {
            hub.publish_error(topic, tr("This broker account no longer exists."));
            continue;
        }
        if (channel == QLatin1String("quote")) {
            // The stream delivers these by itself (on_quote_topic). What it has already will do.
            const BrokerQuote known = stream->cached_quote(topic.section(QLatin1Char(':'), 4));
            if (known.ltp > 0)
                hub.publish(topic, QVariant::fromValue(known));
        } else if (!stream->refresh_channel(channel)) {
            hub.publish_error(topic, tr("The account is not signed in to its broker."));
        }
    }
}

int DataStreamManager::max_requests_per_sec() const {
    // Aggregate cap across all brokers; per-broker caps are already
    // enforced by each BrokerInterface::get_* implementation.
    return 5;
}

void DataStreamManager::ensure_registered_with_hub() {
    if (hub_registered_)
        return;
    hub_registered_ = true;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);
    connect(&hub, &fincept::datahub::DataHub::topic_active, this,
            [this](const QString& topic) { on_quote_topic(topic, true); });
    connect(&hub, &fincept::datahub::DataHub::topic_idle, this,
            [this](const QString& topic) { on_quote_topic(topic, false); });
    for (const auto* stream : std::as_const(streams_))
        set_topic_policies(*stream);
    LOG_DEBUG(DSM_TAG, "Registered with DataHub (broker:*)");
}

void DataStreamManager::set_topic_policies(const AccountDataStream& stream) {
    if (!hub_registered_)
        return;
    // ICICI counts every call against a daily allowance that its orders need too.
    const IBroker* const broker = BrokerRegistry::instance().get(stream.broker_id());
    const bool rationed = broker && broker->profile().quotes_per_minute > 0;

    auto& hub = fincept::datahub::DataHub::instance();
    const auto topic = [&stream](const char* channel) {
        return broker_topic(stream.broker_id(), stream.account_id(), QString::fromLatin1(channel));
    };
    fincept::datahub::TopicPolicy moving; // what a trader watches after an order
    moving.ttl_ms = rationed ? 60'000 : 5'000;
    moving.min_interval_ms = rationed ? 30'000 : 3'000;
    hub.set_policy(topic("positions"), moving);
    hub.set_policy(topic("orders"), moving);

    fincept::datahub::TopicPolicy slow;
    slow.ttl_ms = rationed ? 300'000 : 30'000;
    slow.min_interval_ms = rationed ? 60'000 : 10'000;
    hub.set_policy(topic("holdings"), slow);
    hub.set_policy(topic("balance"), slow);

    fincept::datahub::TopicPolicy pushed; // by the stream, live or polled
    pushed.push_only = true;
    hub.set_policy_pattern(topic("quote") + QStringLiteral(":*"), pushed);
}

void DataStreamManager::on_quote_topic(const QString& topic, bool active) {
    if (!topic.startsWith(QLatin1String("broker:")) || topic.section(QLatin1Char(':'), 3, 3) != QLatin1String("quote"))
        return;
    QStringList& symbols = hub_symbols_[topic.section(QLatin1Char(':'), 2, 2)];
    const QString symbol = topic.section(QLatin1Char(':'), 4);
    symbols.removeAll(symbol);
    if (active)
        symbols.append(symbol);
    if (!hub_symbols_timer_.isActive())
        hub_symbols_timer_.start(0);
}

void DataStreamManager::sync_hub_symbols() {
    for (auto it = hub_symbols_.cbegin(); it != hub_symbols_.cend(); ++it) {
        if (!it->isEmpty() && !has_stream(it.key()) && AccountManager::instance().has_account(it.key()))
            start_stream(it.key());
        if (auto* stream = stream_for(it.key()))
            stream->subscribe_symbols(QString::fromLatin1(DSM_HUB_CONSUMER), it.value());
    }
    hub_symbols_.removeIf([](const auto& it) { return it->isEmpty(); });
}

// ── Hub publishers ──────────────────────────────────────────────────────────

void DataStreamManager::on_channel_failed(const QString& account_id, const QString& channel, const QString& reason) {
    auto* stream = stream_for(account_id);
    if (hub_registered_ && stream)
        fincept::datahub::DataHub::instance().publish_error(broker_topic(stream->broker_id(), account_id, channel),
                                                            reason);
}

void DataStreamManager::on_positions_for_hub(const QString& account_id, const QVector<BrokerPosition>& positions) {
    if (!hub_registered_)
        return;
    auto* stream = stream_for(account_id);
    if (!stream)
        return;
    const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("positions"));
    fincept::datahub::DataHub::instance().publish(topic, QVariant::fromValue(positions));
}

void DataStreamManager::on_holdings_for_hub(const QString& account_id, const QVector<BrokerHolding>& holdings) {
    if (!hub_registered_)
        return;
    auto* stream = stream_for(account_id);
    if (!stream)
        return;
    const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("holdings"));
    fincept::datahub::DataHub::instance().publish(topic, QVariant::fromValue(holdings));
}

void DataStreamManager::on_orders_for_hub(const QString& account_id, const QVector<BrokerOrderInfo>& orders) {
    if (!hub_registered_)
        return;
    auto* stream = stream_for(account_id);
    if (!stream)
        return;
    const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("orders"));
    fincept::datahub::DataHub::instance().publish(topic, QVariant::fromValue(orders));
}

void DataStreamManager::on_funds_for_hub(const QString& account_id, const BrokerFunds& funds) {
    if (!hub_registered_)
        return;
    auto* stream = stream_for(account_id);
    if (!stream)
        return;
    const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("balance"));
    fincept::datahub::DataHub::instance().publish(topic, QVariant::fromValue(funds));
}

void DataStreamManager::on_quote_for_hub(const QString& account_id, const QString& symbol, const BrokerQuote& quote) {
    if (!hub_registered_)
        return;
    auto* stream = stream_for(account_id);
    if (!stream)
        return;
    const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("quote"), symbol);
    fincept::datahub::DataHub::instance().publish(topic, QVariant::fromValue(quote));
}

// ── Shared quote feed (Stage 2) ─────────────────────────────────────────────

void DataStreamManager::open_quote_feed(QObject* owner, const QString& consumer_id, const QString& account_id,
                                        const QString& symbol, std::function<void(const BrokerQuote&)> cb,
                                        const QString& exchange) {
    // This singleton + DataHub live on the main thread; callers (DeploymentRunner)
    // run on the algo engine thread. Marshal all stream/DataHub mutation here.
    QPointer<QObject> guard(owner);
    const QString asked = exchange.isEmpty() || symbol.contains(QLatin1Char(':'))
                              ? symbol
                              : exchange.toUpper() + QLatin1Char(':') + symbol;
    QMetaObject::invokeMethod(
        this,
        [this, guard, consumer_id, account_id, symbol, asked, cb]() {
            if (!guard)
                return;
            ensure_registered_with_hub();
            if (!has_stream(account_id))
                start_stream(account_id);
            auto* stream = stream_for(account_id);
            if (!stream) {
                LOG_WARN(DSM_TAG, logf("Quote feed could not be opened: the account has no data stream",
                                       {{"consumer", consumer_id}, {"symbol", symbol}, {"account", log_mask(account_id)}}));
                return;
            }
            // Seconds old at most, also without a live feed and with no screen open.
            stream->set_active_feed(consumer_id, {asked});

            // Each feed has a subscriber of its own: two for the same symbol may have one owner, and
            // the one that closes must not silence the other. It replaces an earlier feed of this consumer.
            delete quote_feeds_.take(consumer_id);
            auto* subscriber = new QObject(this);
            quote_feeds_.insert(consumer_id, subscriber);
            connect(guard, &QObject::destroyed, subscriber, // while it is still this feed
                    [this, consumer_id, account_id]() { close_quote_feed(consumer_id, account_id); });

            const QString topic = broker_topic(stream->broker_id(), account_id, QStringLiteral("quote"), asked);
            auto& hub = fincept::datahub::DataHub::instance();
            // DataHub fans out on the MAIN thread; marshal each quote to the owner's
            // (engine) thread before invoking cb so on_tick_data runs there.
            hub.subscribe<BrokerQuote>(subscriber, topic, [&hub, topic, guard, cb, symbol](BrokerQuote q) {
                // A new subscriber is handed the last value first, however old. Orders follow from these
                // quotes: yesterday's price is none.
                if (!guard || QDateTime::currentMSecsSinceEpoch() - hub.last_publish_ms(topic) > kOldQuoteMs)
                    return;
                q.symbol = symbol;
                QMetaObject::invokeMethod(
                    guard,
                    [guard, cb, q]() {
                        if (guard)
                            cb(q);
                    },
                    Qt::QueuedConnection);
            });
            LOG_DEBUG(DSM_TAG,
                      QString("Opened quote feed '%1' for %2 on account %3").arg(consumer_id, symbol, account_id));
        },
        Qt::QueuedConnection);
}

void DataStreamManager::close_quote_feed(const QString& consumer_id, const QString& account_id) {
    QMetaObject::invokeMethod(
        this,
        [this, consumer_id, account_id]() {
            delete quote_feeds_.take(consumer_id); // which ends its subscription
            if (auto* stream = stream_for(account_id))
                stream->set_active_feed(consumer_id, {});
        },
        Qt::QueuedConnection);
}

} // namespace fincept::trading
