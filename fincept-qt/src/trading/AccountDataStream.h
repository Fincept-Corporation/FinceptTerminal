#pragma once
// AccountDataStream — everything one broker account sends us.
//
//   prices      the broker's live feed (BrokerWebSocketBase) where there is one, and REST for what
//               it leaves out or while it is down (QuotePollPlan.h)
//   portfolio   positions, holdings, orders, funds: when asked, when the broker announces an order
//               update, and every few minutes anyway
//   on demand   chart history, order book, trades, auctions, calendar, clock
//
// Consumers name symbols as they like ("RELIANCE", "NFO:NIFTY28MAR2422000CE", the broker's own
// spelling); each gets its prices under exactly the string it asked with.
//
// Main thread only. Broker calls run on worker threads and answer here.

#include "trading/BrokerAccount.h"
#include "trading/MarketDataRequests.h"
#include "trading/QuotePollPlan.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

#include <optional>

namespace fincept::trading {

class BrokerWebSocketBase;

class AccountDataStream : public QObject {
    Q_OBJECT
  public:
    explicit AccountDataStream(const QString& account_id, QObject* parent = nullptr);
    ~AccountDataStream() override;

    QString account_id() const { return account_id_; }
    QString broker_id() const { return broker_id_; }

    // --- Lifecycle ---
    void start();
    void stop();
    /// The trading screen is hidden (shown again): what only the screen asked for is no longer
    /// polled. The live feed, the portfolio and every other consumer carry on.
    void pause();
    void resume();
    bool is_running() const { return running_; }

    /// The broker's live feed is signed in and connected. False for a broker without one, whose
    /// prices are polled instead.
    bool live_feed_connected() const;
    /// Why the live feed is down, in the broker's words; empty when it is up or there is none.
    QString live_feed_problem() const { return feed_problem_; }

    /// Fetch positions, holdings, orders and funds now.
    void refresh_portfolio_now();
    /// Fetch one of them: "positions" | "holdings" | "orders" | "balance". False for another
    /// name, or when the account cannot be asked (not signed in).
    bool refresh_channel(const QString& channel);

    /// Take over what `previous` was asked for: its consumers' symbols, the selected symbol and a
    /// chart request it had not answered. DataStreamManager::restart_stream() replaces a stream
    /// whenever the account's login changes, and its consumers do not ask again.
    void adopt_subscriptions(const AccountDataStream& previous);

    // --- Prices ---
    /// Consumers that belong to the trading screen (see pause()).
    static constexpr const char* kScreenConsumer = "equity:watchlist";

    /// `consumer_id` ("equity:watchlist", "algo:<id>", …) wants prices for exactly `symbols` from
    /// now on; an empty list releases them. `exchanges` says which listing a bare name means
    /// ("RELIANCE" → "BSE"); a prefix in the name wins over it. Without either, the account's own
    /// position or holding decides, then NSE before BSE.
    void subscribe_symbols(const QString& consumer_id, const QStringList& symbols,
                           const QHash<QString, QString>& exchanges = {});
    void unsubscribe_consumer(const QString& consumer_id);
    /// These of `consumer_id`'s symbols must be no more than seconds old even without a live feed
    /// (algos, paper stops). An empty list ends that.
    void set_active_feed(const QString& consumer_id, const QStringList& symbols);
    /// The symbol on screen: first in line for prices, and the one whose order book is streamed.
    void set_selected_symbol(const QString& symbol, const QString& exchange);
    QString selected_symbol() const { return selected_symbol_; }

    /// The last price seen for `symbol`, in any spelling. ltp 0 = none yet.
    BrokerQuote cached_quote(const QString& symbol) const;

