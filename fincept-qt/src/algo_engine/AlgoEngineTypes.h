// src/algo_engine/AlgoEngineTypes.h
#pragma once
#include <QHash>
#include <QMetaType>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace fincept::algo {

// ── OHLCV Candle ────────────────────────────────────────────────────────────

struct OhlcvCandle {
    int64_t open_time = 0;
    int64_t close_time = 0;
    double open = 0;
    double high = 0;
    double low = 0;
    double close = 0;
    double volume = 0;
    bool is_closed = false;
    // Exchange trading date of the bar as yyyymmdd (0 = unknown). Stamped by the
    // data layer (CandleDataFetcher / CandleAggregator via AlgoMarket) so
    // session-anchored indicators (VWAP) and day buckets use exchange time.
    int session_date = 0;
};

// ── Timeframe ───────────────────────────────────────────────────────────────

enum class Timeframe { M1, M3, M5, M10, M15, M30, H1, H4, D1 };

inline int timeframe_seconds(Timeframe tf) {
    switch (tf) {
        case Timeframe::M1:
            return 60;
        case Timeframe::M3:
            return 180;
        case Timeframe::M5:
            return 300;
        case Timeframe::M10:
            return 600;
        case Timeframe::M15:
            return 900;
        case Timeframe::M30:
            return 1800;
        case Timeframe::H1:
            return 3600;
        case Timeframe::H4:
            return 14400;
        case Timeframe::D1:
            return 86400;
    }
    return 60;
}

inline Timeframe timeframe_from_string(const QString& s) {
    if (s == "1m")
        return Timeframe::M1;
    if (s == "3m")
        return Timeframe::M3;
    if (s == "5m")
        return Timeframe::M5;
    // "10m" is offered by algo_timeframes() (builder / scanner / alerts / deploy) but
    // had no enum value, so it silently fell through to M5 below — a "10m" strategy
    // deployed and scanned on 5-minute bars.
    if (s == "10m")
        return Timeframe::M10;
    if (s == "15m")
        return Timeframe::M15;
    if (s == "30m")
        return Timeframe::M30;
    if (s == "1h")
        return Timeframe::H1;
    if (s == "4h")
        return Timeframe::H4;
    if (s == "1d")
        return Timeframe::D1;
    return Timeframe::M5;
}

inline QString timeframe_to_string(Timeframe tf) {
    switch (tf) {
        case Timeframe::M1:
            return QStringLiteral("1m");
        case Timeframe::M3:
            return QStringLiteral("3m");
        case Timeframe::M5:
            return QStringLiteral("5m");
        case Timeframe::M10:
            return QStringLiteral("10m");
        case Timeframe::M15:
            return QStringLiteral("15m");
        case Timeframe::M30:
            return QStringLiteral("30m");
        case Timeframe::H1:
            return QStringLiteral("1h");
        case Timeframe::H4:
            return QStringLiteral("4h");
        case Timeframe::D1:
            return QStringLiteral("1d");
    }
    return QStringLiteral("5m");
}

// ── Indicator result ────────────────────────────────────────────────────────

struct IndicatorResult {
    QHash<QString, double> current;
    QHash<QString, double> previous;
    bool valid = false;
    QString error;
};

// ── Condition evaluation ────────────────────────────────────────────────────

struct ConditionResult {
    bool met = false;
    QString indicator;
    QString field;
    double computed_value = 0;
    double target_value = 0;
    QString op;
    QString error;
    bool unknown = false; ///< the data does not decide it (`error` says why): neither met nor not met
    bool negated = false; ///< stands under a NOT, so the rule wants it not met
};

struct GroupEvalResult {
    bool triggered = false; ///< definitely true
    QVector<ConditionResult> details;
    QString logic;
    bool unknown = false; ///< missing data leaves it open; never the case when triggered
};

// ── Position ────────────────────────────────────────────────────────────────

enum class PositionSide { None, Long, Short };

