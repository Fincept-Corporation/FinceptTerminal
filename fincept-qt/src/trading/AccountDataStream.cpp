#include "trading/AccountDataStream.h"

#include "core/logging/Logger.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/HistoricalDataService.h"
#include "trading/OrderWatch.h"
#include "trading/QuoteTime.h"
#include "trading/instruments/ContractWorth.h"
#include "trading/instruments/InstrumentService.h"
#include "trading/websocket/BrokerFeedFactory.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QMetaObject>
#include <QPointer>
#include <QTimeZone>
#include <QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::trading {

namespace {

constexpr const char* ADS_TAG = "AccountDataStream";

constexpr int kAdsPortfolioTickMs = 30'000;
constexpr qint64 kAdsPortfolioMs = 300'000;    // nobody is trading right now
constexpr qint64 kAdsPortfolioAlgoMs = 30'000; // an algo or a paper stop depends on this account
constexpr int kAdsOrderUpdateDelayMs = 400;    // one fill is often announced several times
constexpr int kAdsRefusedPollsBeforeProblem = 3;

qint64 ads_now_ms() {
    return QDateTime::currentMSecsSinceEpoch();
}

QString ads_listing_key(const QString& exchange, const QString& symbol) {
    return exchange + QLatin1Char(':') + symbol;
}

// Chart timeframe -> history look-back window in days (the per-timeframe windows
// the chart has always used), handed to HistoricalDataService.
int ads_candle_lookback_days(const QString& tf) {
    if (tf == "1d" || tf == "D" || tf == "1w" || tf == "W")
        return 3 * 365;
    if (tf == "1h" || tf == "60")
        return 60;
    if (tf == "30m")
        return 45;
    if (tf == "15m")
        return 30;
    if (tf == "5m")
        return 15;
    return 7;
}

MarketDepth ads_best_levels(const BrokerQuote& quote) {
    MarketDepth depth;
    if (quote.bid > 0)
        depth.bids.append({quote.bid, static_cast<int>(quote.bid_size), 0});
    if (quote.ask > 0)
        depth.asks.append({quote.ask, static_cast<int>(quote.ask_size), 0});
    return depth;
}

} // namespace

// ── Construction ────────────────────────────────────────────────────────────

AccountDataStream::AccountDataStream(const QString& account_id, QObject* parent)
    : QObject(parent),
      account_id_(account_id),
      broker_id_(AccountManager::instance().get_account(account_id).broker_id) {
    if (IBroker* broker = BrokerRegistry::instance().get(broker_id_)) {
        const BrokerProfile profile = broker->profile();
        broker_name_ = profile.display_name;
        plan_.set_symbols_per_minute(profile.quotes_per_minute);
    }

    sync_timer_.setSingleShot(true); // calls in one go collapse into one sync
    connect(&sync_timer_, &QTimer::timeout, this, &AccountDataStream::sync_symbols);
    quote_timer_.setInterval(static_cast<int>(QuotePollPlan::kFastMs));
    connect(&quote_timer_, &QTimer::timeout, this, &AccountDataStream::poll_quotes);
    portfolio_timer_.setInterval(kAdsPortfolioTickMs);
    connect(&portfolio_timer_, &QTimer::timeout, this, &AccountDataStream::on_portfolio_timer);
    order_update_timer_.setSingleShot(true);
    order_update_timer_.setInterval(kAdsOrderUpdateDelayMs);
    connect(&order_update_timer_, &QTimer::timeout, this, &AccountDataStream::refresh_portfolio_now);

    // Armed only while a chart request waits behind one that has not answered.
    request_clock_.start();
    candle_gate_timer_.setSingleShot(true);
    connect(&candle_gate_timer_, &QTimer::timeout, this, &AccountDataStream::on_candle_gate_timer);

    auto& names = InstrumentService::instance();
    connect(&names, &InstrumentService::cache_ready, this, [this](const QString& broker_id) {
        if (broker_id != broker_id_ || !running_)
            return;
        unknown_.clear();
        plan_.restart();
        schedule_sync();
    });
    connect(&names, &InstrumentService::refresh_failed, this, [this](const QString& broker_id, const QString& error) {
        if (broker_id == broker_id_ && running_)
            AccountManager::instance().set_market_data_problem(account_id_, error);
    });
}

AccountDataStream::~AccountDataStream() {
    stop();
}

// ── Lifecycle ───────────────────────────────────────────────────────────────

void AccountDataStream::start() {
    if (running_)
        return;
    running_ = true;
    creds_ = {};
    AccountManager::instance().set_market_data_problem(account_id_, {}); // to be found out anew

    InstrumentService::instance().refresh(broker_id_, credentials());
    refresh_names();
    open_feed();
    quote_timer_.start();
    portfolio_timer_.start();
    schedule_sync();
    refresh_portfolio_now();
    LOG_DEBUG(ADS_TAG, QString("Started stream for account %1 (%2)").arg(account_id_, broker_id_));
}

