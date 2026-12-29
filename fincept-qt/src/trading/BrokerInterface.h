#pragma once
// Broker Interface — abstract base class for all broker integrations

#include "trading/TradingTypes.h"

#include <QStringList>

#include <cmath>
#include <memory>

namespace fincept::trading {

// ============================================================================
// BrokerProfile — single source of truth for per-broker UI/config
// Each broker returns one of these from profile(). The UI reads it on switch.
// ============================================================================

enum class CredentialField {
    ApiKey,      // "API Key" / "Client ID"
    ApiSecret,   // "API Secret" / "Secret Key" / "MPIN"
    AuthCode,    // "Auth Code" / "TOTP secret" (base32)
    Environment, // "Live / Paper" toggle — Alpaca only
    ClientCode,  // Secondary login ID (AngelOne: client code separate from API key)
    Password,    // Zerodha login password (auto-login flow)
    TotpSecret,  // Zerodha Base32 TOTP secret (auto-login flow)
    UserId,      // Zerodha Kite user id (e.g., AB1234)
};

struct CredentialFieldDef {
    CredentialField field;
    QString label;       // display label, e.g. "API Key ID"
    QString placeholder; // input placeholder
    bool secret = false; // echo as password
};

struct ProductTypeDef {
    QString label; // display label, e.g. "Intraday (MIS)"
    trading::ProductType value;
};

// ============================================================================
// estimate_order_margin — shared fallback margin estimator
// Used by brokers that have no native pre-trade margin API (OpenAlgo's Python
// raises NotImplementedError for these). Mirrors Phase 3 §5's heuristic:
//   Intraday   → 20% (≈5x)
//   Delivery   → 100% (full payment)
//   Futures    → 10% (≈10x)
//   Option buy → premium (full)
//   Option sell→ 15% (SPAN estimate)
//   default    → 20%
// ============================================================================
inline OrderMargin estimate_order_margin(const UnifiedOrder& order) {
    const double trade_value = order.quantity * order.price;
    OrderMargin m;
    m.symbol = order.symbol;
    m.exchange = order.exchange;
    m.side = (order.side == OrderSide::Buy) ? "BUY" : "SELL";
    m.quantity = order.quantity;
    m.price = order.price;

    const bool is_opt = order.symbol.endsWith("CE") || order.symbol.endsWith("PE");
    const bool is_fut = order.symbol.contains("FUT");

    if (order.product_type == ProductType::Intraday)
        m.total = trade_value * 0.20; // ~5x
    else if (order.product_type == ProductType::Delivery)
        m.total = trade_value; // full payment
    else if (is_fut)
        m.total = trade_value * 0.10; // ~10x
    else if (is_opt && order.side == OrderSide::Buy)
        m.total = trade_value; // premium only
    else if (is_opt)
        m.total = trade_value * 0.15; // sell SPAN estimate
    else
        m.total = trade_value * 0.20;

    m.cash = m.total;
    m.leverage = (m.total > 0.0) ? trade_value / m.total : 1.0;
    return m;
}

struct BrokerProfile {
    // Identity
    QString id;           // e.g. "alpaca"
    QString display_name; // e.g. "Alpaca"
    QString region;       // "IN", "US", "EU"
    QString currency;     // "INR", "USD", "GBP", "EUR"

    // Credentials dialog — only listed fields are shown
    QVector<CredentialFieldDef> credential_fields;

    // Order form
    QStringList exchanges;                 // available exchanges in order form
    QVector<ProductTypeDef> product_types; // available product types
    bool supports_intraday = true;
    bool supports_bracket_order = false;
    bool supports_cover_order = false;
    // True only when place_order() transmits UnifiedOrder::stop_loss / take_profit with
    // the entry order for every product (MetaAPI, TickerAll). Elsewhere they would be
    // dropped silently, so the ticket disables SL/TP and UnifiedTrading refuses an order
    // that carries them. (Angel One sends neither on a NORMAL order; Fyers only for BO/CO.)
    bool supports_bracket_sl_tp = false;
    // SL / TP are honoured only on the bracket products: BracketOrder carries both,
    // CoverOrder carries the stop-loss only (Fyers). See entry_sl_tp_honoured().
    bool sl_tp_on_bracket_products = false;

