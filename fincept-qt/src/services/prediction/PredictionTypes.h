#pragma once

// Unified data model for the Prediction Markets tab (Polymarket, Kalshi, …).
//
// Fields shared across exchanges are first-class members. Exchange-scoped
// identifiers live in MarketKey. Exchange-specific flags (neg-risk, tick
// size, series ticker, etc.) live in `extras`. Each adapter translates its
// native structs into these types via its TypeMap translation unit.

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <limits>

namespace fincept::services::prediction {

// ── Market keys ─────────────────────────────────────────────────────────────

/// Exchange-scoped identifier for a market. Opaque to the UI; interpreted
/// only by the owning adapter.
///
///   exchange_id  — "polymarket" | "kalshi"
///   market_id    — Polymarket: condition_id (0x…). Kalshi: market_ticker.
///   event_id     — Polymarket: event slug/id. Kalshi: event_ticker. May be empty.
///   asset_ids    — Polymarket: clob_token_ids (one per outcome).
///                  Kalshi: ["<ticker>:yes", "<ticker>:no"] synthetic IDs.
struct MarketKey {
    QString exchange_id;
    QString market_id;
    QString event_id;
    QStringList asset_ids;

    bool is_empty() const noexcept { return exchange_id.isEmpty() && market_id.isEmpty() && event_id.isEmpty(); }
};

struct Outcome {
    QString name;       // "Yes" / "No" / free-form for multi-outcome markets.
    QString asset_id;   // Exchange-opaque ID for subscribing / ordering.
    double price = 0.0; // 0.0–1.0 probability.
};

struct PredictionMarket {
    MarketKey key;
    QString question;
    QString description;
    QString category;
    QString image_url;
    QString end_date_iso;
    double volume = 0.0;
    double liquidity = 0.0;
    double open_interest = 0.0;
    bool active = false;
    bool closed = false;
    QVector<Outcome> outcomes; // size ≥ 2; binary markets have 2.
    QStringList tags;
    QVariantMap extras; // exchange-specific: "neg_risk", "tick_size", "series_ticker", etc.
};

struct PredictionEvent {
    MarketKey key; // key.market_id is empty for pure events.
    QString title;
    QString description;
    QString category;
    double volume = 0.0;
    double liquidity = 0.0;
    bool active = false;
    bool closed = false;
    QVector<PredictionMarket> markets;
    QStringList tags;
    QVariantMap extras;
};

// ── Order book / price history / trades ─────────────────────────────────────

struct OrderLevel {
    double price = 0.0;
    double size = 0.0;
};

struct PredictionOrderBook {
    QString asset_id;
    QVector<OrderLevel> bids; // highest first
    QVector<OrderLevel> asks; // lowest first
    double tick_size = 0.01;
    double min_order_size = 0.0;
    qint64 last_update_ms = 0;
};

struct PricePoint {
    qint64 ts_ms = 0;
    double price = 0.0;
};

struct PriceHistory {
    QString asset_id;
    QVector<PricePoint> points;
};

struct PredictionTrade {
    QString asset_id;
    QString side; // "BUY" | "SELL"
    double price = 0.0;
    double size = 0.0;
    qint64 ts_ms = 0;
    QString maker; // Polymarket address or empty (Kalshi).
    /// Outcome the trade was in ("Yes", "Saints", …). A binary market's tape
    /// mixes both outcome tokens, so price/side mean nothing without it. Kalshi
    /// trades are always quoted in YES terms. Empty when the source omits it.
    QString outcome;
};

// ── Account / trading ───────────────────────────────────────────────────────

/// Money in the exchange's settlement currency. Each contract pays 1.00 if its outcome is right. NaN = not known.
struct PredictionPosition {
    QString asset_id;
    QString market_id;
    QString title;   // the question
    QString outcome; // resolved outcome name, e.g. "YES" / "NO" / custom.
    double size = 0.0;
    double avg_price = 0.0;
    double price = std::numeric_limits<double>::quiet_NaN(); // of one contract now
    double realized_pnl = 0.0;
    double unrealized_pnl = std::numeric_limits<double>::quiet_NaN();
    double current_value = std::numeric_limits<double>::quiet_NaN();
    double fees = 0.0; // paid so far
    qint64 ends_ms = 0;
    bool decided = false; // the outcome is known, what it pays has not been collected yet
};

struct OpenOrder {
    QString order_id;
    QString asset_id;
    QString market_id;
    QString title; // the question; empty when it could not be looked up
    QString outcome;
    QString side;       // "BUY" | "SELL"
    QString order_type; // "GTC" | "GTD" | "FOK" | "FAK" | "LIMIT" | "MARKET"
    double price = 0.0;
    double size = 0.0; // with what has filled already
    double filled = 0.0;
    QString status; // normalized: "LIVE" | "PARTIAL" | "FILLED" | "CANCELED"
    qint64 created_ms = 0;
    qint64 expires_ms = 0;
};

struct OrderRequest {
    MarketKey key;
    QString asset_id;
    QString outcome;    // its name, for the user's eyes
    QString side;       // "BUY" | "SELL"
    QString order_type; // see OpenOrder::order_type
    double price = 0.0;
    double size = 0.0;
    qint64 expires_ms = 0;   // 0 = GTC
    QString client_order_id; // adapter fills if empty
    QVariantMap extras;      // per-exchange hints, e.g. {"tick_size": 0.01, "neg_risk": false}
    QString source;          // who placed it (trading::UnifiedOrder::source format) — audit only, never sent
};

/// What became of an order that was to be sent.
enum class OrderOutcome {
    Rejected, ///< refused, or it never left: there is no such order
    Accepted, ///< the exchange took it — to rest, to fill, or to kill it as its type demands
    Unknown,  ///< it left, and no answer says what became of it
};

struct OrderResult {
    OrderOutcome outcome = OrderOutcome::Rejected;
    QString order_id;
    QString client_order_id;
    QString status;          // the exchange's word
    QString error_message;   // why it was refused, or why there is no answer
    double filled = -1.0;    // < 0 = not reported
    double remaining = -1.0; // still resting; < 0 = not reported
    double avg_price = 0.0;  // of the filled part, in the order's own outcome; 0 = not reported
    double fees = -1.0;      // of the filled part; < 0 = not reported
    double size = 0.0;       // asked for
    bool looked_up = false;  // the exchange never answered; it was asked for the order afterwards