void AccountDataStream::stop() {
    if (!running_)
        return;
    running_ = false;
    for (QTimer* timer : {&sync_timer_, &quote_timer_, &portfolio_timer_, &order_update_timer_, &candle_gate_timer_})
        timer->stop();
    close_feed();
    LOG_DEBUG(ADS_TAG, QString("Stopped stream for account %1").arg(account_id_));
}

void AccountDataStream::pause() {
    visible_ = false;
    schedule_sync();
}

void AccountDataStream::resume() {
    if (visible_)
        return;
    visible_ = true;
    schedule_sync();
}

void AccountDataStream::adopt_subscriptions(const AccountDataStream& previous) {
    consumer_symbols_ = previous.consumer_symbols_;
    consumer_exchanges_ = previous.consumer_exchanges_;
    active_feed_symbols_ = previous.active_feed_symbols_;
    selected_symbol_ = previous.selected_symbol_;
    selected_exchange_ = previous.selected_exchange_;
    visible_ = previous.visible_;
    if (!running_)
        return;
    schedule_sync();

    // The stopped stream drops its late answer: ask again, or the chart would wait for ever.
    if (previous.candle_gate_.outstanding()) {
        const MarketDataKey k = previous.candle_gate_.wanted();
        fetch_candles(k.symbol, k.timeframe);
    }
}

// ── Asking the broker ───────────────────────────────────────────────────────

const BrokerCredentials& AccountDataStream::credentials() {
    // Read once: the store decrypts on every read. DataStreamManager replaces the stream when
    // the login changes. An empty set may only have been unreadable just now.
    if (creds_.api_key.isEmpty())
        creds_ = AccountManager::instance().load_credentials(account_id_);
    return creds_;
}

template <typename Work, typename Done>
bool AccountDataStream::ask_broker(Work work, Done done) {
    IBroker* const broker = BrokerRegistry::instance().get(broker_id_);
    const BrokerCredentials creds = credentials();
    if (!running_ || !broker || creds.api_key.isEmpty())
        return false;
    QPointer<AccountDataStream> self = this;
    (void)QtConcurrent::run([self, broker, creds, work, done]() {
        const auto result = work(*broker, creds);
        QMetaObject::invokeMethod(
            qApp,
            [self, done, result]() {
                if (self && self->running_)
                    done(result);
            },
            Qt::QueuedConnection);
    });
    return true;
}