    // --- On demand ---
    // Chart history, "latest request wins": every call is honoured (a call made while one is in
    // flight is queued, the newest replacing any older queued one), and only the answer for the
    // NEWEST request is emitted: candles_for_symbol or candles_failed.
    void fetch_candles(const QString& symbol, const QString& timeframe);
    // orderbook_for_symbol, or orderbook_failed. Only what the broker quotes: levels it does not
    // give are not made up.
    void fetch_orderbook(const QString& symbol);
    void fetch_time_sales(const QString& symbol);
    void fetch_calendar();
    void fetch_clock();
    // Brokers that have them (Alpaca); silent for the others.
    void fetch_auctions(const QString& symbol);
    void fetch_condition_codes();

    // --- Last known portfolio ---
    QVector<BrokerPosition> cached_positions() const { return positions_; }
    QVector<BrokerHolding> cached_holdings() const { return holdings_; }
    QVector<BrokerOrderInfo> cached_orders() const { return orders_; }
    BrokerFunds cached_funds() const { return funds_; }

  signals:
    /// A price for `symbol`, a string some consumer asked with (`quote.symbol` is the same one).
    /// ltp > 0; timestamp in epoch ms; close = the previous session's close, 0 = not known, and
    /// change / change_pct are 0 then too.
    void quote_updated(const QString& account_id, const QString& symbol, const BrokerQuote& quote);
    /// No price can be had for `symbol`; `reason` is user-readable.
    void quote_failed(const QString& account_id, const QString& symbol, const QString& reason);
    void live_feed_changed(const QString& account_id, bool connected);

    void positions_updated(const QString& account_id, const QVector<BrokerPosition>& positions);
    void holdings_updated(const QString& account_id, const QVector<BrokerHolding>& holdings);
    void orders_updated(const QString& account_id, const QVector<BrokerOrderInfo>& orders);
    void funds_updated(const QString& account_id, const BrokerFunds& funds);
    /// A fetch of `channel` (see refresh_channel) failed; the cached value stands.
    void channel_failed(const QString& account_id, const QString& channel, const QString& reason);
    void token_expired(const QString& account_id);

    // Answers of the on-demand calls, tagged with the symbol (and timeframe) they are for: drop
    // the ones that are no longer selected.
    void candles_for_symbol(const QString& account_id, const QString& symbol, const QString& timeframe,
                            const QVector<BrokerCandle>& candles);
    void candles_failed(const QString& account_id, const QString& symbol, const QString& timeframe,
                        const QString& reason);
    void orderbook_for_symbol(const QString& account_id, const QString& symbol,
                              const QVector<QPair<double, double>>& bids, const QVector<QPair<double, double>>& asks,
                              double spread, double spread_pct, const QVector<int>& bid_orders,
                              const QVector<int>& ask_orders);
    void orderbook_failed(const QString& account_id, const QString& symbol, const QString& reason);
    void time_sales_for_symbol(const QString& account_id, const QString& symbol, const QVector<BrokerTrade>& trades);
    void time_sales_failed(const QString& account_id, const QString& symbol, const QString& reason);
    /// One live trade of the selected symbol (feeds that stream them: Alpaca).
    void latest_trade_for_symbol(const QString& account_id, const QString& symbol, const BrokerTrade& trade);
    void calendar_fetched(const QString& account_id, const QVector<MarketCalendarDay>& days);
    void clock_fetched(const QString& account_id, const MarketClock& clock);
    void auctions_fetched(const QString& account_id, const QString& symbol, const QVector<BrokerAuction>& auctions);
    /// Condition code → description (EquityBottomPanel::set_condition_codes).
    void condition_codes_fetched(const QString& account_id, const QMap<QString, QString>& codes);

  private:
    // --- Asking the broker ---
    /// `work(broker, creds)` on a worker thread, then `done(result)` here, unless the stream was
    /// stopped meanwhile. False (and nothing happens) when there is no login to ask with.
    template <typename Work, typename Done>
    bool ask_broker(Work work, Done done);
    const BrokerCredentials& credentials();
    /// Handles an expired login ("[TOKEN_EXPIRED] …"); false for any other error.
    bool check_token_expiry(const QString& error);
    /// The broker answered: the login works.
    void note_session_ok();