    bool accepted() const { return outcome == OrderOutcome::Accepted; }
};

/// What an exchange says when it is asked for an order.
struct OrderLookup {
    enum class State {
        Failed,   ///< it could not be asked: `error` says why
        NotThere, ///< it knows no such order
        Found,
    };
    State state = State::Failed;
    QString error;
    QString order_id;
    QString status;
    double filled = -1.0;
    double remaining = -1.0;
};

/// An order that left and has not been answered for.
struct PendingOrder {
    enum class Phase {
        Sending,     ///< the exchange has not answered yet
        LookingUp,   ///< no answer came: the exchange is being asked for the order
        Unconfirmed, ///< it could not be asked: the user has to look
    };
    Phase phase = Phase::Sending;
    OrderRequest request;
    QString order_id;           ///< the exchange's id, where it is known before the answer (Polymarket)
    QDateTime sent_at;          ///< UTC
    QString reason;             ///< why there is no answer, or why the look-up failed
    bool from_last_run = false; ///< the terminal was closed before the answer, and has not asked since
};

/// What a market charges for a trade: contracts × rate × (price × (1 - price))^exponent, of whoever takes an
/// order from the book. An order that rested there first pays `maker_rate` instead.
struct TradingFee {
    bool known = false;
    double rate = 0.0;
    double maker_rate = 0.0;
    double exponent = 1.0;
};

struct AccountBalance {
    double available = 0.0;   // USDC (Polymarket) or USD (Kalshi)
    double total_value = 0.0; // includes open positions + collateral
    QString currency;         // "USDC" / "USD"
};

// ── Capability flags ────────────────────────────────────────────────────────

struct ExchangeCapabilities {
    bool has_events = true;
    bool has_multi_outcome = false;
    bool has_orderbook_ws = true;
    bool has_trade_ws = false;
    bool has_rewards = false;       // Polymarket liquidity rewards
    bool has_maker_rebates = false; // Polymarket
    bool has_leaderboard = false;

    bool supports_limit_orders = true;
    bool supports_market_orders = true;
    bool supports_gtd = false;
    bool supports_fok = true;
    bool supports_fak = true;
    bool supports_decrease_order = false; // Kalshi only
    bool supports_batch_orders = false;

    QString quote_currency = "USD";
    double min_order_size = 1.0;
    double default_tick_size = 0.01;
    int max_requests_per_sec = 10;
};

} // namespace fincept::services::prediction

Q_DECLARE_METATYPE(fincept::services::prediction::MarketKey)
Q_DECLARE_METATYPE(fincept::services::prediction::PredictionMarket)
Q_DECLARE_METATYPE(fincept::services::prediction::PredictionEvent)
Q_DECLARE_METATYPE(fincept::services::prediction::PredictionOrderBook)
Q_DECLARE_METATYPE(fincept::services::prediction::PriceHistory)
Q_DECLARE_METATYPE(fincept::services::prediction::PredictionTrade)
Q_DECLARE_METATYPE(fincept::services::prediction::PredictionPosition)
Q_DECLARE_METATYPE(fincept::services::prediction::OpenOrder)
Q_DECLARE_METATYPE(fincept::services::prediction::OrderResult)
Q_DECLARE_METATYPE(fincept::services::prediction::AccountBalance)
Q_DECLARE_METATYPE(fincept::services::prediction::TradingFee)
Q_DECLARE_METATYPE(QVector<fincept::services::prediction::PredictionMarket>)
Q_DECLARE_METATYPE(QVector<fincept::services::prediction::PredictionEvent>)
Q_DECLARE_METATYPE(QVector<fincept::services::prediction::PredictionTrade>)
Q_DECLARE_METATYPE(QVector<fincept::services::prediction::PredictionPosition>)
Q_DECLARE_METATYPE(QVector<fincept::services::prediction::OpenOrder>)
