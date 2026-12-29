#pragma once
// Paper Trading Engine — Asset-agnostic simulated trading
// Qt-adapted port from paper_trading.h/.cpp

#include "trading/TradingTypes.h"

#include <QDate>
#include <QDateTime>

#include <functional>
#include <optional>
#include <vector>

namespace fincept::trading {

// --- Portfolio ---
PtPortfolio pt_create_portfolio(const QString& name, double balance, const QString& currency = "USD",
                                double leverage = 1.0, const QString& margin_mode = "cross", double fee_rate = 0.001,
                                const QString& exchange = "");
PtPortfolio pt_get_portfolio(const QString& id);
std::optional<PtPortfolio> pt_find_portfolio(const QString& name, const QString& exchange);
QVector<PtPortfolio> pt_list_portfolios(const QString& exchange = "");
void pt_delete_portfolio(const QString& id);
PtPortfolio pt_reset_portfolio(const QString& id);

// Set a paper portfolio's available cash directly (fake money). Used by the
// portfolio-replication "top up" action so an exact 1:1 copy of a large source
// portfolio always has enough simulated cash to fill. Persists immediately.
// Throws std::runtime_error on a non-finite/negative amount or DB error.
void pt_set_balance(const QString& portfolio_id, double new_balance);

// --- Leverage / Margin config (Phase 3 §4) ---
// Per-portfolio leverage rules + market-hours enforcement live in an in-memory
// config map (the existing pt_portfolios schema has no columns for them, and we
// must not add a migration). Defaults match OpenAlgo: equity MIS 5x, CNC 1x,
// futures 10x, options buy/sell 1x. enforce_market_hours defaults to FALSE so
// existing behavior is unchanged.
void pt_set_leverage_config(const QString& portfolio_id, const PtLeverageConfig& cfg);
PtLeverageConfig pt_get_leverage_config(const QString& portfolio_id);
void pt_set_enforce_market_hours(const QString& portfolio_id, bool enforce);
bool pt_get_enforce_market_hours(const QString& portfolio_id);

// --- Instrument-type helpers (Phase 3 §4) ---
// Detect derivative type from the canonical symbol suffix (CE/PE = option,
// FUT = future). Mirrors OpenAlgo's utils/symbol_utils.py.
bool pt_is_option(const QString& symbol);
bool pt_is_future(const QString& symbol);

// --- Margin calculation (Phase 3 §4) ---
// trade_value = quantity * price; required margin = trade_value / leverage,
// where leverage is selected by product/instrument-type/exchange/side.
double pt_calculate_required_margin(const QString& portfolio_id, const QString& symbol, const QString& exchange,
                                    const QString& product, double quantity, double price, const QString& side);

// Is the exchange in its regular session (core/market/MarketSessions)? One it does not know, and
// crypto, are always open. Enforced only for portfolios with pt_set_enforce_market_hours().
bool pt_is_market_open(const QString& exchange);

// --- Orders ---
// NOTE (Phase 3 §4): `exchange` and `product` are NEW trailing params with
// defaults — existing call sites (which pass up to `reduce_only`) compile
// unchanged. When provided, they drive per-product leverage and (if the
// portfolio opts in) market-hours enforcement.
//
// Rejection contract: to preserve the existing exception-based contract that
// all current callers rely on (they wrap pt_place_order in try/catch and treat
// a throw as failure), an order that fails the margin or market-hours check
// still THROWS std::runtime_error — but BEFORE throwing it persists a
// status == "rejected" order record (with margin_blocked = 0) so the rejection
// is visible in the order book. Successfully placed orders that increase
// exposure have their required margin blocked and recorded on the order
// (order.margin_blocked) and in pt_margin_blocks.
//
// `source`: who created the order (UnifiedOrder::source format: ticket, basket,
// algo:<id>, workflow:<id>, agent:<client>, …) — written as field "source" on the
// order's audit lines (accepted / rejected), omitted when empty. Not stored.
//
// `leverage`: chosen for this order (crypto); 0 = the portfolio's rules for the product. A position
// opened with one has a liquidation price (isolated margin, pt_liquidate()).
PtOrder pt_place_order(const QString& portfolio_id, const QString& symbol, const QString& side,
                       const QString& order_type, double quantity, std::optional<double> price = std::nullopt,
                       std::optional<double> stop_price = std::nullopt, bool reduce_only = false,
                       const QString& exchange = "", const QString& product = "", const QString& source = "",
                       double leverage = 0.0);
/// Close the leveraged positions of `symbol` whose margin is used up at `price`. Returns how many;
/// each is announced as EventBus "paper_trading.liquidated". Call it with every new mark, outside a
/// database transaction.
int pt_liquidate(const QString& portfolio_id, const QString& symbol, double price);
void pt_cancel_order(const QString& order_id);
QVector<PtOrder> pt_get_orders(const QString& portfolio_id, const QString& status = "");

// --- Day-scoped order/trade queries (v040) ---
// Orders / executions whose timestamp falls on the given IST calendar day. Backs
// the order book's per-day view (default today, date-selector for history), so the
// book starts empty each session instead of accumulating every past order.
QVector<PtOrder> pt_get_orders_for_day(const QString& portfolio_id, const QDate& day);
QVector<PtTrade> pt_get_trades_for_day(const QString& portfolio_id, const QDate& day);

// --- Product conversion (v040) ---
// Convert an open position's broker product in place (e.g. MIS -> CNC). Re-prices
// the locked margin to the new product (CNC/delivery needs full notional vs MIS
// notional/leverage) and locks the extra from available balance; throws
// std::runtime_error if the balance is insufficient, or for a short position to
// delivery. Joins the position there may be in the new product already.
void pt_convert_position_product(const QString& position_id, const QString& new_product);

// --- Fill (core engine logic) ---
// `fill_time` (ISO UTC) overrides the trade/fill timestamp; empty = now. Used by
// intraday settlement to stamp an auto-square at the session close it belongs to
// (so a catch-up square-off lands in that day's book, not today's).
PtTrade pt_fill_order(const QString& order_id, double fill_price, std::optional<double> fill_qty = std::nullopt,
                      const QString& fill_time = {});

// --- Positions ---
QVector<PtPosition> pt_get_positions(const QString& portfolio_id);
void pt_update_position_price(const QString& portfolio_id, const QString& symbol, double price);

// --- Trades & Stats ---
QVector<PtTrade> pt_get_trades(const QString& portfolio_id, int64_t limit = 100);
PtStats pt_get_stats(const QString& portfolio_id);

// ============================================================================
// Additions for the built-in paper account (no broker, delayed public prices).
// Everything below is opt-in: a portfolio that never calls these behaves exactly
// as before (FX factor 1, IST settlement, no delayed-price rules).
// ============================================================================

// --- Multi-currency (cash in the portfolio currency, prices in the instrument's) ---
// Units of the PORTFOLIO currency per one PRICE unit of `symbol` (minor units
// included: a GBp-quoted symbol in an INR portfolio gets INR-per-pence). Every
// cash amount the engine books for that symbol — margin blocked / held / released,
// fee, realized P&L (on the trade row and the position) — is multiplied by it,
// while prices, quantities and position marks stay in the instrument's own
// currency. In-memory, like the leverage config; unset = 1.0 (single-currency).
// Realized P&L is converted at the factor current at the closing fill (no FX
// gain/loss on the principal is simulated).
void pt_set_symbol_fx(const QString& portfolio_id, const QString& symbol, double fx_to_portfolio_ccy);
double pt_get_symbol_fx(const QString& portfolio_id, const QString& symbol); // 1.0 when unset
bool pt_has_symbol_fx(const QString& portfolio_id, const QString& symbol);
// Money per 1.00 of price for one unit of `symbol`, where its name does not say it (a lot of crude oil
// at a broker that counts lots: 100). Taken over by the orders placed from then on; a position keeps
// the one it was opened with. A US option contract counts 100 without it.
void pt_set_contract_worth(const QString& portfolio_id, const QString& symbol, double worth);

// The built-in paper account: its symbols are canonical (Yahoo) ones of any venue.
bool pt_portfolio_settles_by_venue(const PtPortfolio& portfolio);

// --- Delayed-price simulation ---
// The newest delayed public quote of an instrument, as the simulator sees it.
struct PtDelayedQuote {
    double price = 0.0;        // last price, instrument currency
    qint64 received_ms = 0;    // when this app received it (epoch ms)
    qint64 printed_ms = 0;     // exchange time of that last trade (epoch ms); 0 = unknown
    bool session_open = false; // the instrument's venue is in its regular session now
    // For the exchange's price limits of the day; 0 = unknown.
    double previous_close = 0.0;
    double day_low = 0.0;
    double day_high = 0.0;
    bool valid() const;
};

// A quote received longer ago than this is too old to fill a MARKET order while
// the market is open (the public feed refreshes every ~30 s; three minutes of
// silence means it has stalled).
inline constexpr qint64 kPtDelayedQuoteMaxAgeMs = 3 * 60 * 1000;

struct PtSimRequest {
    QString portfolio_id;
    QString symbol;     // canonical (Yahoo-form) symbol
    QString side;       // "buy" | "sell"
    QString order_type; // "market" | "limit" | "stop" | "stop_limit" (or "stop_loss" / "stop_loss_limit")
    double quantity = 0.0;
    std::optional<double> price;      // limit price
    std::optional<double> stop_price; // trigger
    QString exchange;                 // the instrument's venue id (leverage rules)
    QString product;                  // "MIS" | "CNC"
    bool reduce_only = false;
    double fx_to_account = 1.0;       // see pt_set_symbol_fx
    QString source;                   // see pt_place_order (audit field "source")
};

enum class PtSimOutcome { Filled, Resting, QueuedForOpen, Rejected };

struct PtSimResult {
    PtSimOutcome outcome = PtSimOutcome::Rejected;
    PtOrder order;                // the order as stored (empty id when nothing was stored)
    std::optional<PtTrade> trade; // the simulated fill, when Filled
    QString message;              // plain language, says what happened and why
};

// Place an order on delayed prices. Rules:
//   MARKET, session open : fills at the latest delayed price — rejected when no
//                          price has arrived yet, or when it was received more
//                          than `max_quote_age_ms` ago (the feed has stalled).
//   MARKET, session not open: queued (pending "market" order in the matcher); it
//                          fills at the first delayed price printed after the open.
//                          Rejected when there is no price at all (no margin
//                          reference).
//   LIMIT / STOP / STOP-LIMIT: stored and handed to OrderMatcher; while the session
//                          is open and the latest delayed price is fresh, the
//                          matcher checks the new order against it at once (a
//                          marketable limit fills at its limit, a triggered stop at
//                          the delayed price — OrderMatcher's own rules); else it
//                          rests until a delayed price printed after it crosses.
//   Margin / validation failures from pt_place_order come back as Rejected.
PtSimResult pt_submit_delayed_order(const PtSimRequest& request, const PtDelayedQuote& quote, qint64 now_ms,
                                    qint64 max_quote_age_ms = kPtDelayedQuoteMaxAgeMs);

// Run the matcher for one symbol of a delayed-price portfolio on a new delayed
// quote: resting orders (and queued MARKET orders) fill only while the session is
// open and only on a price printed at or after the order was placed; SL / TP
// brackets fire on the same prices. Returns the number of orders filled. Does not
// mark positions (callers coalesce pt_update_position_price).
int pt_match_delayed_quote(const QString& portfolio_id, const QString& symbol, const PtDelayedQuote& quote);

// The close (UTC) of the first regular session of an instrument that ends after `after_utc`; an
// invalid QDateTime for one that never closes (crypto) or cannot be settled yet.
using PtCloseAfter =
    std::function<QDateTime(const QString& symbol, const QString& exchange, const QDateTime& after_utc)>;

// Session-close settlement:
//   * an intraday (MIS) position is squared off at its last mark, stamped at the
//     close of the session it was opened in, once that close has passed;
//   * a resting DAY order expires (cancelled, margin released) at the close of the
//     first session ending after it was placed — so an order queued while the market
//     was closed lives through the next session.
// Returns the number of positions squared off + orders expired.
int pt_settle_sessions(const QString& portfolio_id, const PtCloseAfter& close_after, const QDateTime& now_utc);

// Change a resting paper order's quantity and/or limit price (and trigger, when
// > 0): the order is cancelled and re-placed with the new values (paper has no
// in-place modify), keeping side, type, product, exchange and reduce-only. The new
// order replaces the old one in the matcher (and, like a real modify, loses its
// time priority). Throws std::runtime_error when the order is not resting, or when
// the replacement is refused (e.g. insufficient margin) — the original is then
// re-placed unchanged and the message says so. For an SL-M ("stop") order
// `new_price` is its trigger. `new_type` turns it into another type (empty = as it is); the prices
// that type needs must be there. A stop and target attached to the order stay with it.
PtOrder pt_modify_order(const QString& order_id, double new_quantity, double new_price, double new_stop_price = 0.0,
                        const QString& new_type = {});

// --- Paper GTT (Good-Till-Triggered) orders (v068) ---
// Persists Single (1 leg) and OCO (2 legs) triggers in pt_gtt_orders without
// reserving margin up front; margin is checked when a trigger fires. Market
// legs fill immediately at the trigger price; Limit legs enter OrderMatcher.
// Trigger direction uses last_price when > 0 (trigger >= last_price fires on
// upward touch, < last_price on downward touch); for OCO without last_price,
// upper fires >= and lower fires <=; for Single without last_price, the first
// price seen after placing becomes last_price. A triggered GTT never re-fires
// even if the order fails margin checks (the rejection is persisted/audited on
// the order).
GttPlaceResponse pt_gtt_place(const QString& portfolio_id, const GttOrder& order);
std::optional<GttOrder> pt_gtt_get(const QString& portfolio_id, const QString& gtt_id);
QVector<GttOrder> pt_gtt_list(const QString& portfolio_id, const QString& status = {});
GttOrder pt_gtt_modify(const QString& portfolio_id, const QString& gtt_id, const GttOrder& updated);
void pt_gtt_cancel(const QString& portfolio_id, const QString& gtt_id);
// Evaluate active GTTs for `(portfolio_id, symbol)` against `price`.
// When `printed_at_ms > 0`, ignores quotes printed before the GTT's updated_at
// (or created_at). Returns the number of GTTs triggered.
int pt_check_gtt_triggers(const QString& portfolio_id, const QString& symbol, double price, qint64 printed_at_ms = 0);

} // namespace fincept::trading