    // --- Portfolio ---
    template <typename T, typename Work>
    bool fetch_channel(const char* channel, T AccountDataStream::*cache,
                       void (AccountDataStream::*updated)(const QString&, const T&), Work work);
    void on_portfolio_timer();
    /// What can be traded: the broker's instrument list, the markets of this account.
    void refresh_names();

    // --- Symbols and prices ---
    struct Asked {
        QString symbol;                    // as a consumer spells it
        std::optional<Instrument> listing; // what it means; none = the broker does not know it
        bool fast = false;                 // must be seconds old
        bool polled = true;                // someone is looking
    };
    bool names_ready() const;
    QString exchange_meant(const QString& symbol) const;
    std::optional<Instrument> listing_for(const QString& symbol) const;
    /// What to call `symbol` in a REST request.
    QString request_name(const QString& symbol) const;
    void schedule_sync();
    void sync_symbols();
    void poll_quotes();
    void on_quotes_refused(const QString& error);
    void deliver(const QStringList& spellings, BrokerQuote quote, bool from_feed, qint64 asked_ms);
    qint64 day_start_ms(const QString& exchange, qint64 now_ms);

    // --- Live feed ---
    void open_feed();
    void close_feed();
    void on_feed_tick(const BrokerQuote& quote);
    void on_feed_error(const QString& error);

    // --- Order book ---
    void publish_book(const QString& symbol, const MarketDepth& depth);
    void poll_book();

    // --- Chart history (see fetch_candles) ---
    void issue_candles(const LatestRequestGate::Ticket& ticket);
    void on_candles_answer(quint64 ticket_id, const MarketDataKey& key, bool ok, const QVector<BrokerCandle>& candles,
                           const QString& error);
    void on_candle_gate_timer();
    void arm_candle_gate_timer();

    QString account_id_;
    QString broker_id_;
    QString broker_name_;
    BrokerCredentials creds_;
    bool running_ = false;
    bool visible_ = true;

    BrokerWebSocketBase* feed_ = nullptr; // null: the broker has none, or its login is missing
    QString feed_problem_;

    // Who asked for what
    QHash<QString /*consumer*/, QStringList> consumer_symbols_;
    QHash<QString /*consumer*/, QHash<QString /*symbol*/, QString /*exchange*/>> consumer_exchanges_;
    QHash<QString /*consumer*/, QStringList> active_feed_symbols_;
    QString selected_symbol_;
    QString selected_exchange_;
    // … and what that means, rebuilt by sync_symbols()
    QVector<Asked> asked_;
    QHash<QString /*"NSE:RELIANCE"*/, QStringList> spellings_;
    QSet<QString> unknown_; // told to the consumer already
    QTimer sync_timer_;

    // Prices
    struct Priced {
        BrokerQuote quote;
        qint64 received_ms = 0;
        qint64 fed_ms = 0; // last time the live feed delivered it
    };
    QHash<QString, Priced> quotes_; // by the consumer's spelling
    QHash<QString, qint64> day_start_ms_;
    QuotePollPlan plan_;
    QTimer quote_timer_;
    bool quotes_busy_ = false;
    int quotes_refused_ = 0;
    bool market_was_open_ = false;

    // Order book of the selected symbol
    enum class Book { Unknown, Feed, Rest, QuoteOnly }; // where its levels come from
    Book book_ = Book::Unknown;
    bool book_busy_ = false;

    // Portfolio
    QVector<BrokerPosition> positions_;
    QVector<BrokerHolding> holdings_;
    QVector<BrokerOrderInfo> orders_;
    BrokerFunds funds_;
    QHash<QString, bool> busy_channels_; // being fetched → asked for again meanwhile
    QTimer portfolio_timer_;
    QTimer order_update_timer_;
    qint64 portfolio_ms_ = 0;
    qint64 names_ms_ = 0;

    // Chart history: latest-request-wins gate and its clock. The timer wakes a request queued
    // behind one that went silent.
    LatestRequestGate candle_gate_;
    QElapsedTimer request_clock_;
    QTimer candle_gate_timer_;
};

} // namespace fincept::trading