inline QString position_side_to_string(PositionSide s) {
    switch (s) {
        case PositionSide::Long:
            return QStringLiteral("LONG");
        case PositionSide::Short:
            return QStringLiteral("SHORT");
        default:
            return QStringLiteral("NONE");
    }
}

struct AlgoPosition {
    PositionSide side = PositionSide::None;
    double quantity = 0;
    double entry_price = 0; // average of the entry fills
    int64_t entry_time = 0;
    double unrealized_pnl = 0; // mark-to-market, net of the entry fees already paid
    double highest_since_entry = 0;
    double lowest_since_entry = 0;
    double entry_fees = 0;   // fees paid for the quantity still held (live: estimated from the cost model)
    double realized_pnl = 0; // net P&L of the parts of this position already closed
};

// One leg of an open multi-leg F&O basket position (P3).
struct AlgoLegPosition {
    QString symbol; // broker-native option symbol
    qint64 instrument_token = 0;
    bool is_call = true;
    double strike = 0;
    int side_sign = 1;        // +1 long/BUY, -1 short/SELL
    double quantity = 0;      // contracts (lots × lot_size)
    double entry_price = 0;   // premium per contract at entry
    double current_price = 0; // live mark
    double unrealized_pnl = 0; // price move only; the fees are deducted on the whole basket
    double entry_fees = 0;     // fees of the entry fill (estimated from the cost model for live)
};

// ── Risk ────────────────────────────────────────────────────────────────────

struct RiskState {
    double daily_pnl = 0;     // P&L realized on day_key, without what the position had gained or lost before it
    double max_drawdown = 0;  // deepest fall of realized + unrealized P&L from its peak
    double peak_equity = 0;   // running peak of realized + unrealized P&L
    bool paused_by_loss_limit = false;
    int64_t day_start_epoch = 0;
    int day_key = 0;                 // exchange trading date (yyyymmdd) the daily figures belong to
    bool halted_by_drawdown = false; // max-drawdown limit hit: latched until a manual resume
    int trades_today = 0;            // positions opened on day_key
    int orders_today = 0;            // orders filled on day_key: entries, exits and every option leg
    QString halt_reason;
    // Unrealized P&L the open position already had when day_key began. It was made or lost
    // on an earlier day, so the daily loss limit leaves it out.
    double day_start_unrealized = 0;
};

// ── Trade record ────────────────────────────────────────────────────────────

struct AlgoTradeRecord {
    QString id;
    QString deployment_id;
    QString symbol;
    QString side;
    double quantity = 0;
    double price = 0;
    double pnl = 0;
    QString reason;
    int64_t timestamp = 0;
    QString broker_order_id;
    int64_t latency_ms = 0;
    // Multi-leg F&O basket fills (P3.4): one trade row per leg. leg_symbol is the
    // broker-native contract; leg_index is its position in the basket. Empty/-1 for
    // the single-symbol equity path.
    QString leg_symbol;
    int leg_index = -1;
    // Costs: `pnl` is NET of fees. Fees are the paper simulator's or, for live
    // fills, ESTIMATED from the deployment's cost model (brokers do not report them).
    double fees = 0;
    double gross_pnl = 0;
    double ref_price = 0; // signal reference price (fill slippage = price - ref_price)
    QString mode;         // paper | live
};

// ── Metrics ─────────────────────────────────────────────────────────────────

struct AlgoMetrics {
    double total_pnl = 0;
    double unrealized_pnl = 0;
    int total_trades = 0;
    int winning_trades = 0;
    int losing_trades = 0;
    double win_rate = 0;
    double max_drawdown = 0;
    double current_price = 0;
    double current_position_qty = 0;
    QString current_position_side;
    double current_position_entry = 0;
    int64_t last_signal_time = 0;
    int64_t last_trade_time = 0;
    double total_fees = 0; // fees deducted from total_pnl (estimated for live)
    double daily_pnl = 0;  // P&L realized today, without what the position had gained or lost before today
    int trades_today = 0;  // positions opened today
    int orders_today = 0;  // orders filled today
    bool risk_halted = false; // entries halted by a risk limit
    QString halt_reason;
};