    // How long an order may be asked to stand (UnifiedOrder::validity): what place_order() really
    // transmits. The ticket offers a choice when there is one. "DAY", "IOC", "GTC", "OPG", "CLS".
    QStringList validities{QStringLiteral("DAY")};
    // Orders outside trading hours, for the next session (UnifiedOrder::amo).
    bool after_market_orders = false;

    // Trigger orders that wait at the broker, for weeks if need be (gtt_place and the other gtt_
    // calls): whether there are any, whether one can have two legs of which the first to fill
    // cancels the other, and whether they are allowed for the intraday product too. The stop and
    // target of an order rest there when they can (ExitPlan.h).
    bool trigger_orders = false;
    bool trigger_orders_oco = false;
    bool trigger_orders_intraday = false;

    // This broker takes no market orders from an API: place_order() sends one as a limit order a
    // little beyond the last price (MarketProtection.h), which may stay open. The ticket says so.
    bool market_orders_as_limit = false;

    // Paper trading
    bool has_native_paper = false; // broker provides its own paper trading (Alpaca)
    double default_paper_balance = 1000000.0;

    // Market data
    QStringList default_watchlist; // symbols to show on first switch
    QString default_symbol;        // first selected symbol
    QString default_exchange;      // first selected exchange

    // Quotes we may ask for per minute, for a broker that rations every API call and counts
    // orders against the same allowance (ICICI: 5,000 calls a day, one per quote). 0 = the
    // usual pace.
    int quotes_per_minute = 0;

    // Brokerage info (for display only)
    QString brokerage_info; // e.g. "₹20/order or 0.03%"
};

/// Can SL / TP (UnifiedOrder::stop_loss / take_profit) be honoured on an entry order of
/// `product` at this broker? `has_sl` / `has_tp` say which of the two the order carries.
/// An order carrying a protective leg that this answers false for must be refused, never
/// sent with the leg silently dropped.
inline bool entry_sl_tp_honoured(const BrokerProfile& profile, ProductType product, bool has_sl, bool has_tp) {
    if (!has_sl && !has_tp)
        return true;
    if (profile.supports_bracket_sl_tp)
        return true;
    if (profile.sl_tp_on_bracket_products) {
        if (product == ProductType::BracketOrder)
            return true;
        if (product == ProductType::CoverOrder && !has_tp)
            return true;
    }
    return false;
}

// ============================================================================
// SessionCheck — result of a live token health-check (IBroker::validate_session)
// ============================================================================
// status:
//   Valid        → token works right now
//   Expired      → token is definitively dead/invalid (safe to disconnect/purge)
//   Inconclusive → network/rate-limit/other; caller MUST leave state unchanged
// expires_at_epoch: the broker's *real* reported expiry when it returns one
//   (e.g. Dhan /v2/profile tokenValidity). 0 means unknown. On a Valid result
//   AccountManager writes this back to storage so the persisted hint stops being
//   stale.
struct SessionCheck {
    enum class Status { Valid, Expired, Inconclusive };
    Status status = Status::Inconclusive;
    qint64 expires_at_epoch = 0;
    QString detail;
};

// ============================================================================
// IBroker
// ============================================================================

class IBroker {
  public:
    virtual ~IBroker() = default;

    virtual BrokerId id() const = 0;
    virtual const char* name() const = 0;
    virtual const char* base_url() const = 0;
    virtual BrokerProfile profile() const = 0;

    // --- Authentication ---
    virtual TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                                 const QString& auth_code) = 0;

    // --- Session validation (live token health-check) ---
    // Issues a cheap authenticated call (default: get_funds) and classifies it
    // into a SessionCheck. Brokers tag auth failures with the "[TOKEN_EXPIRED]"
    // marker inside their checked_error()/*_check_auth() helpers; this default
    // relies on that marker, so it works uniformly across every broker without a
    // per-broker override. Override when the broker exposes a real expiry (so the
    // persisted hint can be refreshed) or a cheaper dedicated endpoint.
    virtual SessionCheck validate_session(const BrokerCredentials& creds) {
        auto r = get_funds(creds);
        if (r.success)
            return {SessionCheck::Status::Valid, 0, QString()};
        if (r.error.contains(QStringLiteral("[TOKEN_EXPIRED]")))
            return {SessionCheck::Status::Expired, 0, r.error};
        return {SessionCheck::Status::Inconclusive, 0, r.error};
    }

