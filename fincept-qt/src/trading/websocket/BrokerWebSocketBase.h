#pragma once
// BrokerWebSocketBase — shared infrastructure for broker WebSocket adapters.
//
// WebSocketClient (network/websocket) already provides QWebSocket wrapping and
// auto-reconnect. This base adds the broker-streaming concerns that are common
// across adapters: which listings are streamed (what is new is subscribed, what is no
// longer wanted is dropped, everything is replayed after a reconnect), partial-tick
// merging (preserve last non-zero OHLC fields), and a data-stall health check (force a
// reconnect if no ticks arrive for N seconds while the market is open).
//
// Concrete adapters subclass this, hold a WebSocketClient*, and implement the
// broker-specific wire protocol: feed_key() names a listing's feed the way the broker's
// ticks do, send_feed_request() asks for feeds. They emit tick_received / depth_received,
// named by the listing they were asked for (listing()).

#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <optional>

namespace fincept::trading {

/// Can `exchange` ("NSE", "NFO", "MCX", …) be printing ticks at `now_utc`? Unknown
/// exchanges answer true: a stall check must not go blind on them.
bool broker_feed_market_open(const QString& exchange, const QDateTime& now_utc);
/// The same including the sessions before and after the regular one: can a price change at all?
bool broker_prices_move(const QString& exchange, const QDateTime& now_utc);
/// Midnight on `exchange`, before `now_utc`: what is older belongs to an earlier day.
QDateTime broker_day_start(const QString& exchange, const QDateTime& now_utc);

class BrokerWebSocketBase : public QObject {
    Q_OBJECT
  public:
    explicit BrokerWebSocketBase(QObject* parent = nullptr);
    ~BrokerWebSocketBase() override = default;

    virtual void open() = 0;
    virtual void close() = 0;
    virtual bool is_connected() const = 0;

    /// Stream exactly these listings: new ones are subscribed, ones no longer in the set
    /// are dropped, the rest keep streaming untouched. Calls in quick succession collapse
    /// into one request. May be called before the session is up.
    void set_instruments(const QVector<fincept::trading::Instrument>& instruments);
    int instrument_count() const { return static_cast<int>(listings_.size()); }

    /// The one listing whose order book is on screen (nullopt = none). It must be among
    /// the streamed listings too. Feeds that charge extra for the book send only this one's.
    void set_depth_instrument(const std::optional<fincept::trading::Instrument>& instrument);

  signals:
    void tick_received(const fincept::trading::BrokerQuote& quote);
    void depth_received(const fincept::trading::MarketDepth& depth);
    /// One trade of the listing on screen, from the feeds that send every trade (Alpaca).
    void trade_received(const fincept::trading::BrokerTrade& trade);
    /// The broker announced that one of the account's orders changed (placed, filled,
    /// refused, cancelled): the order book, positions and funds are worth reading again.
    void order_update_received();
    void connected();
    void disconnected();
    void error_occurred(const QString& error);

  protected:
    // --- Subscriptions ---
    // The key of a listing's feed, exactly as it can be rebuilt from a tick:
    // "NSE_EQ|INE002A01018" (Upstox), "nse_fo|45450" (Kotak). A bare number is not
    // enough, because the same one is a share on one segment and a contract on another.
    // Empty = the broker has no feed for this listing.
    virtual QString feed_key(const fincept::trading::Instrument& inst) const = 0;
    // The broker's own number for a listing, or empty. A listing it lists without one (some
    // indices) carries a 63-bit hash of its name instead, which no broker would recognise.
    static QString numeric_id(const fincept::trading::Instrument& inst) {
        constexpr qint64 kHashesStart = 1LL << 53;
        const qint64 id = inst.instrument_token;
        return id > 0 && id < kHashesStart ? QString::number(id) : QString();
    }
    // Ask the broker for these feeds (or to stop them). Called only while is_connected();
    // the adapter splits into its own batch size.
    virtual void send_feed_request(const QStringList& feed_keys, bool subscribe) = 0;
    // A new session knows nothing: subscribe everything wanted again. Adapters call this
    // when their session is up (after authentication, where there is one).
    void resubscribe_all();
    // What a tick is published under. Null for a feed nobody asked for (a late tick after
    // an unsubscribe): drop those. By value, because a slot that receives the tick may
    // change the subscriptions.
    struct Listing {
        QString symbol;
        QString exchange;
    };
    std::optional<Listing> listing(const QString& feed_key) const;

    // --- Order book of the listing on screen ---
    // Its feed key, or empty.
    const QString& depth_key() const { return depth_key_; }
    bool wants_depth(const QString& feed_key) const { return !depth_key_.isEmpty() && feed_key == depth_key_; }
    // Another listing is on screen (either key may be empty). Adapters whose order book is
    // a subscription of its own switch it here, and send it again after a reconnect.
    virtual void on_depth_key_changed(const QString& /*old_key*/, const QString& /*new_key*/) {}

    // --- Partial tick merging ---
    // Many brokers send incremental ticks where unchanged fields arrive as 0.
    // merge_tick caches the last full tick per feed key and overlays only non-zero
    // fields so downstream consumers always see a complete quote.
    BrokerQuote merge_tick(const QString& key, const BrokerQuote& partial);

    // --- Health check (data stall detection) ---
    // Call note_tick() on every inbound tick. start_health_check arms a timer that calls
    // on_data_stall() when a subscribed market is open and nothing has arrived for
    // timeout_ms, counted from the last tick or, when there never was one, from the
    // subscription. Subclass overrides on_data_stall() to force a reconnect. When that
    // brings nothing either (a holiday this build does not know, only contracts that never
    // trade) the wait doubles each time, up to 15 minutes.
    void note_tick();
    // Is the market of any subscribed listing open, i.e. can there be a tick at all?
    bool ticks_due(const QDateTime& now_utc) const;
    void start_health_check(int interval_ms = 30000, int timeout_ms = 90000);
    void stop_health_check();
    virtual void on_data_stall() {}

  private:
    void sync_feeds();
    void check_health();

    QHash<QString, BrokerQuote> tick_cache_;

    QHash<QString, fincept::trading::Instrument> listings_; // feed key → what is wanted
    QSet<QString> requested_;                               // feed keys asked for in this session
    QString depth_key_;                                     // feed key of the listing on screen
    QTimer sync_timer_;
    static constexpr int kSyncDelayMs = 150;

    QTimer health_timer_;
    qint64 last_tick_ms_ = 0; // last tick, or the last (re)subscription; 0 = nothing awaited
    int health_timeout_ms_ = 90000;
    int stall_limit_ms_ = 90000; // health_timeout_ms_, doubled by every fruitless reconnect
    static constexpr int kMaxStallLimitMs = 15 * 60'000;
};

} // namespace fincept::trading