// ── Order signal ────────────────────────────────────────────────────────────

// One leg of a multi-leg F&O order. Empty AlgoOrderSignal.legs means the
// single-symbol equity path (symbol/quantity/side fields) is used instead.
struct AlgoOrderLeg {
    QString symbol; // broker-native option/future symbol
    qint64 instrument_token = 0;
    QString side; // BUY | SELL
    double quantity = 0;
    double price = 0; // limit price; 0 = market
    // Contract identity, carried through to the open AlgoLegPosition so a PUT
    // leg is marked from the chain's PE side (and persists as a put).
    bool is_call = true;
    double strike = 0;
};

struct AlgoOrderSignal {
    QString deployment_id;
    QString account_id;
    QString symbol;
    QString exchange;
    QString product_type;
    QString side;
    double quantity = 0;
    QString order_type = "MARKET";
    double price = 0;
    double trigger_price = 0;
    QString reason;
    QString mode = "paper";     // paper | live — paper simulates the fill, live routes to the broker
    QString paper_portfolio_id; // PtPortfolio id for the paper basket path (stamped by the runner)
    QVector<AlgoOrderLeg> legs; // multi-leg F&O orders; empty = single-symbol equity path
};

// ── Live dashboard snapshot ───────────────────────────────────────────────────
// Pushed from the runner to the Dashboard on every tick (throttled) so the UI can
// show real-time price, P&L, position, and per-condition status without re-reading
// the DB. Each AlgoConditionStatus is one entry/exit leaf with its live computed
// value vs its target, so the user can see exactly why a rule is or isn't firing.

struct AlgoConditionStatus {
    QString label;       // human label, e.g. "CLOSE crosses above 1205"
    QString op;          // raw operator (>, crosses_above, …) — UI derives hints from it
    QString section;     // "entry" | "exit"
    double computed = 0; // current value of the LHS operand
    double target = 0;   // the threshold / RHS value
    bool met = false;    // the rule has what it wants of this leaf (under a NOT: that it is not true)
    bool negated = false; // the leaf stands under a NOT
    bool unknown = false; // the data does not decide it: neither met nor not met, and nothing triggers
    QString why;          // what is missing when unknown
};

/// What keeps a running deployment from doing its work. None: it reads prices and may trade.
enum class AlgoHold {
    None,
    MarketClosed, ///< the exchange is closed: rules and stops go on when it opens
    NoPrice,      ///< it is open, but no usable price arrives: nothing can be checked, stop-loss included
    History,      ///< the price history is not there yet: rules wait, the stop-loss works
    Blocked,      ///< no order is sent: a fill or the broker's book does not agree with the deployment
};

struct AlgoLiveSnapshot {
    QString deployment_id;
    double current_price = 0;
    int64_t last_update_ms = 0; // when the last usable price arrived; 0 = none yet
    AlgoHold hold = AlgoHold::None;
    QString hold_reason;          // for the user: what is held back, why, and what ends it
    bool resume_unblocks = false; // Blocked, and a RESUME ends it (it goes on with what the broker holds)
    AlgoMetrics metrics;
    // Entry rows then exit rows, ALWAYS every leaf of both groups (stable rows).
    // Bar strategies: the values of the last CLOSED-bar evaluation (what the engine
    // decided on), stamped `conditions_as_of_ms`; live strategies: this tick.
    QVector<AlgoConditionStatus> conditions;
    int64_t conditions_as_of_ms = 0;
    QString note; // short activity line, e.g. "entry not met"
};

} // namespace fincept::algo

Q_DECLARE_METATYPE(fincept::algo::AlgoMetrics)
Q_DECLARE_METATYPE(fincept::algo::AlgoTradeRecord)
Q_DECLARE_METATYPE(fincept::algo::OhlcvCandle)
Q_DECLARE_METATYPE(fincept::algo::AlgoConditionStatus)
Q_DECLARE_METATYPE(fincept::algo::AlgoLiveSnapshot)