    // Whether this broker can obtain a fresh access token with no user
    // interaction — either via a refresh token or by replaying a stored TOTP
    // login. AccountManager only attempts refresh_session() when this is true.
    virtual bool supports_silent_refresh() const { return false; }

    // Attempt a silent token refresh from stored credentials. On success returns
    // a populated TokenExchangeResponse (access_token [+ refresh_token] +
    // additional_data carrying an updated "token_expires_at"). Default: not
    // supported. Uses blocking HTTP internally — call from a worker thread only.
    virtual TokenExchangeResponse refresh_session(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return {false, QString(), QString(), QString(), QString(), QStringLiteral("Silent refresh not supported")};
    }

    // --- Paper venue ---
    // True ONLY when `creds` are positively identified as this broker's PAPER (sandbox)
    // environment, so a Fincept PAPER order can go to the broker instead of the local pt_*
    // simulator (UnifiedTrading::uses_native_paper). Be conservative: live, contradictory or
    // unidentifiable credentials must return false. BrokerProfile::has_native_paper alone only
    // says the broker OFFERS a paper venue, not that the stored credentials are the paper ones —
    // a live key in a PAPER-mode account would otherwise send a real order. Default false: the
    // broker is never used as a paper venue and PAPER mode stays on the local simulator. Override
    // once the paper environment can be read from the credentials alone.
    virtual bool is_paper_environment(const BrokerCredentials& creds) const {
        Q_UNUSED(creds);
        return false;
    }

    // --- Product reverse mapping ---
    // Map the product string THIS broker reports on positions / orders back to a
    // ProductType, so a close or unwind goes out in the same product it nets
    // against. Default: the broker-agnostic product_from_broker_str(). Override
    // only where a spelling means something different on this broker (Angel One:
    // "MARGIN" is MTF, not NRML).
    virtual ProductType product_from_wire(const QString& wire_product) const {
        return product_from_broker_str(wire_product);
    }

    // Optional per-account venue/symbol discovery for brokers whose tradable
    // markets depend on the connected server (e.g. MetaTrader 5). Worker thread
    // only; default std::nullopt leaves the static BrokerProfile::exchanges in force.
    virtual std::optional<AccountMarketScope> fetch_account_market_scope(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return std::nullopt;
    }