bool AccountDataStream::check_token_expiry(const QString& error) {
    if (!error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
        return false;
    auto& accounts = AccountManager::instance();
    if (accounts.connection_state(account_id_) != ConnectionState::TokenExpired) {
        LOG_WARN(ADS_TAG, logf("Broker session expired", {{"broker", broker_id_}, {"account", log_mask(account_id_)}}));
        accounts.set_connection_state(account_id_, ConnectionState::TokenExpired,
                                      tr("The broker session has expired."));
        emit token_expired(account_id_);
    }
    return true;
}

void AccountDataStream::note_session_ok() {
    auto& accounts = AccountManager::instance();
    const ConnectionState state = accounts.connection_state(account_id_);
    if (state == ConnectionState::Disconnected || state == ConnectionState::Connecting)
        accounts.set_connection_state(account_id_, ConnectionState::Connected);
}

// ── Portfolio ───────────────────────────────────────────────────────────────

template <typename T, typename Work>
bool AccountDataStream::fetch_channel(const char* channel, T AccountDataStream::*cache,
                                      void (AccountDataStream::*updated)(const QString&, const T&), Work work) {
    const QString name = QString::fromLatin1(channel);
    // An answer under way may predate the order this call is about: ask once more after it.
    if (const auto busy = busy_channels_.find(name); busy != busy_channels_.end()) {
        *busy = true;
        return true;
    }
    const bool asked = ask_broker(work, [this, name, cache, updated](const ApiResponse<T>& r) {
        const bool again = busy_channels_.take(name);
        if (r.success && r.data) {
            note_session_ok();
            this->*cache = *r.data;
            schedule_sync(); // a position says which exchange its symbol means
            emit(this->*updated)(account_id_, this->*cache);
        } else {
            if (!check_token_expiry(r.error))
                LOG_WARN_RL(
                    ADS_TAG, account_id_ + QLatin1Char('|') + name, 60000,
                    logf("Portfolio not refreshed", {{"broker", broker_id_}, {"what", name}, {"error", r.error}}));
            emit channel_failed(account_id_, name,
                                market_data_failure_reason(r.error, tr("%1 did not answer.").arg(broker_name_)));
        }
        if (again)
            refresh_channel(name);
    });
    if (asked)
        busy_channels_.insert(name, false);
    return asked;
}

bool AccountDataStream::refresh_channel(const QString& channel) {
    if (channel == QLatin1String("positions"))
        return fetch_channel("positions", &AccountDataStream::positions_, &AccountDataStream::positions_updated,
                             [](IBroker& b, const BrokerCredentials& c) {
                                 auto positions = b.get_positions(c);
                                 const QString broker_id = b.profile().id;
                                 for (int i = 0; positions.data && i < positions.data->size(); ++i) {
                                     BrokerPosition& p = (*positions.data)[i];
                                     if (p.multiplier <= 0) // the broker does not say what a point is worth
                                         p.multiplier = contract_worth(broker_id, p.exchange, p.symbol).value_or(1);
                                 }
                                 return positions;
                             });
    if (channel == QLatin1String("holdings"))
        return fetch_channel("holdings", &AccountDataStream::holdings_, &AccountDataStream::holdings_updated,
                             [](IBroker& b, const BrokerCredentials& c) { return b.get_holdings(c); });
    if (channel == QLatin1String("orders"))
        return fetch_channel("orders", &AccountDataStream::orders_, &AccountDataStream::orders_updated,
                             [](IBroker& b, const BrokerCredentials& c) { return b.get_orders(c); });
    if (channel == QLatin1String("balance"))
        return fetch_channel("balance", &AccountDataStream::funds_, &AccountDataStream::funds_updated,
                             [](IBroker& b, const BrokerCredentials& c) { return b.get_funds(c); });
    return false;
}

void AccountDataStream::refresh_portfolio_now() {
    portfolio_ms_ = ads_now_ms();
    for (const char* channel : {"positions", "holdings", "orders", "balance"})
        refresh_channel(QString::fromLatin1(channel));
}

void AccountDataStream::on_portfolio_timer() {
    const qint64 now = ads_now_ms();
    if (now - portfolio_ms_ >= (active_feed_symbols_.isEmpty() ? kAdsPortfolioMs : kAdsPortfolioAlgoMs))
        refresh_portfolio_now();
    if (now - names_ms_ >= kAdsPortfolioMs)
        refresh_names();
}

void AccountDataStream::refresh_names() {
    names_ms_ = ads_now_ms();
    InstrumentService::instance().keep_current(broker_id_, credentials()); // a new list every morning
    ask_broker([](IBroker& b, const BrokerCredentials& c) { return b.fetch_account_market_scope(c); },
               [this](const std::optional<AccountMarketScope>& scope) {
                   if (scope)
                       AccountManager::instance().set_account_market_scope(account_id_, *scope);
               });
}

// ── Who wants which prices ──────────────────────────────────────────────────

void AccountDataStream::subscribe_symbols(const QString& consumer_id, const QStringList& symbols,
                                          const QHash<QString, QString>& exchanges) {
    if (consumer_symbols_.value(consumer_id) == symbols && consumer_exchanges_.value(consumer_id) == exchanges)
        return;
    if (symbols.isEmpty()) {
        consumer_symbols_.remove(consumer_id);
        consumer_exchanges_.remove(consumer_id);
    } else {
        consumer_symbols_.insert(consumer_id, symbols);
        consumer_exchanges_.insert(consumer_id, exchanges);
    }
    schedule_sync();
}

void AccountDataStream::unsubscribe_consumer(const QString& consumer_id) {
    active_feed_symbols_.remove(consumer_id);
    subscribe_symbols(consumer_id, {});
}

void AccountDataStream::set_active_feed(const QString& consumer_id, const QStringList& symbols) {
    if (symbols.isEmpty())
        active_feed_symbols_.remove(consumer_id);
    else
        active_feed_symbols_.insert(consumer_id, symbols);
    schedule_sync();
}

void AccountDataStream::set_selected_symbol(const QString& symbol, const QString& exchange) {
    if (selected_symbol_ == symbol && selected_exchange_ == exchange)
        return;
    selected_symbol_ = symbol;
    selected_exchange_ = exchange;
    book_ = Book::Unknown;
    schedule_sync();
}

void AccountDataStream::schedule_sync() {
    if (running_ && !sync_timer_.isActive())
        sync_timer_.start(0);
}

bool AccountDataStream::names_ready() const {
    const auto& names = InstrumentService::instance();
    return !names.has_list(broker_id_) || names.is_loaded(broker_id_);
}

QString AccountDataStream::exchange_meant(const QString& symbol) const {
    if (symbol == selected_symbol_ && !selected_exchange_.isEmpty())
        return selected_exchange_;
    for (const auto& exchanges : consumer_exchanges_) {
        if (const QString exchange = exchanges.value(symbol); !exchange.isEmpty())
            return exchange;
    }
    for (const BrokerPosition& p : positions_) {
        if (p.symbol == symbol && !p.exchange.isEmpty())
            return p.exchange;
    }
    for (const BrokerHolding& h : holdings_) {
        if (h.symbol == symbol && !h.exchange.isEmpty())
            return h.exchange;
    }
    return {};
}

std::optional<Instrument> AccountDataStream::listing_for(const QString& symbol) const {
    const QString exchange = exchange_meant(symbol);
    const auto& names = InstrumentService::instance();
    if (names.has_list(broker_id_))
        return names.resolve(symbol, broker_id_, exchange);
    // Alpaca, IBKR, …: the ticker is all there is.
    Instrument inst;
    inst.symbol = symbol.section(QLatin1Char(':'), -1);
    inst.exchange = symbol.contains(QLatin1Char(':')) ? symbol.section(QLatin1Char(':'), 0, 0) : exchange;
    if (inst.exchange.isEmpty())
        inst.exchange = QStringLiteral("US");
    return inst;
}

QString AccountDataStream::request_name(const QString& symbol) const {
    if (symbol.contains(QLatin1Char(':')) || !InstrumentService::instance().has_list(broker_id_))
        return symbol;
    const std::optional<Instrument> inst = listing_for(symbol);
    return inst ? inst->canonical_topic_id() : symbol;
}

void AccountDataStream::sync_symbols() {
    if (!running_)
        return;

    asked_.clear();
    QHash<QString, qsizetype> place; // symbol → its row in asked_
    const auto add = [&](const QString& symbol, bool fast, bool polled) {
        if (symbol.isEmpty())
            return;
        if (const auto known = place.constFind(symbol); known != place.cend()) {
            asked_[*known].fast |= fast;
            asked_[*known].polled |= polled;
            return;
        }
        place.insert(symbol, asked_.size());
        asked_.append({symbol, std::nullopt, fast, polled});
    };
    add(selected_symbol_, visible_, visible_);
    for (const QStringList& symbols : std::as_const(active_feed_symbols_)) {
        for (const QString& symbol : symbols)
            add(symbol, true, true);
    }
    for (auto it = consumer_symbols_.cbegin(); it != consumer_symbols_.cend(); ++it) {
        const bool looked_at = visible_ || it.key() != QLatin1String(kScreenConsumer);
        for (const QString& symbol : it.value())
            add(symbol, false, looked_at);
    }
    const QSet<QString> asked_for(place.keyBegin(), place.keyEnd());
    plan_.keep_only(asked_for);
    quotes_.removeIf([&asked_for](const auto& it) { return !asked_for.contains(it.key()); });

    spellings_.clear();
    if (!names_ready())
        return; // cache_ready comes back here

    QVector<Instrument> listings;
    std::optional<Instrument> on_screen;
    QStringList newly_unknown;
    for (Asked& a : asked_) {
        a.listing = listing_for(a.symbol);
        if (!a.listing) {
            if (!unknown_.contains(a.symbol))
                newly_unknown.append(a.symbol);
            continue;
        }
        if (a.symbol == selected_symbol_)
            on_screen = a.listing;
        QStringList& spellings = spellings_[ads_listing_key(a.listing->exchange, a.listing->symbol)];
        if (spellings.isEmpty())
            listings.append(*a.listing);
        spellings.append(a.symbol);
    }
    if (feed_) {
        feed_->set_instruments(listings);
        feed_->set_depth_instrument(on_screen);
    }
    for (const QString& symbol : std::as_const(newly_unknown)) {
        unknown_.insert(symbol);
        emit quote_failed(account_id_, symbol, tr("%1 has no instrument called %2.").arg(broker_name_, symbol));
    }
    poll_quotes();
}

// ── Prices ──────────────────────────────────────────────────────────────────

BrokerQuote AccountDataStream::cached_quote(const QString& symbol) const {
    auto it = quotes_.constFind(symbol);
    if (it == quotes_.cend() && names_ready()) { // under another spelling?
        if (const std::optional<Instrument> inst = listing_for(symbol)) {
            const QStringList others = spellings_.value(ads_listing_key(inst->exchange, inst->symbol));
            if (!others.isEmpty())
                it = quotes_.constFind(others.first());
        }
    }
    return it == quotes_.cend() ? BrokerQuote{} : it->quote;
}

void AccountDataStream::poll_quotes() {
    if (quotes_busy_ || !names_ready() ||
        AccountManager::instance().connection_state(account_id_) == ConnectionState::TokenExpired)
        return;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    QHash<QString, bool> moving; // by exchange: working out a session is not free
    const auto market_open = [&moving, &now](const QString& exchange) {
        const auto known = moving.constFind(exchange);
        return known != moving.cend() ? *known : *moving.insert(exchange, broker_prices_move(exchange, now));
    };
    QVector<QuotePollPlan::Want> wanted;
    bool any_open = false;
    for (const Asked& a : std::as_const(asked_)) {
        if (!a.listing)
            continue;
        const bool open = market_open(a.listing->exchange);
        any_open |= open;
        if (a.polled)
            wanted.append({a.symbol, a.fast, open});
    }
    if (any_open && !market_was_open_)
        plan_.restart(); // a new session: yesterday's close, open and range are out of date
    market_was_open_ = any_open;

    poll_book();

    const QStringList due = plan_.due(wanted, live_feed_connected(), now.toMSecsSinceEpoch());
    if (due.isEmpty())
        return;
    QVector<QString> request;
    QHash<QString, QStringList> spellings; // what the broker is asked → who gets the answer
    for (const QString& symbol : due) {
        const QString name = request_name(symbol);
        QStringList& asked_as = spellings[name];
        if (asked_as.isEmpty())
            request.append(name);
        asked_as.append(symbol);
    }

    const qint64 asked_ms = now.toMSecsSinceEpoch();
    quotes_busy_ = ask_broker(
        [request](IBroker& b, const BrokerCredentials& c) { return b.get_quotes(c, request); },
        [this, due, spellings, asked_ms](const ApiResponse<QVector<BrokerQuote>>& r) {
            quotes_busy_ = false;
            const bool ok = r.success && r.data;
            plan_.note_poll(due, ok, ads_now_ms() - asked_ms, ads_now_ms());
            if (!ok) {
                on_quotes_refused(r.error);
                return;
            }
            if (std::exchange(quotes_refused_, 0) >= kAdsRefusedPollsBeforeProblem)
                LOG_INFO(ADS_TAG, logf("The broker quotes prices again", {{"broker", broker_id_}}));
            AccountManager::instance().set_market_data_problem(account_id_, {});
            note_session_ok();
            for (const BrokerQuote& quote : *r.data)
                deliver(spellings.value(quote.symbol), quote, false, asked_ms);
            for (const QString& symbol : due) {
                if (!quotes_.contains(symbol))
                    emit quote_failed(account_id_, symbol, tr("%1 gave no price for %2.").arg(broker_name_, symbol));
            }
        });
}

void AccountDataStream::on_quotes_refused(const QString& error) {
    ++quotes_refused_;
    if (check_token_expiry(error))
        return;
    if (quotes_refused_ == 1)
        LOG_WARN(ADS_TAG, logf("The broker gave no quotes", {{"broker", broker_id_}, {"error", error}}));
    // With the live feed up these polls are only a safety net.
    if (quotes_refused_ >= kAdsRefusedPollsBeforeProblem && !live_feed_connected())
        AccountManager::instance().set_market_data_problem(
            account_id_, market_data_failure_reason(error, tr("%1 did not answer.").arg(broker_name_)));
}

qint64 AccountDataStream::day_start_ms(const QString& exchange, qint64 now_ms) {
    constexpr qint64 kDayMs = 24LL * 3600 * 1000;
    qint64& start = day_start_ms_[exchange];
    if (now_ms - start >= kDayMs)
        start = broker_day_start(exchange, QDateTime::fromMSecsSinceEpoch(now_ms, QTimeZone::UTC)).toMSecsSinceEpoch();
    return start;
}

void AccountDataStream::deliver(const QStringList& spellings, BrokerQuote quote, bool from_feed, qint64 asked_ms) {
    if (!(quote.ltp > 0.0))
        return;
    const qint64 now = ads_now_ms();
    quote.timestamp = normalize_quote_timestamp_ms(quote.timestamp, now);

    // What a source leaves out of a price (Alpaca's stream has no previous close, an LTP call no
    // range) stays known for the day.
    const auto complete = [](BrokerQuote& q, const BrokerQuote& known) {
        const auto keep = [](auto& value, const auto& last) {
            if (value == 0)
                value = last;
        };
        keep(q.open, known.open);
        keep(q.high, known.high);
        keep(q.low, known.low);
        keep(q.close, known.close);
        keep(q.volume, known.volume);
        keep(q.oi, known.oi);
    };
    for (const QString& symbol : spellings) {
        BrokerQuote out = quote;
        qint64 fed_ms = from_feed ? now : 0;
        if (const auto known = quotes_.constFind(symbol); known != quotes_.cend()) {
            // The live feed has spoken since this poll was sent: its price is the newer one.
            const bool overtaken = !from_feed && known->fed_ms > asked_ms;
            if (overtaken)
                out = known->quote;
            if (overtaken || known->received_ms >= day_start_ms(quote.exchange, now))
                complete(out, overtaken ? quote : known->quote);
            fed_ms = std::max(fed_ms, known->fed_ms);
        }
        out.symbol = symbol;
        out.change = out.close > 0 ? out.ltp - out.close : 0.0;
        out.change_pct = out.close > 0 ? out.change / out.close * 100.0 : 0.0;
        quotes_.insert(symbol, {out, now, fed_ms});
        plan_.note_quote(symbol, from_feed, now);
        if (symbol == selected_symbol_ && book_ == Book::QuoteOnly)
            publish_book(symbol, ads_best_levels(out));
        emit quote_updated(account_id_, symbol, out);
    }
}

// ── Live feed ───────────────────────────────────────────────────────────────

bool AccountDataStream::live_feed_connected() const {
    return feed_ && feed_->is_connected();
}

void AccountDataStream::open_feed() {
    bool signed_out = false;
    feed_ = make_broker_feed(broker_id_, credentials(), this, &signed_out);
    if (signed_out) {
        feed_problem_ = tr("The account is not signed in to %1's live feed.").arg(broker_name_);
        LOG_INFO_RL(ADS_TAG, QStringLiteral("feed_login|") + account_id_, 300000,
                    logf("Live feed not opened: the broker session is not signed in",
                         {{"broker", broker_id_}, {"account", log_mask(account_id_)}}));
    }
    if (!feed_)
        return;

    connect(feed_, &BrokerWebSocketBase::tick_received, this, &AccountDataStream::on_feed_tick);
    connect(feed_, &BrokerWebSocketBase::depth_received, this, [this](const MarketDepth& depth) {
        // Some feeds send the book of everything they stream; one is on screen.
        if (!spellings_.value(ads_listing_key(depth.exchange, depth.symbol)).contains(selected_symbol_))
            return;
        book_ = Book::Feed;
        publish_book(selected_symbol_, depth);
    });
    connect(feed_, &BrokerWebSocketBase::trade_received, this, [this](const BrokerTrade& trade) {
        if (!selected_symbol_.isEmpty())
            emit latest_trade_for_symbol(account_id_, selected_symbol_, trade);
    });
    connect(feed_, &BrokerWebSocketBase::order_update_received, &order_update_timer_, qOverload<>(&QTimer::start));
    // Also of an order placed elsewhere: the user is told what became of it.
    connect(feed_, &BrokerWebSocketBase::order_update_received, this,
            [this]() { OrderWatch::instance().watch(account_id_); });
    connect(feed_, &BrokerWebSocketBase::error_occurred, this, &AccountDataStream::on_feed_error);
    connect(feed_, &BrokerWebSocketBase::connected, this, [this]() {
        LOG_INFO(ADS_TAG, logf("Live feed connected", {{"broker", broker_id_}, {"account", log_mask(account_id_)}}));
        feed_problem_.clear();
        quotes_refused_ = 0;
        plan_.restart(); // the feed has yet to show what it delivers
        AccountManager::instance().set_market_data_problem(account_id_, {});
        note_session_ok();
        schedule_sync();
        emit live_feed_changed(account_id_, true);
    });
    connect(feed_, &BrokerWebSocketBase::disconnected, this, [this]() {
        if (feed_problem_.isEmpty()) // one line per outage, however many attempts it takes
            LOG_WARN(ADS_TAG, logf("Live feed down; prices are polled meanwhile",
                                   {{"broker", broker_id_}, {"account", log_mask(account_id_)}}));
        if (feed_problem_.isEmpty())
            feed_problem_ = tr("%1's live feed is disconnected.").arg(broker_name_);
        if (book_ == Book::Feed)
            book_ = Book::Unknown;
        plan_.restart();
        schedule_sync();
        emit live_feed_changed(account_id_, false);
    });
    feed_->open();
}

void AccountDataStream::close_feed() {
    if (!feed_)
        return;
    BrokerWebSocketBase* const feed = std::exchange(feed_, nullptr);
    QObject::disconnect(feed, nullptr, this, nullptr);
    QObject::disconnect(feed, nullptr, &order_update_timer_, nullptr);
    feed->close();
    feed->deleteLater(); // it may be the one that got us here
}

void AccountDataStream::on_feed_tick(const BrokerQuote& quote) {
    deliver(spellings_.value(ads_listing_key(quote.exchange, quote.symbol)), quote, true, 0);
}

void AccountDataStream::on_feed_error(const QString& error) {
    if (check_token_expiry(error) || error == feed_problem_)
        return;
    feed_problem_ = error;
    LOG_WARN_RL(ADS_TAG, QStringLiteral("feed_error|") + account_id_, 60000,
                logf("Live feed error", {{"broker", broker_id_}, {"error", error}}));
}

// ── Order book ──────────────────────────────────────────────────────────────

void AccountDataStream::publish_book(const QString& symbol, const MarketDepth& depth) {
    const auto side = [](const QVector<DepthLevel>& levels, QVector<QPair<double, double>>& out, QVector<int>& orders) {
        bool counted = false;
        for (const DepthLevel& level : levels) {
            if (!(level.price > 0.0))
                continue;
            out.append({level.price, static_cast<double>(level.quantity)});
            orders.append(level.orders);
            counted |= level.orders > 0;
        }
        if (!counted)
            orders.clear();
    };
    QVector<QPair<double, double>> bids, asks;
    QVector<int> bid_orders, ask_orders;
    side(depth.bids, bids, bid_orders);
    side(depth.asks, asks, ask_orders);
    if (bids.isEmpty() && asks.isEmpty())
        return;
    const double spread = bids.isEmpty() || asks.isEmpty() ? 0.0 : asks.first().first - bids.first().first;
    const double spread_pct = bids.isEmpty() ? 0.0 : spread / bids.first().first * 100.0;
    emit orderbook_for_symbol(account_id_, symbol, bids, asks, spread, spread_pct, bid_orders, ask_orders);
}

void AccountDataStream::poll_book() {
    // The feed brings the book along, or each quote carries all there is of it (deliver()).
    if (book_ == Book::Feed || book_ == Book::QuoteOnly || book_busy_ || !visible_ || selected_symbol_.isEmpty())
        return;
    const std::optional<Instrument> inst = listing_for(selected_symbol_);
    if (!inst || !broker_prices_move(inst->exchange, QDateTime::currentDateTimeUtc()))
        return;
    book_busy_ =
        ask_broker([name = inst->symbol, exchange = inst->exchange](
                       IBroker& b, const BrokerCredentials& c) { return b.get_market_depth(c, name, exchange); },
                   [this, symbol = selected_symbol_](const ApiResponse<MarketDepth>& r) {
                       book_busy_ = false;
                       if (symbol != selected_symbol_ || book_ == Book::Feed)
                           return;
                       const bool levels = r.success && r.data && !(r.data->bids.isEmpty() && r.data->asks.isEmpty());
                       book_ = levels ? Book::Rest : Book::QuoteOnly;
                       if (levels)
                           publish_book(symbol, *r.data);
                   });
}

void AccountDataStream::fetch_orderbook(const QString& symbol) {
    if (!names_ready())
        return; // whoever shows a book asks again once the names are there (cache_ready)

    struct Answer {
        MarketDepth depth;
        QString error;
    };
    const std::optional<Instrument> inst = listing_for(symbol);
    const bool asked = ask_broker(
        [name = inst ? inst->symbol : symbol, exchange = inst ? inst->exchange : QString(),
         request = request_name(symbol)](IBroker& b, const BrokerCredentials& c) {
            Answer a;
            const auto depth = b.get_market_depth(c, name, exchange);
            if (depth.success && depth.data)
                a.depth = *depth.data;
            if (!a.depth.bids.isEmpty() || !a.depth.asks.isEmpty())
                return a;
            // No order book call, or an empty answer: the best bid and ask of the quote.
            const auto quotes = b.get_quotes(c, {request});
            if (quotes.success && quotes.data && !quotes.data->isEmpty())
                a.depth = ads_best_levels(quotes.data->first());
            else
                a.error = quotes.error;
            return a;
        },
        [this, symbol](const Answer& a) {
            if (!a.depth.bids.isEmpty() || !a.depth.asks.isEmpty()) {
                publish_book(symbol, a.depth);
                return;
            }
            check_token_expiry(a.error);
            emit orderbook_failed(
                account_id_, symbol,
                market_data_failure_reason(
                    a.error, QCoreApplication::translate("MarketData", "The broker returned no market depth for %1.")
                                 .arg(symbol)));
        });
    if (!asked)
        emit orderbook_failed(account_id_, symbol, market_data_failure_reason(QStringLiteral("No credentials"), {}));
}

// ── Chart history ───────────────────────────────────────────────────────────

void AccountDataStream::fetch_candles(const QString& symbol, const QString& timeframe) {
    // Latest request wins. This used to be a busy flag that silently DROPPED any
    // call made while one was in flight, so a quick symbol/timeframe switch left the
    // chart on the previous request's answer (painted as current) or on nothing.
    const auto ticket = candle_gate_.request({symbol, timeframe}, request_clock_.elapsed());
    if (!ticket) {
        LOG_DEBUG(ADS_TAG, QString("fetch_candles %1/%2 queued behind the request in flight").arg(symbol, timeframe));
        arm_candle_gate_timer();
        return;
    }
    issue_candles(*ticket);
}

void AccountDataStream::issue_candles(const LatestRequestGate::Ticket& ticket) {
    QPointer<AccountDataStream> self = this;
    const quint64 id = ticket.id;
    const MarketDataKey key = ticket.key;
    // Shared HistoricalDataService: broker fetch + symbol resolution + 60 s cache.
    // Its callback runs on the main thread — synchronously for a cache hit or a
    // missing credential — so everything below stays on this object's thread.
    // Yahoo fallback is algo-only, not used here.
    HistoricalDataService::instance().fetch(
        key.symbol, key.timeframe, ads_candle_lookback_days(key.timeframe), broker_id_, account_id_,
        [self, id, key](bool ok, const QVector<BrokerCandle>& candles, const QString& err) {
            if (!self)
                return; // stream destroyed — nothing left to deliver to
            self->on_candles_answer(id, key, ok, candles, err);
        });
}

void AccountDataStream::on_candles_answer(quint64 ticket_id, const MarketDataKey& key, bool ok,
                                          const QVector<BrokerCandle>& candles, const QString& error) {
    if (!ok)
        check_token_expiry(error); // a real verdict on the session even if this answer is stale

    const auto done = candle_gate_.complete(ticket_id, key, request_clock_.elapsed());
    // Stopped = being replaced (restart_stream) or torn down: the successor stream
    // re-issues the request (adopt_subscriptions), so deliver nothing from here.
    if (!running_)
        return;

    if (done.current) {
        if (ok && !candles.isEmpty()) {
            emit candles_for_symbol(account_id_, key.symbol, key.timeframe, candles);
        } else {
            const QString reason = market_data_failure_reason(
                error, QCoreApplication::translate("MarketData", "The broker returned no price history for %1 on the "
                                                                 "%2 timeframe.")
                           .arg(key.symbol, key.timeframe));
            LOG_WARN(
                ADS_TAG,
                logf("Chart history failed",
                     {{"broker", broker_id_}, {"symbol", key.symbol}, {"timeframe", key.timeframe}, {"error", error}}));
            emit candles_failed(account_id_, key.symbol, key.timeframe, reason);
        }
    } else {
        LOG_DEBUG(ADS_TAG, QString("fetch_candles: dropping the stale answer for %1/%2 (now wanted: %3/%4)")
                               .arg(key.symbol, key.timeframe, candle_gate_.wanted().symbol,
                                    candle_gate_.wanted().timeframe));
    }

    if (done.next)
        issue_candles(*done.next);
    arm_candle_gate_timer();
}

void AccountDataStream::arm_candle_gate_timer() {
    const qint64 wait = candle_gate_.ms_until_expiry(request_clock_.elapsed());
    if (wait < 0) {
        candle_gate_timer_.stop();
        return;
    }
    candle_gate_timer_.start(static_cast<int>(qMin<qint64>(wait, LatestRequestGate::kAbandonAfterMs)) + 50);
}

void AccountDataStream::on_candle_gate_timer() {
    // The request in flight has been silent past the gate's abandonment window:
    // stop letting it block the newest one.
    if (const auto ticket = candle_gate_.expire(request_clock_.elapsed())) {
        LOG_WARN(ADS_TAG, logf("Candle request unanswered, sending the newest one anyway",
                               {{"broker", broker_id_},
                                {"waited_ms", static_cast<qint64>(LatestRequestGate::kAbandonAfterMs)},
                                {"symbol", ticket->key.symbol},
                                {"timeframe", ticket->key.timeframe}}));
        issue_candles(*ticket);
    }
    arm_candle_gate_timer();
}

// ── Trades, auctions, calendar, clock ───────────────────────────────────────

void AccountDataStream::fetch_time_sales(const QString& symbol) {
    const bool asked = ask_broker(
        [symbol](IBroker& b, const BrokerCredentials& c) {
            const QString today = QDate::currentDate().toString(Qt::ISODate);
            return b.get_historical_trades_single(c, symbol, today + QStringLiteral("T00:00:00Z"), {}, 500);
        },
        [this, symbol](const ApiResponse<QVector<BrokerTrade>>& r) {
            if (r.success && r.data) {
                emit time_sales_for_symbol(account_id_, symbol, *r.data);
                return;
            }
            check_token_expiry(r.error);
            emit time_sales_failed(
                account_id_, symbol,
                market_data_failure_reason(
                    r.error,
                    QCoreApplication::translate("MarketData", "The broker returned no trades for %1.").arg(symbol)));
        });
    if (!asked)
        emit time_sales_failed(account_id_, symbol, market_data_failure_reason(QStringLiteral("No credentials"), {}));
}

void AccountDataStream::fetch_calendar() {
    ask_broker(
        [](IBroker& b, const BrokerCredentials& c) {
            const QDate today = QDate::currentDate();
            return b.get_calendar(c, today.addDays(-5).toString(Qt::ISODate), today.addDays(30).toString(Qt::ISODate));
        },
        [this](const ApiResponse<QVector<MarketCalendarDay>>& r) {
            if (r.success && r.data)
                emit calendar_fetched(account_id_, *r.data);
        });
}

void AccountDataStream::fetch_clock() {
    ask_broker([](IBroker& b, const BrokerCredentials& c) { return b.get_clock(c); },
               [this](const ApiResponse<MarketClock>& r) {
                   if (r.success && r.data)
                       emit clock_fetched(account_id_, *r.data);
               });
}

void AccountDataStream::fetch_auctions(const QString& symbol) {
    if (symbol.isEmpty())
        return;
    ask_broker(
        [symbol](IBroker& b, const BrokerCredentials& c) {
            // About a week of sessions is enough for the AUCTIONS tab.
            return b.get_historical_auctions_single(c, symbol, QDate::currentDate().addDays(-7).toString(Qt::ISODate),
                                                    {});
        },
        [this, symbol](const ApiResponse<QVector<BrokerAuction>>& r) {
            if (r.success && r.data && !r.data->isEmpty())
                emit auctions_fetched(account_id_, symbol, *r.data);
        });
}

void AccountDataStream::fetch_condition_codes() {
    ask_broker(
        [](IBroker& b, const BrokerCredentials& c) {
            // Published per tape (A = NYSE, B = NYSE American and regional, C = Nasdaq); a code that
            // several tapes use means the same on each.
            QMap<QString, QString> codes;
            for (const char* tape : {"A", "B", "C"}) {
                const auto r = b.get_condition_codes(c, QStringLiteral("trade"), QString::fromLatin1(tape));
                if (!r.success || !r.data)
                    continue;
                for (const auto& e : *r.data) {
                    if (!e.code.isEmpty() && !codes.contains(e.code))
                        codes.insert(e.code, e.description);
                }
            }
            return codes;
        },
        [this](const QMap<QString, QString>& codes) {
            if (!codes.isEmpty())
                emit condition_codes_fetched(account_id_, codes);
        });
}

} // namespace fincept::trading