    // --- Orders ---
    // Instruments go by the app's names in both directions: `symbol` and `exchange` of an order,
    // position, holding or fill are InstrumentService's ("NIFTY28DEC2625000CE" on "NFO"), whatever
    // the broker writes. Positions are matched to orders and to other brokers' by them. A broker
    // without an instrument list keeps its own.
    //
    // An order for an instrument the broker does not know, or of a kind it does not take, is
    // refused here with the reason; it never goes out as something else.
    virtual OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) = 0;
    /// Change a resting order. `order_id` of the answer is the order's id from now on (some
    /// brokers replace the order and give it a new one). What cannot be changed is refused, never
    /// left out.
    virtual OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) {
        if (order_type_from_str(change.now.order_type) != change.type)
            return {false, {}, "The type of an order cannot be changed here: cancel it and place a new one"};
        QJsonObject mods;
        const auto put = [&mods](std::initializer_list<const char*> names, const QJsonValue& value) {
            for (const char* name : names)
                mods.insert(QLatin1String(name), value);
        };
        put({"symbol"}, change.now.symbol);
        put({"exchange", "exchange_code"}, change.now.exchange);
        put({"side"}, change.now.side);
        put({"product", "productType"}, change.now.product_type);
        put({"order_type", "orderType", "type"}, change.now.order_type);
        put({"quantity"}, change.quantity);
        if (change.price > 0)
            put({"price"}, change.price);
        if (change.stop_price > 0)
            put({"trigger_price", "triggerPrice", "stop_price"}, change.stop_price);
        const auto answer = modify_order(creds, change.now.order_id, mods);
        return {answer.success, change.now.order_id, answer.error};
    }
    /// The older form of change_order(), for adapters that do not have that yet.
    virtual ApiResponse<QJsonObject> modify_order(const BrokerCredentials& creds, const QString& order_id,
                                                  const QJsonObject& modifications) {
        Q_UNUSED(creds);
        Q_UNUSED(order_id);
        Q_UNUSED(modifications);
        return {false, std::nullopt, "Orders cannot be changed through this broker's API"};
    }
    virtual ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) = 0;
    virtual ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) = 0;
    /// Today's executions.
    virtual ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return {false, std::nullopt, "This broker's API does not list executions"};
    }
    /// The older, raw form of get_fills(); nothing calls it.
    virtual ApiResponse<QJsonObject> get_trade_book(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return {false, std::nullopt, "Not supported"};
    }

    // --- Portfolio ---
    virtual ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials& creds) = 0;
    virtual ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials& creds) = 0;
    virtual ApiResponse<BrokerFunds> get_funds(const BrokerCredentials& creds) = 0;

    // --- Market Data ---
    // Prices of `symbols`, each in any spelling InstrumentService::resolve() understands
    // ("RELIANCE", "NFO:NIFTY28MAR2422000CE"). BrokerQuote::symbol is exactly the string asked
    // with; a symbol without a price is left out. `close` is the previous session's close, and
    // with it unknown (0) so are `change` and `change_pct`. Fails only when the whole request did.
    virtual ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials& creds,
                                                         const QVector<QString>& symbols) = 0;
    virtual ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& resolution, const QString& from_date,
                                                           const QString& to_date) = 0;

    // --- Calendar & Clock ---
    virtual ApiResponse<QVector<MarketCalendarDay>> get_calendar(const BrokerCredentials& creds, const QString& start,
                                                                 const QString& end) {
        Q_UNUSED(creds);
        Q_UNUSED(start);
        Q_UNUSED(end);
        return {false, std::nullopt, "Calendar not supported for this broker"};
    }
    virtual ApiResponse<MarketClock> get_clock(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return {false, std::nullopt, "Clock not supported for this broker"};
    }

    // --- Stock market data (multi-symbol) ---
    virtual ApiResponse<QVector<BrokerCandle>> get_latest_bars(const BrokerCredentials& creds,
                                                               const QVector<QString>& symbols) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerCandle>> get_historical_bars(const BrokerCredentials& creds,
                                                                   const QVector<QString>& symbols,
                                                                   const QString& timeframe, const QString& start,
                                                                   const QString& end) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        Q_UNUSED(timeframe);
        Q_UNUSED(start);
        Q_UNUSED(end);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerQuote>> get_latest_quotes(const BrokerCredentials& creds,
                                                                const QVector<QString>& symbols) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerTrade>> get_latest_trades(const BrokerCredentials& creds,
                                                                const QVector<QString>& symbols) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerTrade>> get_historical_trades(const BrokerCredentials& creds,
                                                                    const QVector<QString>& symbols,
                                                                    const QString& start, const QString& end,
                                                                    int limit = 1000) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        Q_UNUSED(start);
        Q_UNUSED(end);
        Q_UNUSED(limit);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerAuction>> get_historical_auctions(const BrokerCredentials& creds,
                                                                        const QVector<QString>& symbols,
                                                                        const QString& start, const QString& end) {
        Q_UNUSED(creds);
        Q_UNUSED(symbols);
        Q_UNUSED(start);
        Q_UNUSED(end);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerMetaEntry>> get_condition_codes(const BrokerCredentials& creds,
                                                                      const QString& ticktype, const QString& tape) {
        Q_UNUSED(creds);
        Q_UNUSED(ticktype);
        Q_UNUSED(tape);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerMetaEntry>> get_exchange_codes(const BrokerCredentials& creds,
                                                                     const QString& asset_class) {
        Q_UNUSED(creds);
        Q_UNUSED(asset_class);
        return {false, std::nullopt, "Not supported"};
    }

    // --- Stock market data (single symbol) ---
    virtual ApiResponse<BrokerCandle> get_latest_bar(const BrokerCredentials& creds, const QString& symbol) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<BrokerQuote> get_latest_quote(const BrokerCredentials& creds, const QString& symbol) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<BrokerTrade> get_latest_trade(const BrokerCredentials& creds, const QString& symbol) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<BrokerQuote> get_snapshot(const BrokerCredentials& creds, const QString& symbol) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerTrade>> get_historical_trades_single(const BrokerCredentials& creds,
                                                                           const QString& symbol, const QString& start,
                                                                           const QString& end, int limit = 1000) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        Q_UNUSED(start);
        Q_UNUSED(end);
        Q_UNUSED(limit);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerQuote>> get_historical_quotes_single(const BrokerCredentials& creds,
                                                                           const QString& symbol, const QString& start,
                                                                           const QString& end, int limit = 1000) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        Q_UNUSED(start);
        Q_UNUSED(end);
        Q_UNUSED(limit);
        return {false, std::nullopt, "Not supported"};
    }
    virtual ApiResponse<QVector<BrokerAuction>> get_historical_auctions_single(const BrokerCredentials& creds,
                                                                               const QString& symbol,
                                                                               const QString& start,
                                                                               const QString& end) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        Q_UNUSED(start);
        Q_UNUSED(end);
        return {false, std::nullopt, "Not supported"};
    }

    // --- Margin Calculator ---
    /// Pre-trade margin check for a single order. Returns breakdown of margin required.
    virtual ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
        Q_UNUSED(creds);
        Q_UNUSED(order);
        return {false, std::nullopt, "Margin calculator not supported for this broker"};
    }
    /// Pre-trade margin check for a basket of orders (with netting across legs).
    virtual ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                         const QVector<UnifiedOrder>& orders) {
        Q_UNUSED(creds);
        Q_UNUSED(orders);
        return {false, std::nullopt, "Basket margin not supported for this broker"};
    }

    // --- GTT (Good Till Triggered) Orders ---
    // Default implementations return "Not supported" — only override in brokers that have GTT.
    virtual GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
        Q_UNUSED(creds);
        Q_UNUSED(order);
        return {false, "", "GTT not supported for this broker"};
    }
    virtual ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
        Q_UNUSED(creds);
        Q_UNUSED(gtt_id);
        return {false, std::nullopt, "GTT not supported for this broker"};
    }
    virtual ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) {
        Q_UNUSED(creds);
        return {false, std::nullopt, "GTT not supported for this broker"};
    }
    virtual ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                             const GttOrder& updated) {
        Q_UNUSED(creds);
        Q_UNUSED(gtt_id);
        Q_UNUSED(updated);
        return {false, std::nullopt, "GTT not supported for this broker"};
    }
    virtual ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
        Q_UNUSED(creds);
        Q_UNUSED(gtt_id);
        return {false, std::nullopt, "GTT not supported for this broker"};
    }

    // --- Bulk Operations (Phase 1: OpenAlgo bridge) ---

    /// Cancel every order that is not done yet.
    virtual ApiResponse<CancelAllResult> cancel_all_orders(const BrokerCredentials& creds) {
        CancelAllResult result;
        auto orders_resp = get_orders(creds);
        if (!orders_resp.success)
            return {false, std::nullopt, orders_resp.error};
        for (const auto& o : orders_resp.data.value_or(QVector<BrokerOrderInfo>{})) {
            if (order_is_done(o.status))
                continue;
            result.total_attempted++;
            auto r = cancel_order(creds, o.order_id);
            if (r.success)
                result.canceled_order_ids.append(o.order_id);
            else
                result.failed.append({o.order_id, r.error});
        }
        return {true, result, {}};
    }

    /// The market order that closes `position`: the same instrument, size and product, the
    /// other side. In another product it would open a second position instead.
    UnifiedOrder closing_order(const BrokerPosition& position) const {
        UnifiedOrder order;
        order.symbol = position.symbol;
        order.exchange = position.exchange;
        order.instrument_token = position.instrument_token;
        order.side = closing_side_for_position(position.side, position.quantity);
        order.quantity = std::abs(position.quantity);
        order.order_type = OrderType::Market;
        order.product_type = product_from_wire(position.product_type);
        return order;
    }

    /// Close `position`, a row get_positions() has just returned, at the market.
    virtual OrderPlaceResponse close(const BrokerCredentials& creds, const BrokerPosition& position) {
        return place_order(creds, closing_order(position));
    }

    /// The older form of close(), for adapters that do not have that yet; nothing calls it.
    virtual ApiResponse<CloseAllResult> close_all_positions(const BrokerCredentials& creds) {
        CloseAllResult result;
        auto pos_resp = get_positions(creds);
        if (!pos_resp.success)
            return {false, std::nullopt, pos_resp.error};
        for (const auto& p : pos_resp.data.value_or(QVector<BrokerPosition>{})) {
            if (p.quantity == 0)
                continue;
            result.total_positions++;
            auto r = place_order(creds, closing_order(p));
            if (r.success)
                result.closed_symbols.append(p.symbol);
            else
                result.failed.append({p.symbol, r.error});
        }
        return {true, result, {}};
    }

    /// The older form of close(); nothing calls it.
    virtual ApiResponse<OrderPlaceResponse> close_position(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& exchange, const QString& product_type) {
        auto pos_resp = get_positions(creds);
        if (!pos_resp.success)
            return {false, std::nullopt, pos_resp.error};
        const QVector<BrokerPosition> positions = pos_resp.data.value_or(QVector<BrokerPosition>{});
        // Product filter: an exact (case-insensitive) spelling match first; only if
        // none matches, compare the NORMALISED product, so a caller's canonical "CNC"
        // still finds Angel One's "DELIVERY" / Noren's "C" row instead of failing with
        // "Position not found".
        const BrokerPosition* target = nullptr;
        for (int pass = 0; pass < 2 && !target; ++pass) {
            for (const auto& p : positions) {
                if (p.symbol != symbol || p.exchange != exchange || p.quantity == 0)
                    continue;
                const bool product_ok =
                    product_type.isEmpty() ||
                    (pass == 0 ? p.product_type.compare(product_type, Qt::CaseInsensitive) == 0
                               : product_from_wire(p.product_type) == product_from_wire(product_type));
                if (product_ok) {
                    target = &p;
                    break;
                }
            }
        }
        if (target) {
            auto opr = place_order(creds, closing_order(*target));
            if (!opr.success)
                return {false, std::nullopt, opr.error};
            return {true, opr, ""};
        }
        return {false, std::nullopt, "Position not found"};
    }

    /// get_quotes() for (symbol, exchange) pairs; each quote comes back under its pair's symbol.
    virtual ApiResponse<QVector<BrokerQuote>> get_multi_quotes(const BrokerCredentials& creds,
                                                               const QVector<QPair<QString, QString>>& symbols) {
        QVector<QString> names;
        QHash<QString, QString> given;
        for (const auto& [symbol, exchange] : symbols) {
            const bool plain = exchange.isEmpty() || symbol.contains(QLatin1Char(':'));
            names.append(plain ? symbol : exchange + QLatin1Char(':') + symbol);
            given.insert(names.last(), symbol);
        }
        auto quotes = get_quotes(creds, names);
        if (quotes.data) {
            for (BrokerQuote& quote : *quotes.data)
                quote.symbol = given.value(quote.symbol, quote.symbol);
        }
        return quotes;
    }

    /// Market depth (Level 2 bid/ask). Default: not supported.
    virtual ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                      const QString& exchange) {
        Q_UNUSED(creds);
        Q_UNUSED(symbol);
        Q_UNUSED(exchange);
        return {false, std::nullopt, "Market depth not supported for this broker"};
    }

    /// Option chain for an underlying. Default: not supported.
    virtual ApiResponse<QVector<OptionChainEntry>> get_option_chain(const BrokerCredentials& creds,
                                                                    const QString& underlying, const QString& exchange,
                                                                    const QString& expiry, int strike_count = 0) {
        Q_UNUSED(creds);
        Q_UNUSED(underlying);
        Q_UNUSED(exchange);
        Q_UNUSED(expiry);
        Q_UNUSED(strike_count);
        return {false, std::nullopt, "Option chain not supported for this broker"};
    }

    // --- WebSocket streaming ---
    virtual const char* ws_adapter_name() const { return ""; }

    // --- Credential helpers ---
    // A stored field that cannot be read (secure storage busy, damaged row, key
    // unavailable) is not "not set": `read_error` (when given) gets a plain sentence
    // and the credentials come back empty — never the other environment's set.
    BrokerCredentials load_credentials(QString* read_error = nullptr) const;
    BrokerCredentials load_credentials_for_env(const QString& env, // env="live"/"paper"/""
                                               QString* read_error = nullptr) const;
    void save_credentials(const BrokerCredentials& creds) const;

  protected:
    virtual QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const = 0;
};

using BrokerPtr = std::unique_ptr<IBroker>;

} // namespace fincept::trading
