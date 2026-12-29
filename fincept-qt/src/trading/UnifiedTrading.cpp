// Unified Trading — routes orders to live broker or paper trading engine

#include "trading/UnifiedTrading.h"

#include "core/agent/AgentActionScope.h"
#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "core/privacy/LogRedact.h"
#include "datahub/DataHub.h"
#include "services/workflow/RiskManager.h"
#include "storage/repositories/SentOrderRepository.h"
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/BrokerTopic.h"
#include "trading/ExitPlans.h"
#include "trading/LatencyTracker.h"
#include "trading/MarketDataRequests.h"
#include "trading/OrderApprovalRule.h"
#include "trading/OrderEvents.h"
#include "trading/OrderMatcher.h"
#include "trading/OrderThreadPool.h"
#include "trading/OrderValidator.h"
#include "trading/PaperBookSymbol.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "trading/RateLimiter.h"
#include "trading/SmartOrderEngine.h"
#include "trading/StrategyPortfolio.h"
#include "trading/TradeSizing.h"
#include "trading/TradingEvents.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/instruments/ContractWorth.h"
#include "trading/instruments/InstrumentService.h"
#include "ui/formatting/FormatSettings.h"
#include "ui/formatting/NumberFormat.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QMutexLocker>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

namespace fincept::trading {

namespace {
constexpr const char* kUtLog = "UnifiedTrading";

/// Risk-limit gate shared by every UnifiedTrading path that can reach a broker.
/// Returns an empty string when the order is allowed, otherwise the reason it was
/// blocked.
///
/// Every RiskLimits field defaults to "unlimited" (0) with short selling allowed,
/// so an unconfigured install behaves exactly as it did before this gate existed;
/// only an operator who has set a limit can be rejected by it.
///
/// Fails CLOSED: if the check itself throws, the order is refused. A risk gate
/// that could not be evaluated must never read as a pass.
QString risk_block_reason(const QString& symbol, OrderSide side, double quantity, double price, bool paper,
                          const QString& exchange = QString()) {
    try {
        // The currency `price` is quoted in, so money limits compare in their own
        // currency: the exchange's venue currency (NSE INR, LSE GBp), a crypto pair's
        // quote asset; empty when unknown (MCX, CDS, FOREX).
        namespace mk = fincept::core::market;
        const QString exch = exchange.trimmed().toUpper();
        QString price_ccy;
        if (exch == QLatin1String("CRYPTO"))
            price_ccy = fincept::ui::formatting::instrument_for_symbol(symbol.trimmed()).currency;
        else if (const mk::Venue* v = exch.isEmpty() ? nullptr : mk::venue_by_code(exch))
            price_ccy = v->currency;
        QString reason;
        if (workflow::RiskManager::instance().is_order_allowed(symbol, QString::fromLatin1(order_side_str(side)),
                                                               quantity, price, paper, &reason, price_ccy))
            return {};
        return reason.isEmpty() ? QStringLiteral("Blocked by risk limits") : reason;
    } catch (const std::exception& e) {
        LOG_ERROR(kUtLog, logf("Risk check threw, order blocked", {{"symbol", symbol},
                                                                   {"side", order_side_str(side)},
                                                                   {"qty", quantity},
                                                                   {"error", e.what()}}));
        return QStringLiteral("Risk check failed: ") + QString::fromUtf8(e.what());
    } catch (...) {
        LOG_ERROR(kUtLog, logf("Risk check threw, order blocked", {{"symbol", symbol},
                                                                   {"side", order_side_str(side)},
                                                                   {"qty", quantity},
                                                                   {"error", "unknown exception"}}));
        return QStringLiteral("Risk check failed (unknown error)");
    }
}

/// Broker order-rate gate, applied immediately before a live broker call.
/// OrderRateLimiter::acquire() sleeps (QThread::msleep) to space orders out, so it
/// must NEVER run on the GUI thread (P1). The batch paths that actually need it —
/// basket, split, broadcast, algo deployment — all run under QtConcurrent::run.
/// The two known main-thread callers are a single user-initiated approval
/// (ActionCenter) and the MCP tool handler; there we skip the throttle rather than
/// freeze the UI, which is safe because those are one order at a time.
void rate_limit_broker(const QString& broker_id) {
    const auto id = parse_broker_id(broker_id);
    if (!id)
        return; // unknown broker string — nothing registered to throttle
    auto* app = QCoreApplication::instance();
    if (app && QThread::currentThread() == app->thread()) {
        LOG_DEBUG(kUtLog, QString("Order rate-limit skipped for %1 — call is on the GUI thread").arg(broker_id));
        return;
    }
    OrderRateLimiter::instance().acquire(*id);
}

/// Stamp an order's idempotency reference exactly ONCE, at the point it enters
/// the routing layer. A non-empty value is never overwritten, so re-submitting
/// the SAME UnifiedOrder after BrokerHttp's 8 s client-side timeout reaches the
/// broker with the reference it already used — the broker rejects the retry as a
/// duplicate instead of opening a second live position. Minting inside each
/// broker (what make_client_order_ref() does on its own) cannot achieve that,
/// because it produces a fresh value on every attempt.
void stamp_client_order_id(UnifiedOrder& order) {
    if (order.client_order_id.isEmpty())
        order.client_order_id = make_client_order_ref(20);
}

/// The broker adapter of an account-aware call. Every broker-bound path below
/// (orders, cancels, modifies, closes, holdings exits, smart / basket / split /
/// unwind orders, quotes, depth, native-paper detection) resolves its broker HERE.
/// The built-in paper account (BrokerAccount.h) has no broker: it gets nullptr, so
/// each of those paths answers "Broker not found" instead of reaching a broker —
/// and it is local paper anyway (trading mode is always "paper"), so the paper
/// branches serve it before any broker lookup is made.
IBroker* ut_broker_for(const BrokerAccount& account) {
    if (is_builtin_paper_account(account.account_id) || is_builtin_paper_broker(account.broker_id))
        return nullptr;
    return BrokerRegistry::instance().get(account.broker_id);
}

/// True when `account` is in PAPER mode AND that PAPER mode runs on the broker's own paper
/// venue (Alpaca paper-api) instead of the local pt_* simulator: the broker offers native
/// paper and the account's stored credentials are positively that venue's paper environment
/// (IBroker::is_paper_environment).
///
/// Fails CLOSED. BrokerProfile::has_native_paper only says the broker OFFERS paper; the
/// credentials may be live ones (a new account defaults to PAPER mode whatever keys it
/// holds), and sending those a "paper" ticket would place a real order. Anything uncertain
/// — live keys, unidentifiable environment, a broker that has not opted in — answers false,
/// which keeps the local simulator, exactly as before this existed.
bool native_paper_venue(const BrokerAccount& account) {
    if (account.trading_mode != "paper")
        return false;
    auto* broker = ut_broker_for(account);
    if (!broker || !broker->profile().has_native_paper)
        return false; // cheap exit before touching secure storage
    const auto creds = AccountManager::instance().load_credentials(account.account_id);
    return !creds.api_key.isEmpty() && broker->is_paper_environment(creds);
}

/// PAPER mode served by the local pt_* simulator. Everything else — LIVE, or PAPER on a
/// native broker paper venue — goes through the broker adapter.
bool local_paper(const BrokerAccount& account) {
    return account.trading_mode == "paper" && !native_paper_venue(account);
}

/// Guard for every broker call made on behalf of a PAPER-mode account. native_paper_venue()
/// already decided this, but credentials can change between that decision and the call, and
/// a PAPER ticket must never reach a live exchange — so re-verify on the exact credentials
/// about to be used. Returns an empty string when the call may proceed.
QString paper_venue_refusal(const BrokerAccount& account, const IBroker& broker, const BrokerCredentials& creds) {
    if (account.trading_mode != "paper")
        return {};
    if (!creds.api_key.isEmpty() && broker.is_paper_environment(creds))
        return {};
    return QStringLiteral("Refusing to send a PAPER order: this account's credentials are not verified as the "
                          "broker's paper environment");
}

/// Mode tag for a response that went through the broker adapter: "paper" for a PAPER account
/// on the broker's paper venue (the UI mode is preserved), "live" otherwise.
QString broker_mode_tag(const BrokerAccount& account) {
    return account.trading_mode == "paper" ? QStringLiteral("paper") : QStringLiteral("live");
}

/// What a call to an account's broker needs; `refusal` says why there can be none.
/// Do both names mean the same market? "US" stands for all of the US exchanges.
bool ut_same_place(const QString& a, const QString& b) {
    const auto american = [](const QString& name) {
        namespace mk = fincept::core::market;
        const mk::Venue* venue = mk::venue_by_code(name);
        return name.compare(QLatin1String("US"), Qt::CaseInsensitive) == 0 ||
               (venue && venue->country == QLatin1String("US"));
    };
    return a.isEmpty() || b.isEmpty() || a.compare(b, Qt::CaseInsensitive) == 0 ||
           ((a.compare(QLatin1String("US"), Qt::CaseInsensitive) == 0 ||
             b.compare(QLatin1String("US"), Qt::CaseInsensitive) == 0) &&
            american(a) && american(b));
}

struct UtBrokerCall {
    IBroker* broker = nullptr;
    BrokerCredentials creds;
    QString refusal;
};

UtBrokerCall ut_broker_call(const BrokerAccount& account) {
    UtBrokerCall call;
    call.broker = ut_broker_for(account);
    if (!call.broker) {
        call.refusal = "Broker not found: " + account.broker_id;
        return call;
    }
    call.creds = AccountManager::instance().load_credentials(account.account_id);
    call.refusal = paper_venue_refusal(account, *call.broker, call.creds);
    return call;
}

/// The account's own last quote of the order's instrument, if it is a current one; else 0.
double ut_last_quote(const BrokerAccount& account, const UnifiedOrder& order) {
    // Without a live feed quotes are polled; with one, no news for a while means no trade.
    const bool connected = account.state == ConnectionState::Connected;
    const QString listing = order.exchange.isEmpty() ? order.symbol : order.exchange + QLatin1Char(':') + order.symbol;
    auto& hub = datahub::DataHub::instance();
    double newest = 0.0;
    qint64 newest_ms = QDateTime::currentMSecsSinceEpoch() - (connected ? 600'000 : 60'000);
    for (const QString& name : {listing, order.symbol}) {
        const QString topic = broker_topic(account.broker_id, account.account_id, QStringLiteral("quote"), name);
        const qint64 received = hub.last_publish_ms(topic);
        const QVariant value = hub.peek(topic);
        if (received <= newest_ms || !value.canConvert<BrokerQuote>())
            continue;
        const double ltp = value.value<BrokerQuote>().ltp;
        if (std::isfinite(ltp) && ltp > 0.0) {
            newest = ltp;
            newest_ms = received;
        }
    }
    return newest;
}

/// The price a paper MARKET order fills at when its caller named none (baskets, broadcasts, approved
/// orders): the last quote, else a fresh one from the broker; 0 when there is neither. Any thread, but
/// the GUI thread never waits for the broker.
double ut_paper_market_price(const BrokerAccount& account, const UnifiedOrder& order) {
    const double last = ut_last_quote(account, order);
    const auto* app = QCoreApplication::instance();
    if (last > 0.0 || account.state != ConnectionState::Connected || (app && QThread::currentThread() == app->thread()))
        return last;
    IBroker* broker = ut_broker_for(account);
    const QString listing = order.exchange.isEmpty() ? order.symbol : order.exchange + QLatin1Char(':') + order.symbol;
    if (!broker)
        return 0.0;
    const auto quotes = broker->get_quotes(AccountManager::instance().load_credentials(account.account_id), {listing});
    if (!quotes.success || !quotes.data || quotes.data->isEmpty())
        return 0.0;
    const double ltp = quotes.data->first().ltp;
    return std::isfinite(ltp) && ltp > 0.0 ? ltp : 0.0;
}

/// Closes / reversals of a batch share one FX wait budget: the first symbol whose
/// rate is missing may wait (off the GUI thread) up to PaperMarkService::
/// kCloseFxWaitMs; the rest get what is left, so a book of foreign positions with
/// no rate is refused within seconds instead of N x the wait.
class UtCloseFxBudget {
  public:
    UtCloseFxBudget() { clock_.start(); }
    int remaining_ms() const {
        return static_cast<int>(std::max<qint64>(0, PaperMarkService::kCloseFxWaitMs - clock_.elapsed()));
    }

  private:
    QElapsedTimer clock_;
};

// ── Order audit trail (audit.log; policy B.7) ────────────────────────────────
// Broker-routed orders: "Order submitted" when the request leaves the terminal and
// "Order accepted" / "Order rejected" / "Order outcome unknown" when the answer is
// known, paired by client_id. Orders run by the local paper engine are audited by
// PaperTrading itself (Order accepted / rejected / filled / cancelled, venue=paper);
// this file audits the refusals that stop an order before it reaches the engine or a
// broker.
constexpr const char* kUtAudit = "Orders";

/// Account field of an audit line: the built-in paper account by name, any other by
/// its masked id (never the full id).
QString ut_audit_account(const QString& account_id) {
    return is_builtin_paper_account(account_id) ? account_id : log_mask(account_id);
}

QList<LogField> ut_order_fields(const QString& venue, const QString& account_id, const QString& mode,
                                const UnifiedOrder& o) {
    QList<LogField> f{{"venue", venue},
                      {"account", ut_audit_account(account_id)},
                      {"mode", mode},
                      {"symbol", o.symbol},
                      {"exchange", o.exchange},
                      {"side", order_side_str(o.side)},
                      {"type", order_type_str(o.order_type)},
                      {"product", product_to_broker_str(o.product_type)},
                      {"qty", o.quantity},
                      {"price", o.price}};
    if (o.stop_price > 0.0)
        f.append(LogField("trigger", o.stop_price));
    if (!o.client_order_id.isEmpty())
        f.append(LogField("client_id", o.client_order_id));
    if (!o.source.isEmpty())
        f.append(LogField("source", o.source));
    return f;
}

/// An order refused before it reached a broker or the paper engine (validation,
/// freeze limit, no price, no FX rate, no broker / credentials, …).
void ut_audit_rejected(const QString& venue, const QString& account_id, const QString& mode, const UnifiedOrder& o,
                       const QString& reason) {
    auto f = ut_order_fields(venue, account_id, mode, o);
    f.append(LogField("reason", reason));
    LOG_AUDIT(kUtAudit, logf("Order rejected", f));
}

/// RiskManager limit (risk_block_reason) refused the order. The settings-driven gate
/// (OrderValidator::pre_trade_risk) writes its own audit line.
void ut_audit_risk_rejected(const QString& account_id, const QString& mode, const QString& symbol, OrderSide side,
                            double qty, const QString& reason) {
    LOG_AUDIT(kUtAudit, "Risk limit rejected order",
              {{"account", ut_audit_account(account_id)},
               {"mode", mode},
               {"symbol", symbol},
               {"side", order_side_str(side)},
               {"qty", qty},
               {"reason", reason}});
}

void ut_audit_submitted(const QString& venue, const QString& account_id, const QString& mode, const UnifiedOrder& o) {
    LOG_AUDIT(kUtAudit, logf("Order submitted", ut_order_fields(venue, account_id, mode, o)));
}

void ut_audit_outcome(const QString& venue, const QString& account_id, const QString& mode, const UnifiedOrder& o,
                      bool ok, const QString& order_id, const QString& error, qint64 elapsed_ms) {
    QList<LogField> f{{"venue", venue},
                      {"account", ut_audit_account(account_id)},
                      {"mode", mode},
                      {"symbol", o.symbol},
                      {"side", order_side_str(o.side)},
                      {"qty", o.quantity},
                      {"client_id", o.client_order_id}};
    if (!o.source.isEmpty())
        f.append(LogField("source", o.source));
    if (ok) {
        f.append(LogField("order_id", order_id));
        f.append(LogField("elapsed_ms", elapsed_ms));
        LOG_AUDIT(kUtAudit, logf("Order accepted", f));
    } else {
        f.append(LogField("reason", error));
        f.append(LogField("elapsed_ms", elapsed_ms));
        LOG_AUDIT(kUtAudit, logf(outcome_unknown(error) ? QStringLiteral("Order outcome unknown")
                                                        : QStringLiteral("Order rejected"),
                                 f));
    }
}

void ut_record_latency(const BrokerAccount& account, const char* kind, const QString& symbol,
                       const OrderPlaceResponse& result, qint64 elapsed_ms) {
    LatencyTracker::OrderLatency timing;
    timing.order_id = result.order_id;
    timing.account_id = account.account_id;
    timing.broker = account.broker_id;
    timing.symbol = symbol;
    timing.order_type = QString::fromLatin1(kind);
    timing.broker_rtt_ms = static_cast<double>(elapsed_ms);
    timing.total_ms = static_cast<double>(elapsed_ms);
    timing.status = result.success ? QStringLiteral("SUCCESS") : QStringLiteral("FAILED");
    timing.error = privacy::redact_text(result.error).left(300);
    LatencyTracker::instance().record_entry(timing);
}

/// One live cancel / modify / bulk action: the request line, then its outcome.
void ut_audit_action(const char* sentence, const QString& venue, const QString& account_id, const QString& mode,
                     const QList<LogField>& extra) {
    QList<LogField> f{{"venue", venue}, {"account", ut_audit_account(account_id)}, {"mode", mode}};
    f.append(extra);
    LOG_AUDIT(kUtAudit, logf(QLatin1StringView(sentence), f));
}

// ── Approval gate (defence in depth; trading/OrderApprovalRule.h) ────────────
// Callers that know they are automated (algo engine, workflow nodes, broadcast /
// basket dialogs, the F&O chain) consult ActionCenter::should_queue() and queue
// themselves. These entry points make the same decision again from
// UnifiedOrder::source, so an automated order whose caller forgot to route it still
// goes to the approval queue — the same entry (ActionCenter::queue_order, same
// payload, same "queued / not queued" audit lines) — and is never placed directly.

/// Depth of ApprovedOrderScope on this thread (only ActionCenter opens one).
thread_local int ut_approved_depth = 0;

/// The source an order carries from here on: the caller's, or — on the GUI thread,
/// while an agent step is in progress — the agent's (it overrides an empty or
/// screen-set source, never an automated / system one).
QString ut_effective_source(const QString& stated) {
    return approval_rule::effective_source(stated, core::agent::current_agent_order_source());
}

/// The gate's own reduce-only check of an exit-kind order (workflow_exit / algo_exit;
/// approval_rule::ReduceOnly) and why — written to the "Exit order ..." audit line.
struct UtReduceOnlyCheck {
    approval_rule::ReduceOnly verdict = approval_rule::ReduceOnly::Unknown;
    QString reason;
};

/// Does `order` on `account` only reduce an open position, right now? Yes when a
/// position in that symbol is open, the order is on the opposite side and its quantity
/// is at most the position's absolute quantity. The book read is the one the order will
/// meet:
///   local paper — the simulator's book (pt_get_positions). The engine nets an order
///     against the position with the SAME symbol string (the bare symbol this path
///     sends), long / short by side; a row in the other spelling ("EXCH:SYM",
///     trading/PaperBookSymbol.h) is named in the reason, never counted;
///   broker-routed (live, or a verified native paper venue) — the broker's positions,
///     read fresh (one round trip, like close_holding's re-read of the holdings book):
///     symbol as market_symbols_match spells it, and the order's exchange / product
///     where the row carries one. Never on the GUI thread (Unknown): no network wait there.
/// Unknown also when the broker, its credentials or its positions cannot be had, or
/// several open rows match. Resting orders are not counted.
UtReduceOnlyCheck ut_check_reduce_only(const BrokerAccount& account, const UnifiedOrder& order) {
    using RO = approval_rule::ReduceOnly;
    if (!std::isfinite(order.quantity) || !(order.quantity > 0.0) || order.symbol.trimmed().isEmpty())
        return {RO::No, QStringLiteral("the order has no symbol or quantity")};
    // The position this order would reduce: a short for a BUY, a long for a SELL.
    const bool closes_short = order.side == OrderSide::Buy;
    const QString side_txt = QString::fromLatin1(order_side_str(order.side));
    const QString wanted = closes_short ? QStringLiteral("short") : QStringLiteral("long");
    const auto against = [&](const QString& pos_side, double pos_qty, const QString& where) -> UtReduceOnlyCheck {
        const double held = std::abs(pos_qty);
        if (position_is_short(pos_side, pos_qty) != closes_short)
            return {RO::No, QStringLiteral("%1: no open %2 position to reduce — this %3 would add to it")
                                .arg(where, wanted, side_txt)};
        if (order.quantity > held + 1e-9)
            return {RO::No, QStringLiteral("%1: quantity %2 is more than the open %3 position (%4)")
                                .arg(where)
                                .arg(order.quantity)
                                .arg(wanted)
                                .arg(held)};
        return {RO::Yes, QStringLiteral("%1: %2 %3 against an open %4 position of %5")
                             .arg(where, side_txt)
                             .arg(order.quantity)
                             .arg(wanted)
                             .arg(held)};
    };

    if (local_paper(account)) {
        if (account.paper_portfolio_id.isEmpty())
            return {RO::Unknown, QStringLiteral("no paper portfolio for this account")};
        const QString where = QStringLiteral("paper %1").arg(order.symbol);
        const PtPosition* same_side = nullptr;
        const PtPosition* other_spelling = nullptr;
        const auto book = pt_get_positions(account.paper_portfolio_id); // {} when unreadable (logged)
        for (const auto& p : book) {
            if (!(std::abs(p.quantity) > 0.0) || product_from_broker_str(p.product) != order.product_type)
                continue;
            // This order is booked under exactly its own symbol (send_to_simulator)
            // and the engine nets it only against the row stored under that symbol. A row the
            // close / flatten rule reaches in the other spelling ("NSE:X" for an order "X",
            // paper_book::symbol_matches) is NOT reduced by it — the order would open a second
            // position — so such a row never verifies; it only says why.
            if (p.symbol != order.symbol) {
                if (!other_spelling && paper_book::symbol_matches(p.symbol, order.symbol, order.exchange))
                    other_spelling = &p;
                continue;
            }
            if (position_is_short(p.side, p.quantity) == closes_short)
                return against(p.side, p.quantity, where);
            same_side = &p;
        }
        if (same_side)
            return against(same_side->side, same_side->quantity, where);
        if (other_spelling)
            return {RO::No, QStringLiteral("%1: the open position is booked as %2 — an order for %3 does not net "
                                           "against it")
                                .arg(where, other_spelling->symbol, order.symbol)};
        return {RO::No, QStringLiteral("%1: no open position in the paper book").arg(where)};
    }

    IBroker* broker = ut_broker_for(account);
    if (!broker)
        return {RO::Unknown, QStringLiteral("broker not found: %1").arg(account.broker_id)};
    auto* app = QCoreApplication::instance();
    if (app && QThread::currentThread() == app->thread())
        return {RO::Unknown, QStringLiteral("the broker's positions are not read on the GUI thread")};
    const auto creds = AccountManager::instance().load_credentials(account.account_id);
    if (const QString refusal = paper_venue_refusal(account, *broker, creds); !refusal.isEmpty())
        return {RO::Unknown, refusal};
    const auto pr = broker->get_positions(creds);
    if (!pr.success || !pr.data.has_value())
        return {RO::Unknown, QStringLiteral("the broker's positions could not be read (%1)")
                                 .arg(pr.error.isEmpty() ? QStringLiteral("no detail") : pr.error)};
    QVector<BrokerPosition> open;
    for (const auto& p : *pr.data) {
        if (!std::isfinite(p.quantity) || p.quantity == 0.0 || !market_symbols_match(p.symbol, order.symbol))
            continue;
        if (!p.exchange.isEmpty() && !order.exchange.isEmpty() &&
            p.exchange.compare(order.exchange, Qt::CaseInsensitive) != 0)
            continue;
        if (!p.product_type.isEmpty() && broker->product_from_wire(p.product_type) != order.product_type)
            continue;
        open.append(p);
    }
    const QString where = QStringLiteral("%1 %2").arg(account.broker_id, order.symbol);
    if (open.isEmpty())
        return {RO::No, QStringLiteral("%1: no open position at the broker in this symbol / exchange / product")
                            .arg(where)};
    if (open.size() > 1)
        return {RO::Unknown, QStringLiteral("%1: %2 open positions match — cannot tell which one this order reduces")
                                 .arg(where)
                                 .arg(open.size())};
    return against(open.first().side, open.first().quantity, where);
}

/// nullopt = go on and place the order. Otherwise the answer for the caller: queued
/// for approval (nothing sent) or refused. `payload` builds the queue entry's
/// order_data exactly as the explicit callers do. Human / system sources never read
/// the approval mode (no settings read on the ticket path).
///
/// An exit-kind source (workflow_exit / algo_exit) skips approval only when
/// `reduce_only` — this entry point's own check, run here at submission — answers Yes.
/// It runs only where the answer can change the route (Semi-Auto, or no account); in
/// Auto the order is placed either way, so there is no extra position read. Without a
/// `reduce_only` (basket, split) the answer is Unknown: exits are treated like
/// workflow / algo. Either answer is written to the audit trail with its reason.
std::optional<UnifiedOrderResponse> ut_approval_gate(const QString& account_id, const QString& op,
                                                     const QString& source, const QString& mode_tag,
                                                     const std::function<QJsonObject()>& payload,
                                                     const std::function<UtReduceOnlyCheck()>& reduce_only = {}) {
    const bool from_approval = ut_approved_depth > 0;
    if (from_approval || !approval_rule::needs_human_approval(source))
        return std::nullopt;
    const bool mode_known = !account_id.isEmpty();
    const bool semi_auto = mode_known && ActionCenter::instance().should_queue(account_id, op);
    auto verified = approval_rule::ReduceOnly::Unknown;
    if (approval_rule::is_exit_source(source) && (semi_auto || !mode_known)) {
        UtReduceOnlyCheck check;
        if (reduce_only)
            check = reduce_only();
        else
            check.reason = QStringLiteral("this entry point (%1) does not verify reduce-only").arg(op);
        verified = check.verdict;
        QList<LogField> f{{"op", op}, {"mode", mode_tag}, {"source", source}};
        if (mode_known)
            f.prepend(LogField("account", ut_audit_account(account_id)));
        f.append(LogField("reduce_only", approval_rule::reduce_only_name(check.verdict)));
        f.append(LogField("reason", check.reason));
        LOG_AUDIT(kUtAudit, logf(verified == approval_rule::ReduceOnly::Yes
                                     ? QStringLiteral("Exit order verified reduce-only; placed without approval")
                                     : QStringLiteral("Exit order not verified reduce-only; approval rule applies"),
                                 f));
    }
    const auto route = approval_rule::decide(source, semi_auto, from_approval, mode_known, verified);
    if (route == approval_rule::Route::Place)
        return std::nullopt;
    if (route == approval_rule::Route::Refuse) {
        LOG_AUDIT(kUtAudit, "Order rejected",
                  {{"op", op},
                   {"mode", mode_tag},
                   {"source", source},
                   {"reason", "automated order without an account: its approval mode cannot be read"}});
        return UnifiedOrderResponse{false, QString(),
                                    QStringLiteral("Refused: an automated order (%1) needs an account so its approval "
                                                   "mode can be checked — nothing was sent")
                                        .arg(source),
                                    mode_tag};
    }
    // Queue: the caller did not route this automated order itself.
    LOG_WARN(kUtLog, logf("Automated order reached the order path without its approval routing; queued here",
                          {{"account", ut_audit_account(account_id)}, {"op", op}, {"source", source}}));
    const QString pending_id = ActionCenter::instance().queue_order(account_id, op, payload());
    if (pending_id.isEmpty())
        return UnifiedOrderResponse{false, QString(),
                                    QStringLiteral("This account requires approval for %1 orders, and the order could "
                                                   "not be queued for approval — nothing was sent")
                                        .arg(order_source_kind(source)),
                                    mode_tag};
    return UnifiedOrderResponse{false, QString(),
                                QStringLiteral("Queued for approval (Semi-Auto) as %1 — nothing was sent; approve it "
                                               "in the Action Center")
                                    .arg(pending_id),
                                mode_tag};
}
} // namespace

namespace {

/// Why `order` must not go out, or nothing: validity, the workflow risk limits, the user's risk
/// settings and the exchange's largest order. Refusals are audited here.
/// While trading is locked, only what closes a position goes out to a broker. Every order passes this
/// right before it goes: the lock also stops the rest of a split that is under way.
QString ut_lock_objection(const QString& account_id, const UnifiedOrder& order) {
    if (!ActionCenter::instance().trading_locked() || order_source_kind(order.source) == QLatin1String("exit_plan") ||
        OrderValidator::closing_quantity(account_id, order) >= order.quantity - 1e-9)
        return {};
    return QStringLiteral("Trading is locked: only orders that close a position go out. Unlock it in the Action "
                          "Center.");
}

/// Must the terminal see to the stop and target of this entry (ExitPlans)? Else the broker takes them.
bool ut_needs_plan(const IBroker& broker, const UnifiedOrder& order) {
    const bool stop = order.stop_loss > 0.0, target = order.take_profit > 0.0;
    return (stop || target) &&
           (order.trail > 0.0 || !entry_sl_tp_honoured(broker.profile(), order.product_type, stop, target));
}

/// What is wrong with the stop and target of an entry, or nothing.
QString ut_protection_objection(const BrokerAccount& account, const UnifiedOrder& order) {
    const IBroker* broker = ut_broker_for(account);
    if (!broker || !(order.stop_loss > 0.0 || order.take_profit > 0.0))
        return {};
    if (ut_needs_plan(*broker, order) &&
        OrderValidator::closing_quantity(account.account_id, order) >= order.quantity - 1e-9)
        return QStringLiteral("This order closes a position, so there is nothing for its stop-loss and target to "
                              "protect. Clear them, or change the ones of the position.");
    // A market order fills at about the last price: with its stop on the wrong side of that it would be
    // bought and sold again at once.
    const double last = order.order_type == OrderType::Market ? ut_last_quote(account, order) : 0.0;
    if (last > 0.0 && !exit_levels_fit(order.side, last, order.stop_loss, order.take_profit))
        return QStringLiteral("The last price is %1: a %2 order needs its stop-loss %3 that and its target on the "
                              "other side")
            .arg(last)
            .arg(QLatin1String(order.side == OrderSide::Buy ? "buy" : "sell"),
                 QLatin1String(order.side == OrderSide::Buy ? "below" : "above"));
    return {};
}

QString ut_objection(const BrokerAccount& account, const UnifiedOrder& order, bool broker_routed,
                     bool check_freeze = true) {
    const QString& mode = account.trading_mode;
    const QString venue = broker_routed ? account.broker_id : QStringLiteral("paper");
    if (const auto valid = OrderValidator::validate(order); !valid.valid) {
        const QString why = "Validation failed: " + valid.errors.join("; ");
        ut_audit_rejected(venue, account.account_id, mode, order, why);
        return why;
    }
    if (const QString why = risk_block_reason(order.symbol, order.side, order.quantity, order.price,
                                              mode == QLatin1String("paper"), order.exchange);
        !why.isEmpty()) {
        ut_audit_risk_rejected(account.account_id, mode, order.symbol, order.side, order.quantity, why);
        return "Risk check failed: " + why;
    }
    if (const auto gate = OrderValidator::pre_trade_risk(account.account_id, order, broker_routed); !gate.valid)
        return "Risk check failed: " + gate.errors.join("; "); // audited there
    if (broker_routed) {
        QString why = ut_lock_objection(account.account_id, order);
        if (why.isEmpty())
            why = ut_protection_objection(account, order);
        if (!why.isEmpty()) {
            ut_audit_rejected(venue, account.account_id, mode, order, why);
            return why;
        }
    }
    const double most = broker_routed && check_freeze ? UnifiedTrading::largest_order(order.symbol, order.exchange) : 0;
    if (most > 0 && order.quantity > most + 1e-9) {
        ut_audit_rejected(venue, account.account_id, mode, order,
                          QStringLiteral("quantity above the exchange's limit of %1 for one order").arg(most));
        return QStringLiteral("%1 takes at most %2 of %3 in one order: use a split order")
            .arg(order.exchange)
            .arg(most)
            .arg(order.symbol);
    }
    return {};
}

} // namespace

ApprovedOrderScope::ApprovedOrderScope() {
    ++ut_approved_depth;
}

ApprovedOrderScope::~ApprovedOrderScope() {
    --ut_approved_depth;
}

bool ApprovedOrderScope::active() {
    return ut_approved_depth > 0;
}

UnifiedTrading& UnifiedTrading::instance() {
    static UnifiedTrading ut;
    return ut;
}

// ============================================================================
// Order Routing
// ============================================================================

bool UnifiedTrading::uses_native_paper(const QString& account_id) const {
    return native_paper_venue(AccountManager::instance().get_account(account_id));
}

UnifiedOrderResponse UnifiedTrading::place_order(const QString& account_id, const UnifiedOrder& order_in) {
    // Provenance first (every audit line below carries it): the caller's source, or the
    // agent's while an agent step is in progress on the GUI thread.
    UnifiedOrder order = order_in;
    order.source = ut_effective_source(order_in.source);

    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty()) {
        ut_audit_rejected(QString(), account_id, QString(), order, QStringLiteral("account not found"));
        return {false, "", "Account not found: " + account_id, ""};
    }

    // Approval gate (live AND paper): an automated order on a Semi-Auto account goes to
    // the approval queue instead of the broker / simulator — unless it is the execution
    // of an entry a person already approved (ApprovedOrderScope), or an exit-kind order
    // this gate verifies reduce-only against the account's positions right now.
    if (auto gated = ut_approval_gate(
            account_id, QStringLiteral("placeorder"), order.source, account.trading_mode,
            [&order]() { return ActionCenter::serialize_unified_order(order); },
            [&account, &order]() { return ut_check_reduce_only(account, order); }))
        return *gated;
    // What a person sends goes out in as many orders as the exchange needs. An automation follows one
    // order by its number: it is told, and cuts it up itself.
    const bool broker_routed = !local_paper(account);
    const double most = broker_routed && order_source_kind(order.source) == QLatin1String("ticket")
                            ? largest_order(order.symbol, order.exchange)
                            : 0;
    if (const QString why = ut_objection(account, order, broker_routed, most <= 0); !why.isEmpty())
        return {false, "", why, account.trading_mode};
    const QVector<double> pieces = order_pieces(order.quantity, most);
    return pieces.size() == 1 ? send(account, order) : send_in_pieces(account, order, pieces);
}

double UnifiedTrading::largest_order(const QString& symbol, const QString& exchange) {
    static const QSet<QString> kInUnits{"NSE", "BSE", "NFO", "BFO"}; // elsewhere the lists count lots, or grams
    if (!kInUnits.contains(exchange))
        return 0;
    const auto listing = InstrumentService::instance().find_in_any_list(symbol, exchange);
    if (!listing)
        return 0;
    const int limit =
        listing->freeze_quantity > 0 ? listing->freeze_quantity : qty_freeze_limit(listing->name, exchange);
    return limit_in_lots(limit, listing->lot_size);
}

UnifiedOrderResponse UnifiedTrading::send_in_pieces(const BrokerAccount& account, const UnifiedOrder& order,
                                                    const QVector<double>& pieces) {
    UnifiedOrderResponse all{true, {}, {}, account.trading_mode};
    double sent = 0;
    int count = 0;
    double closes = OrderValidator::closing_quantity(account.account_id, order); // of the whole: once
    for (const double quantity : pieces) {
        UnifiedOrder piece = order;
        piece.quantity = quantity;
        piece.client_order_id.clear(); // with the same reference the broker would take it for a copy
        const double part = std::min(closes, quantity);
        closes -= part;
        const auto answer = send(account, piece, part);
        if (!answer.success) {
            all.success = false;
            all.message = QStringLiteral("Only %1 of %2 went out, in %3 orders. The next one: %4")
                              .arg(sent)
                              .arg(order.quantity)
                              .arg(count)
                              .arg(answer.message);
            return all;
        }
        if (all.order_id.isEmpty())
            all.order_id = answer.order_id;
        if (!answer.message.isEmpty())
            all.message = answer.message + QLatin1Char(' ');
        sent += quantity;
        ++count;
    }
    all.message += QStringLiteral("Sent as %1 orders: %2 takes at most %3 in one.")
                       .arg(count)
                       .arg(order.exchange)
                       .arg(pieces.first());
    return all;
}

UnifiedOrderResponse UnifiedTrading::send(const BrokerAccount& account, const UnifiedOrder& order,
                                          std::optional<double> closes) {
    // One reference per order, given here: sent again after a timeout it is still the same order, so
    // the broker refuses the copy instead of opening a second position.
    UnifiedOrder routed = order;
    stamp_client_order_id(routed);
    // PAPER normally means the local simulator; for a broker with a verified paper venue of its own
    // (native_paper_venue) it means that venue, through the same adapter as a live order.
    const auto answer =
        local_paper(account) ? send_to_simulator(account, routed) : send_to_broker(account, routed, closes);
    publish_orders_sent(account.account_id);
    return answer;
}

UnifiedOrderResponse UnifiedTrading::cancel_order(const QString& account_id, const QString& order_id) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, "", "Account not found: " + account_id, ""};

    if (local_paper(account)) {
        try {
            pt_cancel_order(order_id);
            publish_orders_sent(account_id);
            return {true, order_id, "Paper order cancelled", "paper"};
        } catch (const std::exception& e) {
            LOG_WARN(kUtLog, logf("Paper order cancel failed", {{"account", ut_audit_account(account_id)},
                                                                {"order_id", order_id},
                                                                {"error", e.what()}}));
            return {false, "", QString("Cancel failed: %1").arg(e.what()), "paper"};
        }
    }

    const QString mode = broker_mode_tag(account);
    const UtBrokerCall call = ut_broker_call(account);
    ApiResponse<QJsonObject> result{false, std::nullopt, call.refusal};
    if (call.refusal.isEmpty()) {
        rate_limit_broker(account.broker_id);
        ut_audit_action("Order cancel requested", account.broker_id, account_id, mode, {{"order_id", order_id}});
        result = call.broker->cancel_order(call.creds, order_id);
        publish_orders_sent(account_id);
    }
    if (result.success)
        ut_audit_action("Order cancelled", account.broker_id, account_id, mode, {{"order_id", order_id}});
    else
        ut_audit_action(outcome_unknown(result.error) ? "Order cancel outcome unknown" : "Order cancel rejected",
                        account.broker_id, account_id, mode, {{"order_id", order_id}, {"reason", result.error}});
    return {result.success, order_id, result.error, mode};
}

UnifiedOrderResponse UnifiedTrading::change_order(const QString& account_id, const QString& order_id,
                                                  const OrderEdit& edit) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, order_id, "Account not found: " + account_id, ""};
    const bool paper = local_paper(account);
    const QString venue = paper ? QStringLiteral("paper") : account.broker_id;
    const QString mode = paper ? QStringLiteral("paper") : broker_mode_tag(account);

    QList<LogField> fields{{"order_id", order_id}};
    if (edit.type)
        fields.append(LogField("type", order_type_str(*edit.type)));
    if (edit.quantity)
        fields.append(LogField("qty", *edit.quantity));
    if (edit.price)
        fields.append(LogField("price", *edit.price));
    if (edit.stop_price)
        fields.append(LogField("trigger", *edit.stop_price));
    if (!edit.source.isEmpty())
        fields.append(LogField("source", edit.source));
    const auto refused = [&](const QString& reason) -> UnifiedOrderResponse {
        ut_audit_action("Order modify rejected", venue, account_id, mode, fields + QList<LogField>{{"reason", reason}});
        return {false, order_id, reason, mode};
    };
    for (const auto& number : {edit.quantity, edit.price, edit.stop_price}) {
        if (number && (!std::isfinite(*number) || *number < 0.0))
            return refused(QStringLiteral("Invalid quantity or price"));
    }
    if (!edit.type && !edit.quantity && !edit.price && !edit.stop_price)
        return refused(QStringLiteral("Nothing to change"));

    if (paper) {
        const auto orders = pt_get_orders(account.paper_portfolio_id);
        const auto now =
            std::find_if(orders.cbegin(), orders.cend(), [&](const PtOrder& o) { return o.id == order_id; });
        if (now == orders.cend())
            return refused(QStringLiteral("Paper order not found: ") + order_id);
        QString fx_reason;
        if (!PaperMarkService::prepare_symbol_fx(account.paper_portfolio_id, now->symbol, now->exchange, &fx_reason))
            return refused(fx_reason);
        ut_audit_action("Order modify requested", venue, account_id, mode, fields);
        try { // audited by the paper engine from here
            const PtOrder changed =
                pt_modify_order(order_id, edit.quantity.value_or(0.0), edit.price.value_or(0.0),
                                edit.stop_price.value_or(0.0), edit.type ? order_type_str(*edit.type) : "");
            return {true, changed.id, {}, mode};
        } catch (const std::exception& e) {
            return {false, order_id, QString::fromUtf8(e.what()), mode};
        }
    }

    const UtBrokerCall call = ut_broker_call(account);
    if (!call.refusal.isEmpty())
        return refused(call.refusal);
    // Many brokers replace the whole order: they need the parts that stay as well, and those come
    // from the broker's own book, never from a default.
    const QString broker_name = QString::fromLatin1(call.broker->name());
    const auto book = call.broker->get_orders(call.creds);
    if (!book.success || !book.data)
        return refused(
            QStringLiteral("Order %1 was not changed: %2's order book could not be read (%3)")
                .arg(order_id, broker_name, book.error.isEmpty() ? QStringLiteral("no detail") : book.error));
    const auto resting = std::find_if(book.data->cbegin(), book.data->cend(), [&](const BrokerOrderInfo& o) {
        return o.order_id == order_id || (!o.exchange_order_id.isEmpty() && o.exchange_order_id == order_id);
    });
    if (resting == book.data->cend())
        return refused(QStringLiteral("Order %1 is not in %2's order book any more").arg(order_id, broker_name));
    if (order_is_done(resting->status))
        return refused(
            QStringLiteral("Order %1 cannot be changed: it is %2").arg(order_id, order_state(resting->status)));

    OrderChange change;
    change.now = *resting;
    const auto type = edit.type ? edit.type : order_type_from_str(resting->order_type);
    if (!type)
        return refused(QStringLiteral("Order %1 is of a type (%2) that cannot be changed here")
                           .arg(order_id, resting->order_type));
    change.type = *type;
    change.quantity = edit.quantity.value_or(resting->quantity);
    const bool has_limit = change.type == OrderType::Limit || change.type == OrderType::StopLossLimit;
    const bool has_stop = change.type == OrderType::StopLoss || change.type == OrderType::StopLossLimit;
    if (has_limit)
        change.price = edit.price.value_or(resting->price);
    if (has_stop)
        change.stop_price = edit.stop_price.value_or(resting->trigger_price);
    if (change.quantity <= resting->filled_qty)
        return refused(QStringLiteral("%1 of this order has filled already: the new quantity must be larger")
                           .arg(resting->filled_qty));

    // What is still open must pass the same checks as a new order of that size.
    UnifiedOrder open;
    open.symbol = resting->symbol;
    open.exchange = resting->exchange;
    open.side = order_side_from_str(resting->side).value_or(OrderSide::Buy);
    open.order_type = change.type;
    open.quantity = change.quantity - resting->filled_qty;
    open.price = change.price;
    open.stop_price = change.stop_price;
    open.product_type = call.broker->product_from_wire(resting->product_type);
    open.source = ut_effective_source(edit.source);
    if (const auto valid = OrderValidator::validate(open); !valid.valid)
        return refused(valid.errors.join("; "));
    if (const auto gate = OrderValidator::pre_trade_risk(account_id, open, /*broker_routed=*/true); !gate.valid)
        return refused("Risk check failed: " + gate.errors.join("; "));
    if (const QString why = ut_lock_objection(account_id, open); !why.isEmpty())
        return refused(why);

    rate_limit_broker(account.broker_id);
    ut_audit_action("Order modify requested", venue, account_id, mode, fields);
    QElapsedTimer sent;
    sent.start();
    const auto result = call.broker->change_order(call.creds, change);
    ut_record_latency(account, "MODIFY", open.symbol, result, sent.elapsed());
    if (!result.success)
        fields.append(LogField("reason", result.error));
    ut_audit_action(result.success                  ? "Order modified"
                    : outcome_unknown(result.error) ? "Order modify outcome unknown"
                                                    : "Order modify rejected",
                    venue, account_id, mode, fields);
    const QString id_now = result.success && !result.order_id.isEmpty() ? result.order_id : order_id;
    ExitPlans::instance().order_replaced(account_id, order_id, id_now); // its stop waits for the new one
    publish_orders_sent(account_id);
    return {result.success, id_now, result.success ? result.note : result.error, mode};
}

// ============================================================================
// Trigger orders (GTT)
// ============================================================================

namespace {

QList<LogField> ut_gtt_fields(const GttOrder& order, const QString& source) {
    QList<LogField> f{{"symbol", order.symbol},
                      {"exchange", order.exchange},
                      {"type", order.type == GttOrderType::OCO ? "gtt_oco" : "gtt"}};
    for (const GttTrigger& leg : order.triggers) {
        f.append(LogField("side", order_side_str(leg.side)));
        f.append(LogField("qty", leg.quantity));
        f.append(LogField("trigger", leg.trigger_price));
        f.append(LogField("price", leg.limit_price));
    }
    if (!source.isEmpty())
        f.append(LogField("source", source));
    return f;
}

/// Every leg passes the checks of an order; the reason why not, or nothing.
QString ut_gtt_objection(const QString& account_id, const GttOrder& order, const QString& source, bool broker_routed) {
    if (order.triggers.size() != (order.type == GttOrderType::OCO ? 2 : 1))
        return QStringLiteral("A trigger order needs one trigger, or two of which one cancels the other");
    for (const GttTrigger& leg : order.triggers) {
        UnifiedOrder as_order;
        as_order.symbol = order.symbol;
        as_order.exchange = order.exchange;
        as_order.side = leg.side;
        as_order.quantity = leg.quantity;
        as_order.product_type = leg.product;
        as_order.order_type = leg.limit_price > 0.0 ? OrderType::StopLossLimit : OrderType::StopLoss;
        as_order.price = leg.limit_price;
        as_order.stop_price = leg.trigger_price;
        as_order.source = source;
        if (const auto valid = OrderValidator::validate(as_order); !valid.valid)
            return valid.errors.join("; ");
        if (const auto gate = OrderValidator::pre_trade_risk(account_id, as_order, broker_routed); !gate.valid)
            return "Risk check failed: " + gate.errors.join("; ");
        if (const QString why = broker_routed ? ut_lock_objection(account_id, as_order) : QString(); !why.isEmpty())
            return why;
    }
    return {};
}

} // namespace

GttPlaceResponse UnifiedTrading::place_gtt(const QString& account_id, const GttOrder& order, const QString& source_in) {
    const QString source = ut_effective_source(source_in);
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, {}, "Account not found: " + account_id};
    if (auto gated = ut_approval_gate(account_id, QStringLiteral("placegttorder"), source, account.trading_mode,
                                      [&]() { return ActionCenter::serialize_gtt_order(order, source); }))
        return {false, {}, gated->message};

    const bool paper = local_paper(account);
    const QString venue = paper ? QStringLiteral("paper") : account.broker_id;
    const QString mode = paper ? QStringLiteral("paper") : broker_mode_tag(account);
    const QList<LogField> fields = ut_gtt_fields(order, source);
    const auto refused = [&](const QString& reason) -> GttPlaceResponse {
        ut_audit_action("Order rejected", venue, account_id, mode, fields + QList<LogField>{{"reason", reason}});
        return {false, {}, reason};
    };
    if (const QString why = ut_gtt_objection(account_id, order, source, !paper); !why.isEmpty())
        return refused(why);
    if (paper) {
        QString fx_reason;
        if (!PaperMarkService::prepare_symbol_fx(account.paper_portfolio_id, order.symbol, order.exchange, &fx_reason))
            return refused(fx_reason);
        const auto placed = pt_gtt_place(account.paper_portfolio_id, order); // audited there
        if (placed.success)                                                  // so that its symbol is priced from now on
            QMetaObject::invokeMethod(&PaperMarkService::instance(), &PaperMarkService::resync, Qt::QueuedConnection);
        return placed;
    }
    const UtBrokerCall call = ut_broker_call(account);
    if (!call.refusal.isEmpty())
        return refused(call.refusal);
    rate_limit_broker(account.broker_id);
    ut_audit_action("Order submitted", venue, account_id, mode, fields);
    const auto result = call.broker->gtt_place(call.creds, order);
    ut_audit_action(result.success                  ? "Order accepted"
                    : outcome_unknown(result.error) ? "Order outcome unknown"
                                                    : "Order rejected",
                    venue, account_id, mode,
                    fields + QList<LogField>{result.success ? LogField("order_id", result.gtt_id)
                                                            : LogField("reason", result.error)});
    return result;
}

ApiResponse<GttOrder> UnifiedTrading::modify_gtt(const QString& account_id, const QString& gtt_id,
                                                 const GttOrder& order, const QString& source_in) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};
    const bool paper = local_paper(account);
    const QString venue = paper ? QStringLiteral("paper") : account.broker_id;
    const QString mode = paper ? QStringLiteral("paper") : broker_mode_tag(account);
    const QString source = ut_effective_source(source_in);
    const QList<LogField> fields = QList<LogField>{{"order_id", gtt_id}} + ut_gtt_fields(order, source);
    const auto refused = [&](const QString& reason) -> ApiResponse<GttOrder> {
        ut_audit_action("Order modify rejected", venue, account_id, mode, fields + QList<LogField>{{"reason", reason}});
        return {false, std::nullopt, reason};
    };
    if (const QString why = ut_gtt_objection(account_id, order, source, !paper); !why.isEmpty())
        return refused(why);
    if (paper) {
        try {
            return {true, pt_gtt_modify(account.paper_portfolio_id, gtt_id, order), {}};
        } catch (const std::exception& e) {
            return refused(QString::fromUtf8(e.what()));
        }
    }
    const UtBrokerCall call = ut_broker_call(account);
    if (!call.refusal.isEmpty())
        return refused(call.refusal);
    rate_limit_broker(account.broker_id);
    ut_audit_action("Order modify requested", venue, account_id, mode, fields);
    auto result = call.broker->gtt_modify(call.creds, gtt_id, order);
    if (!result.success)
        return refused(result.error);
    ut_audit_action("Order modified", venue, account_id, mode, fields);
    return result;
}

ApiResponse<QJsonObject> UnifiedTrading::cancel_gtt(const QString& account_id, const QString& gtt_id) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};
    if (local_paper(account)) {
        try {
            pt_gtt_cancel(account.paper_portfolio_id, gtt_id);
            return {true, QJsonObject{}, {}};
        } catch (const std::exception& e) {
            return {false, std::nullopt, QString::fromUtf8(e.what())};
        }
    }
    const QString mode = broker_mode_tag(account);
    const UtBrokerCall call = ut_broker_call(account);
    const QList<LogField> fields{{"order_id", gtt_id}, {"type", "gtt"}};
    ApiResponse<QJsonObject> result{false, std::nullopt, call.refusal};
    if (call.refusal.isEmpty()) {
        rate_limit_broker(account.broker_id);
        ut_audit_action("Order cancel requested", account.broker_id, account_id, mode, fields);
        result = call.broker->gtt_cancel(call.creds, gtt_id);
    }
    ut_audit_action(result.success                  ? "Order cancelled"
                    : outcome_unknown(result.error) ? "Order cancel outcome unknown"
                                                    : "Order cancel rejected",
                    account.broker_id, account_id, mode,
                    result.success ? fields : fields + QList<LogField>{{"reason", result.error}});
    return result;
}

ApiResponse<QVector<BrokerOrderInfo>> UnifiedTrading::order_book(const QString& account_id) {
    const UtBrokerCall call = ut_broker_call(AccountManager::instance().get_account(account_id));
    if (!call.refusal.isEmpty())
        return {false, std::nullopt, call.refusal};
    return call.broker->get_orders(call.creds);
}

ApiResponse<double> UnifiedTrading::quantity_held(const QString& account_id, const QString& symbol,
                                                  const QString& exchange, const QString& product) {
    const UtBrokerCall call = ut_broker_call(AccountManager::instance().get_account(account_id));
    if (!call.refusal.isEmpty())
        return {false, std::nullopt, call.refusal};
    const auto positions = call.broker->get_positions(call.creds);
    if (!positions.success || !positions.data)
        return {false, std::nullopt, positions.error};
    double held = 0;
    for (const BrokerPosition& p : *positions.data) {
        // A share is the same on either exchange, as among the holdings below.
        const bool same_place = ut_same_place(p.exchange, exchange) || product_is_delivery(product);
        const bool same_product = p.product_type.isEmpty() || product.isEmpty() ||
                                  call.broker->product_from_wire(p.product_type) == product_from_broker_str(product);
        if (p.symbol == symbol && same_place && same_product)
            held += signed_quantity(p);
    }
    if (product.isEmpty() || product_is_delivery(product)) {
        const auto holdings = call.broker->get_holdings(call.creds);
        if (!holdings.success || !holdings.data)
            return {false, std::nullopt, holdings.error};
        for (const BrokerHolding& h : *holdings.data)
            held += h.symbol == symbol ? h.quantity : 0; // a share is the same on either exchange
    }
    return {true, held, {}};
}

ApiResponse<QVector<GttOrder>> UnifiedTrading::list_gtts(const QString& account_id) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};
    if (local_paper(account))
        return {true, pt_gtt_list(account.paper_portfolio_id), {}};
    const UtBrokerCall call = ut_broker_call(account);
    if (!call.refusal.isEmpty())
        return {false, std::nullopt, call.refusal};
    return call.broker->gtt_list(call.creds);
}

UnifiedOrderResponse UnifiedTrading::send_to_simulator(const BrokerAccount& account, const UnifiedOrder& order) {
    const QString paper = QStringLiteral("paper");
    const QString& portfolio_id = account.paper_portfolio_id;
    if (portfolio_id.isEmpty()) {
        ut_audit_rejected(paper, account.account_id, paper, order,
                          QStringLiteral("no paper portfolio for this account"));
        return {false, "", "No paper portfolio for this account", paper};
    }
    const bool is_market = order.order_type == OrderType::Market;
    const double price = is_market && !(order.price > 0.0) ? ut_paper_market_price(account, order) : order.price;
    if (is_market && !(price > 0.0)) {
        ut_audit_rejected(paper, account.account_id, paper, order,
                          QStringLiteral("no current price for a market fill"));
        return {false, "",
                QStringLiteral("There is no current price of %1 to fill a market order at. Wait for quotes, or use a "
                               "limit order.")
                    .arg(order.symbol),
                paper};
    }

    // Cash is booked in the book's currency at the symbol's rate, never at 1:1: an entry waits for a
    // rate, an exit may use the last one known.
    const QString product = product_to_broker_str(order.product_type);
    bool only_closes = false;
    for (const PtPosition& p : pt_get_positions(portfolio_id))
        only_closes =
            only_closes || (p.symbol == order.symbol && product_from_broker_str(p.product) == order.product_type &&
                            closing_side_for_position(p.side, p.quantity) == order.side &&
                            order.quantity <= std::abs(p.quantity) + 1e-9);
    QString fx_reason;
    if (!(only_closes ? PaperMarkService::prepare_close_fx(portfolio_id, order.symbol, order.exchange,
                                                           PaperMarkService::kCloseFxWaitMs, &fx_reason)
                      : PaperMarkService::prepare_symbol_fx(portfolio_id, order.symbol, order.exchange, &fx_reason)))
        return {false, "", fx_reason, paper}; // audited there

    if (!only_closes) {
        const auto worth = contract_worth(account.broker_id, order.exchange, order.symbol);
        if (!worth)
            return {false, "",
                    QStringLiteral("The contract size of %1 is not known, so its result cannot be simulated.")
                        .arg(order.symbol),
                    paper};
        pt_set_contract_worth(portfolio_id, order.symbol, *worth);
    }

    try {
        const auto positive = [](double v) { return v > 0.0 ? std::optional(v) : std::nullopt; };
        // The bare symbol: positions are priced under it (PaperMarkService), the exchange beside it.
        const PtOrder placed = pt_place_order(
            portfolio_id, order.symbol, order_side_str(order.side), order_type_str(order.order_type), order.quantity,
            positive(price), positive(order.stop_price), /*reduce_only=*/false, order.exchange, product, order.source);
        if (is_market)
            pt_fill_order(placed.id, price);
        else
            OrderMatcher::instance().add_order(placed);
        if (order.stop_loss > 0.0 || order.take_profit > 0.0)
            ExitPlans::instance().add_paper(portfolio_id, placed.id, order.stop_loss, order.take_profit, order.trail);
        // Its symbol needs prices from now on.
        QMetaObject::invokeMethod(&PaperMarkService::instance(), &PaperMarkService::resync, Qt::QueuedConnection);
        return {true, placed.id, {}, paper};
    } catch (const std::exception& e) {
        // An engine refusal (margin, market hours) is already in the audit trail; this
        // line adds the account and covers a failed fill.
        LOG_WARN(kUtLog, logf("Paper order failed", {{"account", ut_audit_account(account.account_id)},
                                                     {"symbol", order.symbol},
                                                     {"side", order_side_str(order.side)},
                                                     {"qty", order.quantity},
                                                     {"error", e.what()}}));
        return {false, "", QString("Paper order failed: %1").arg(e.what()), paper};
    }
}

UnifiedOrderResponse UnifiedTrading::send_to_broker(const BrokerAccount& account, const UnifiedOrder& order,
                                                    std::optional<double> closes) {
    const QString& account_id = account.account_id;
    const QString mode = broker_mode_tag(account);
    const UtBrokerCall call = ut_broker_call(account);
    const auto refused = [&](const QString& reason, const QString& text) -> UnifiedOrderResponse {
        ut_audit_rejected(account.broker_id, account_id, mode, order, reason);
        return {false, "", text, mode};
    };
    if (!call.refusal.isEmpty())
        return refused(call.refusal, call.refusal);
    if (call.creds.access_token.isEmpty())
        return refused(QStringLiteral("no access token; the account is not signed in"),
                       "No credentials for account " + account.display_name + ". Please authenticate.");
    if (const QString why = ut_lock_objection(account_id, order); !why.isEmpty())
        return refused(why, why);

    // A stop and target the broker does not take with the entry follow when it has filled; so does a
    // stop that is to move. They are stored first: whatever happens now, the position is not forgotten.
    UnifiedOrder sent = order;
    qint64 plan_id = 0;
    if (ut_needs_plan(*call.broker, order)) {
        sent.stop_loss = sent.take_profit = sent.trail = 0.0;
        ExitPlan plan;
        plan.account_id = account_id;
        plan.symbol = order.symbol;
        plan.exchange = order.exchange;
        plan.product = product_to_broker_str(order.product_type);
        plan.instrument_token = order.instrument_token;
        plan.entry_side = order.side;
        plan.stop = order.stop_loss;
        plan.target = order.take_profit;
        plan.trail = order.trail;
        plan.method = exit_method(ExitPlans::means_for(account_id, plan.product), plan.stop, plan.target);
        plan.ordered = order.quantity;
        plan.netted = closes.value_or(OrderValidator::closing_quantity(account_id, order));
        if (plan.netted < order.quantity - 1e-9) { // else this piece only closes
            plan_id = ExitPlans::instance().expect(plan);
            if (plan_id == 0)
                return refused(QStringLiteral("its stop and target could not be stored"),
                               QStringLiteral("The order was not sent, because its stop-loss and target could not be "
                                              "saved. Check the free space on your disk."));
        }
    }

    // Space orders out to the broker's published per-second cap. Without this a
    // broadcast / basket / algo loop fires as fast as the network allows and the
    // API key gets throttled or banned mid-batch.
    rate_limit_broker(account.broker_id);
    ut_audit_submitted(account.broker_id, account_id, mode, order);
    const double arrival = ut_last_quote(account, order);
    const qint64 sent_ms = QDateTime::currentMSecsSinceEpoch();
    QElapsedTimer clock;
    clock.start();
    const auto result = call.broker->place_order(call.creds, sent);
    ut_audit_outcome(account.broker_id, account_id, mode, order, result.success, result.order_id, result.error,
                     clock.elapsed());
    ut_record_latency(account, "PLACE", order.symbol, result, clock.elapsed());
    if (plan_id > 0) {
        auto& exits = ExitPlans::instance();
        if (result.success)
            exits.entry_accepted(plan_id, result.order_id);
        else if (outcome_unknown(result.error))
            exits.entry_unanswered(plan_id);
        else
            exits.entry_refused(plan_id);
    }
    if (result.success && arrival > 0.0) {
        const auto kept = SentOrderRepository::instance().insert(
            {account_id, result.order_id, sent_ms, arrival, order.price, order.stop_price});
        if (kept.is_err())
            LOG_WARN(kUtLog, logf("The price an order went out at was not kept",
                                  {{"order_id", result.order_id}, {"error", QString::fromStdString(kept.error())}}));
    }
    QString message = result.success ? result.note : result.error;
    if (!result.success && plan_id > 0 && outcome_unknown(result.error))
        message += QStringLiteral(" If the order is there, its stop-loss and target follow by themselves.");
    return {result.success, result.order_id, message, mode};
}

// ============================================================================
// Broadcast Order (multi-account simultaneous placement)
// ============================================================================

QVector<UnifiedTrading::BroadcastResult> UnifiedTrading::broadcast_order(const QStringList& account_ids,
                                                                         const UnifiedOrder& order) {
    QVector<BroadcastResult> results;
    results.reserve(account_ids.size());

    for (const auto& acct_id : account_ids) {
        auto account = AccountManager::instance().get_account(acct_id);
        if (account.account_id.isEmpty()) {
            results.append({acct_id, "Unknown", {false, "", "Account not found", ""}});
            continue;
        }
        auto response = place_order(acct_id, order);
        results.append({acct_id, account.display_name, response});
    }

    return results;
}

// ============================================================================
// Phase 1: Bulk Operations (OpenAlgo bridge)
// ============================================================================

namespace {

/// Every order that is not done yet, but for these.
ApiResponse<CancelAllResult> ut_cancel_all_but(const UtBrokerCall& call, const QSet<QString>& keep) {
    const auto book = call.broker->get_orders(call.creds);
    if (!book.success || !book.data)
        return {false, std::nullopt, book.error};
    CancelAllResult result;
    for (const BrokerOrderInfo& order : *book.data) {
        if (order_is_done(order.status))
            continue;
        if (keep.contains(order.order_id)) {
            ++result.kept;
            continue;
        }
        ++result.total_attempted;
        rate_limit_broker(call.broker->profile().id);
        const auto answer = call.broker->cancel_order(call.creds, order.order_id);
        if (answer.success)
            result.canceled_order_ids.append(order.order_id);
        else
            result.failed.append({order.order_id, answer.error});
    }
    return {true, result, {}};
}

} // namespace

ApiResponse<CancelAllResult> UnifiedTrading::cancel_all_orders(const QString& account_id) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    const bool paper = local_paper(account);
    const QString venue = paper ? QStringLiteral("paper") : account.broker_id;
    const QString mode = paper ? QStringLiteral("paper") : broker_mode_tag(account);
    ApiResponse<CancelAllResult> done;
    if (paper) {
        CancelAllResult result;
        for (const auto& order : pt_get_orders(account.paper_portfolio_id, "pending")) {
            result.total_attempted++;
            try {
                pt_cancel_order(order.id);
                result.canceled_order_ids.append(order.id);
            } catch (const std::exception& e) {
                result.failed.append({order.id, QString::fromUtf8(e.what())});
                LOG_WARN(kUtLog, logf("Cancel-all could not cancel a paper order",
                                      {{"account", ut_audit_account(account_id)}, {"order_id", order.id}}));
            }
        }
        done = {true, result, {}};
    } else {
        const UtBrokerCall call = ut_broker_call(account);
        if (!call.refusal.isEmpty()) {
            done = {false, std::nullopt, call.refusal};
        } else {
            ut_audit_action("Cancel all orders requested", venue, account_id, mode, {});
            const QSet<QString> exits = ExitPlans::instance().exit_orders_of(account_id);
            done = exits.isEmpty() ? call.broker->cancel_all_orders(call.creds) : ut_cancel_all_but(call, exits);
        }
    }
    publish_orders_sent(account_id);
    if (done.success && done.data)
        ut_audit_action("Cancel all orders finished", venue, account_id, mode,
                        {{"cancelled", static_cast<int>(done.data->canceled_order_ids.size())},
                         {"cancel_failed", static_cast<int>(done.data->failed.size())},
                         {"stops_kept", done.data->kept}});
    else
        ut_audit_action("Cancel all orders failed", venue, account_id, mode, {{"reason", done.error}});
    return done;
}

namespace {

/// Close one position of the simulator at its last price.
ApiResponse<OrderPlaceResponse> ut_close_paper(const BrokerAccount& account, const PtPosition& pos,
                                               const QString& source, int fx_wait_ms) {
    // Shorts are stored with a positive quantity: `side` says which way to go.
    const QString side = position_is_short(pos.side, pos.quantity) ? QStringLiteral("buy") : QStringLiteral("sell");
    const double fill = pos.current_price > 0.0 ? pos.current_price : pos.entry_price;
    // The cash factor of a foreign-currency position lives in memory only (unset after a
    // restart). With no rate the exit is refused with the reason, never booked at 1:1.
    QString fx_reason;
    if (!PaperMarkService::prepare_close_fx(account.paper_portfolio_id, pos.symbol, pos.exchange, fx_wait_ms,
                                            &fx_reason))
        return {false, std::nullopt, fx_reason}; // audited there
    try {
        const auto order =
            pt_place_order(account.paper_portfolio_id, pos.symbol, side, "market", std::abs(pos.quantity), fill,
                           std::nullopt, /*reduce_only=*/true, pos.exchange, pos.product, source);
        pt_fill_order(order.id, fill);
        return {true, OrderPlaceResponse{true, order.id, {}}, {}};
    } catch (const std::exception& e) {
        LOG_WARN(kUtLog, logf("Paper position close failed", {{"account", ut_audit_account(account.account_id)},
                                                              {"symbol", pos.symbol},
                                                              {"qty", std::abs(pos.quantity)},
                                                              {"error", e.what()}}));
        return {false, std::nullopt, QString("Close failed: %1").arg(e.what())};
    }
}

/// `row` as the broker lists it now; with a quantity of 0 when it is gone.
ApiResponse<BrokerPosition> ut_read_again(const UtBrokerCall& call, const BrokerPosition& row) {
    const auto book = call.broker->get_positions(call.creds);
    if (!book.success || !book.data)
        return {false, std::nullopt, book.error.isEmpty() ? QStringLiteral("no detail") : book.error};
    for (const BrokerPosition& now : *book.data) {
        if (now.symbol == row.symbol && now.exchange == row.exchange && now.product_type == row.product_type &&
            now.instrument_token == row.instrument_token &&
            position_is_short(now.side, now.quantity) == position_is_short(row.side, row.quantity))
            return {true, now, {}};
    }
    BrokerPosition gone = row;
    gone.quantity = 0;
    return {true, gone, {}};
}

/// Closing orders this terminal has sent for a position, until the broker's book says they are done: with a
/// second one beside them the position would be turned around.
class UtClosingOrders {
  public:
    static UtClosingOrders& instance() {
        static UtClosingOrders orders;
        return orders;
    }
    void sent(const QString& position, const QStringList& order_ids) {
        QMutexLocker lock(&mutex_);
        for (const QString& id : order_ids) {
            if (!id.isEmpty())
                open_[position] << id;
        }
    }
    /// Why nothing may go out now, or nothing. BLOCKING.
    QString objection(const QString& position, const UtBrokerCall& call) {
        QStringList ids;
        {
            QMutexLocker lock(&mutex_);
            ids = open_.value(position);
        }
        if (ids.isEmpty())
            return {};
        const auto book = call.broker->get_orders(call.creds);
        if (!book.success || !book.data)
            return QStringLiteral(
                       "An order that closes it has gone out already, and the order book cannot be read (%1). "
                       "Look at your orders at the broker.")
                .arg(book.error);
        QStringList waiting;
        for (const BrokerOrderInfo& order : *book.data) {
            if (ids.contains(order.order_id) && !order_is_done(order.status))
                waiting << order.order_id;
        }
        QMutexLocker lock(&mutex_);
        if (waiting.isEmpty())
            open_.remove(position);
        return waiting.isEmpty()
                   ? QString()
                   : QStringLiteral("Order %1 that closes it is still open. Cancel that one first, or wait "
                                    "until it has filled.")
                         .arg(waiting.join(QStringLiteral(", ")));
    }

  private:
    QMutex mutex_;
    QHash<QString, QStringList> open_;
};

QString ut_position_name(const BrokerAccount& account, const QString& symbol, const QString& exchange,
                         ProductType product) {
    return QStringList{account.account_id, exchange.toUpper(), symbol.toUpper(),
                       QString::fromLatin1(product_to_broker_str(product))}
        .join(QLatin1Char('|'));
}

/// Close one position just read from the broker. Its own stop and target go first, and come back when
/// the close does not come about.
ApiResponse<OrderPlaceResponse> ut_close_at_broker(const BrokerAccount& account, const UtBrokerCall& call,
                                                   BrokerPosition row, const QString& source) {
    auto& exits = ExitPlans::instance();
    UnifiedOrder order = call.broker->closing_order(row); // for the audit trail
    order.source = source;
    const auto plans =
        exits.make_way(account.account_id, row.symbol, row.exchange, product_to_broker_str(order.product_type));
    const QString position = ut_position_name(account, row.symbol, row.exchange, order.product_type);
    if (const QString why = UtClosingOrders::instance().objection(position, call); !why.isEmpty()) {
        exits.put_back(plans, why);
        return {false, std::nullopt, why};
    }
    const QString mode = broker_mode_tag(account);
    if (!plans.isEmpty()) { // one of them may have filled at the last moment
        const auto now = ut_read_again(call, row);
        if (!now.success || !now.data) {
            exits.put_back(plans, QStringLiteral("The position could not be read: %1").arg(now.error));
            return {false, std::nullopt,
                    QStringLiteral("The position could not be read again (%1): nothing was closed, and its stop-loss "
                                   "and target go in again.")
                        .arg(now.error)};
        }
        if (now.data->quantity == 0) {
            exits.closed_already(plans);
            return {true,
                    OrderPlaceResponse{true, {}, {}, QStringLiteral("Its stop-loss or target has just closed it.")},
                    {}};
        }
        row = *now.data;
        order.quantity = std::abs(row.quantity);
    }
    OrderPlaceResponse result;
    QStringList accepted;
    double closed = 0;
    for (const double quantity :
         order_pieces(order.quantity, UnifiedTrading::largest_order(row.symbol, row.exchange))) {
        BrokerPosition part = row;
        part.quantity = row.quantity < 0 ? -quantity : quantity;
        order.quantity = quantity;
        rate_limit_broker(account.broker_id);
        ut_audit_submitted(account.broker_id, account.account_id, mode, order);
        QElapsedTimer clock;
        clock.start();
        result = call.broker->close(call.creds, part);
        ut_audit_outcome(account.broker_id, account.account_id, mode, order, result.success, result.order_id,
                         result.error, clock.elapsed());
        ut_record_latency(account, "CLOSE", row.symbol, result, clock.elapsed());
        if (!result.success)
            break;
        accepted << result.order_id;
        closed += quantity;
    }
    UtClosingOrders::instance().sent(position, accepted);
    if (result.success) {
        exits.closing_by(plans, accepted);
        return {true, result, {}};
    }
    const bool unanswered = outcome_unknown(result.error);
    if (accepted.isEmpty() && !unanswered)
        exits.put_back(plans, result.error);
    else
        exits.closing_by(plans, accepted, unanswered ? ExitPlans::Closes::Unanswered : ExitPlans::Closes::Part);
    QString error = result.error;
    if (closed > 0)
        error = QStringLiteral("Only %1 of %2 closed. The rest: %3").arg(closed).arg(std::abs(row.quantity)).arg(error);
    if (!plans.isEmpty())
        error += QStringLiteral(" Its stop-loss and target go in again for what is left.");
    return {false, std::nullopt, error};
}

/// In India nobody is short in the delivery product: such a row is shares sold from the holdings today,
/// and buying them back is not closing.
bool ut_sold_from_holdings(const BrokerAccount& account, const UtBrokerCall& call, const BrokerPosition& row) {
    return position_is_short(row.side, row.quantity) && InstrumentService::instance().has_list(account.broker_id) &&
           call.broker->product_from_wire(row.product_type) == ProductType::Delivery;
}

} // namespace

ApiResponse<CloseAllResult> UnifiedTrading::close_all_positions(const QString& account_id, Positions which) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    const bool paper = local_paper(account);
    const QString venue = paper ? QStringLiteral("paper") : account.broker_id;
    const QString mode = paper ? QStringLiteral("paper") : broker_mode_tag(account);
    CloseAllResult result;
    const auto count = [&result](const QString& symbol, const ApiResponse<OrderPlaceResponse>& answer) {
        result.total_positions++;
        if (answer.success)
            result.closed_symbols.append(symbol);
        else
            result.failed.append({symbol, answer.error});
    };
    // A sold option goes before the bought one that covers it.
    const auto shorts_first = [](const auto& a, const auto& b) {
        return position_is_short(a.side, a.quantity) && !position_is_short(b.side, b.quantity);
    };

    if (paper) {
        auto positions = pt_get_positions(account.paper_portfolio_id);
        std::stable_sort(positions.begin(), positions.end(), shorts_first);
        const UtCloseFxBudget fx_budget;
        for (const auto& pos : std::as_const(positions)) {
            if (pos.quantity != 0 && (which == Positions::All || !product_is_delivery(pos.product)))
                count(pos.symbol, ut_close_paper(account, pos, {}, fx_budget.remaining_ms()));
        }
    } else {
        const UtBrokerCall call = ut_broker_call(account);
        auto book = call.refusal.isEmpty() ? call.broker->get_positions(call.creds)
                                           : ApiResponse<QVector<BrokerPosition>>{false, std::nullopt, call.refusal};
        if (!book.success || !book.data) {
            const QString why = book.error.isEmpty() ? QStringLiteral("the positions could not be read") : book.error;
            ut_audit_action("Close all positions rejected", venue, account_id, mode, {{"reason", why}});
            return {false, std::nullopt, why};
        }
        ut_audit_action("Close all positions requested", venue, account_id, mode, {});
        std::stable_sort(book.data->begin(), book.data->end(), shorts_first);
        for (const auto& row : std::as_const(*book.data)) {
            if (row.quantity != 0 && !ut_sold_from_holdings(account, call, row) &&
                (which == Positions::All || call.broker->product_from_wire(row.product_type) != ProductType::Delivery))
                count(row.symbol, ut_close_at_broker(account, call, row, {}));
        }
    }
    publish_orders_sent(account_id);
    ut_audit_action("Close all positions finished", venue, account_id, mode,
                    {{"closed", static_cast<int>(result.closed_symbols.size())},
                     {"close_failed", static_cast<int>(result.failed.size())}});
    return {true, result, {}};
}

ApiResponse<OrderPlaceResponse> UnifiedTrading::close_position(const QString& account_id, const QString& symbol,
                                                               const QString& exchange, const QString& product_type,
                                                               const QString& source) {
    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    // No approval gate: this is the engine's own close path — the whole position, on the
    // opposite side, so an exit-kind source is reduce-only by construction
    // (OrderApprovalRule.h) and "closeposition" is an immediate op
    // (ActionCenter::immediate_ops).
    if (local_paper(account)) {
        for (const auto& pos : pt_get_positions(account.paper_portfolio_id)) {
            // The bare symbol or "EXCH:SYM"; the close goes on the row's own symbol, so it nets
            // against that row.
            if (pos.quantity == 0 || !paper_book::symbol_matches(pos.symbol, symbol, exchange) ||
                (!product_type.isEmpty() &&
                 product_from_broker_str(pos.product) != product_from_broker_str(product_type)))
                continue;
            const auto closed = ut_close_paper(account, pos, source, PaperMarkService::kCloseFxWaitMs);
            publish_orders_sent(account_id);
            return closed;
        }
        return {false, std::nullopt, "Position not found"};
    }

    const QString mode = broker_mode_tag(account);
    const auto refused = [&](const QString& reason) -> ApiResponse<OrderPlaceResponse> {
        ut_audit_action("Position close refused", account.broker_id, account_id, mode,
                        {{"symbol", symbol},
                         {"exchange", exchange},
                         {"product", product_type},
                         {"source", source},
                         {"reason", reason}});
        return {false, std::nullopt, reason};
    };
    const UtBrokerCall call = ut_broker_call(account);
    if (!call.refusal.isEmpty())
        return refused(call.refusal);
    const auto book = call.broker->get_positions(call.creds);
    if (!book.success || !book.data)
        return refused(QStringLiteral("The broker's positions could not be read (%1), nothing was closed")
                           .arg(book.error.isEmpty() ? QStringLiteral("no detail") : book.error));
    // The row with exactly this product first: MetaTrader's rows are told apart by the ticket in it.
    QVector<BrokerPosition> rows = *book.data;
    std::stable_partition(rows.begin(), rows.end(), [&](const BrokerPosition& row) {
        return row.product_type.compare(product_type, Qt::CaseInsensitive) == 0;
    });
    for (const auto& row : std::as_const(rows)) {
        const bool same_product =
            product_type.isEmpty() || row.product_type.compare(product_type, Qt::CaseInsensitive) == 0 ||
            call.broker->product_from_wire(row.product_type) == call.broker->product_from_wire(product_type);
        if (row.quantity == 0 || row.symbol != symbol || !same_product || !ut_same_place(row.exchange, exchange))
            continue;
        if (ut_sold_from_holdings(account, call, row))
            return refused(QStringLiteral("%1 %2 were sold from your holdings today: there is no position to close")
                               .arg(std::abs(row.quantity))
                               .arg(symbol));
        const auto closed = ut_close_at_broker(account, call, row, source);
        publish_orders_sent(account_id);
        return closed;
    }
    return refused(QStringLiteral("Position not found"));
}

ApiResponse<OrderPlaceResponse> UnifiedTrading::close_holding(const QString& account_id, const QString& symbol,
                                                              const QString& exchange, double quantity) {
    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    // The local simulator keeps delivery exposure as CNC positions — its own close path
    // already handles them (opposite side, reduce-only, full position).
    if (local_paper(account))
        return close_position(account_id, symbol, exchange, QStringLiteral("CNC"));

    // Every refusal below is an exit the user asked for that was not sent: audited with
    // its reason (the sell itself goes through place_order, which audits it).
    const auto refused = [&](const QString& reason) -> ApiResponse<OrderPlaceResponse> {
        ut_audit_action("Holding exit refused", account.broker_id, account_id, broker_mode_tag(account),
                        {{"symbol", symbol}, {"exchange", exchange}, {"qty", quantity}, {"reason", reason}});
        return {false, std::nullopt, reason};
    };

    if (symbol.trimmed().isEmpty() || exchange.trimmed().isEmpty())
        return refused(QStringLiteral("Holding exit refused: symbol and exchange are required"));
    if (!std::isfinite(quantity) || quantity <= 0.0)
        return refused(
            QString("Holding exit refused for %1: no quantity to sell — refresh holdings and retry").arg(symbol));

    auto* broker = ut_broker_for(account);
    if (!broker)
        return refused("Broker not found: " + account.broker_id);
    auto creds = AccountManager::instance().load_credentials(account_id);
    if (const QString refusal = paper_venue_refusal(account, *broker, creds); !refusal.isEmpty())
        return refused(refusal);

    // Re-read the broker's holdings book (truth, not the blotter snapshot) so a holding
    // that was sold elsewhere, or shrank, is never oversold — on a broker that allows it
    // an oversell opens a short.
    const auto hr = broker->get_holdings(creds);
    if (!hr.success || !hr.data.has_value())
        return refused(QString("Holding exit refused for %1: the broker's holdings could not be read (%2)")
                           .arg(symbol, hr.error.isEmpty() ? QStringLiteral("no detail") : hr.error));
    const BrokerHolding* held = nullptr;
    for (const auto& h : *hr.data) {
        if (h.symbol != symbol)
            continue;
        // Some adapters (Alpaca) report holdings without an exchange; match on symbol then.
        if (!h.exchange.isEmpty() && h.exchange.compare(exchange, Qt::CaseInsensitive) != 0)
            continue;
        held = &h;
        break;
    }
    if (!held)
        return refused(QString("Holding exit refused: %1 (%2) is no longer in the holdings book — already sold?")
                           .arg(symbol, exchange));
    if (!(held->quantity > 0.0))
        return refused(QString("Holding exit refused: %1 is not a long holding at the broker (qty %2) — exit it from "
                               "the Positions tab")
                           .arg(symbol)
                           .arg(held->quantity));
    if (quantity > held->quantity + 1e-9)
        return refused(QString("Holding exit refused: the broker now reports %1 × %2 held, not the %3 you confirmed — "
                               "refresh holdings and retry")
                           .arg(held->quantity)
                           .arg(symbol)
                           .arg(quantity));
    // The holdings are as of this morning (BrokerHolding::quantity): what was sold since is in the positions.
    const auto day = broker->get_positions(creds);
    if (!day.success || !day.data)
        return refused(QString("Holding exit refused for %1: today's sales could not be read (%2)")
                           .arg(symbol, day.error.isEmpty() ? QStringLiteral("no detail") : day.error));
    const double sellable = holding_left(*held, *day.data);
    if (quantity > sellable + 1e-9)
        return refused(QString("Holding exit refused: %1 × %2 are left after today's sales, not the %3 you confirmed")
                           .arg(sellable)
                           .arg(symbol)
                           .arg(quantity));

    UnifiedOrder order;
    order.symbol = symbol;
    order.exchange = exchange;
    order.side = OrderSide::Sell;
    order.order_type = OrderType::Market;
    order.quantity = quantity;
    order.product_type = ProductType::Delivery;
    order.validity = QStringLiteral("DAY");
    // Its own stop or target at the broker holds the shares: it goes first.
    auto& exits = ExitPlans::instance();
    const auto plans = exits.make_way(account_id, symbol, exchange, QStringLiteral("CNC"));
    if (!plans.isEmpty()) { // one of them may have filled at the last moment
        const auto left = quantity_held(account_id, symbol, exchange, QStringLiteral("CNC"));
        if (!left.success || !left.data) {
            exits.put_back(plans, QStringLiteral("The holding could not be read: %1").arg(left.error));
            return refused(QStringLiteral("The holding could not be read again (%1): nothing was sold, and its "
                                          "stop-loss and target go in again.")
                               .arg(left.error));
        }
        if (*left.data <= 1e-9) {
            exits.closed_already(plans);
            return {true,
                    OrderPlaceResponse{true, {}, {}, QStringLiteral("Its stop-loss or target has just sold it.")},
                    {}};
        }
        order.quantity = std::min(quantity, *left.data);
    }
    const QString position = ut_position_name(account, symbol, exchange, ProductType::Delivery);
    if (const QString why = UtClosingOrders::instance().objection(position, {broker, creds, {}}); !why.isEmpty()) {
        exits.put_back(plans, why);
        return refused(why);
    }
    const UnifiedOrderResponse resp = place_order(account_id, order);
    if (resp.success) {
        UtClosingOrders::instance().sent(position, {resp.order_id});
        exits.closing_by(plans, {resp.order_id},
                         quantity < sellable - 1e-9 ? ExitPlans::Closes::Part : ExitPlans::Closes::All);
        return {true, OrderPlaceResponse{true, resp.order_id, {}, resp.message}, {}};
    }
    if (outcome_unknown(resp.message))
        exits.closing_by(plans, {}, ExitPlans::Closes::Unanswered);
    else
        exits.put_back(plans, resp.message);
    QString error = resp.message.isEmpty() ? QStringLiteral("Holding exit failed") : resp.message;
    if (!plans.isEmpty())
        error += QStringLiteral(" Its stop-loss and target go in again for what is left.");
    return {false, std::nullopt, error};
}

ApiResponse<SmartOrderResult> UnifiedTrading::place_smart_order(const QString& account_id, const SmartOrder& order_in) {
    SmartOrder order = order_in;
    order.source = ut_effective_source(order_in.source);
    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    // Approval gate (see place_order). A queued smart order is stored the way a
    // "smartorder" row is executed on approval (ActionCenter::execute_pending).
    // Reduce-only for an exit-kind source: a flatten (target 0, no explicit quantity) is
    // the engine's own close path — it sizes the order from the live position below, so
    // it can only shrink it (with no position it sends nothing). A non-zero target or an
    // explicit quantity can open exposure: not reduce-only.
    if (auto gated = ut_approval_gate(
            account_id, QStringLiteral("smartorder"), order.source, account.trading_mode,
            [&order]() {
                UnifiedOrder u;
                u.symbol = order.symbol;
                u.exchange = order.exchange;
                u.side = order.action;
                u.order_type = order.order_type;
                u.quantity = order.quantity;
                u.price = order.price;
                u.stop_price = order.trigger_price;
                u.product_type = order.product_type;
                u.source = order.source;
                QJsonObject j = ActionCenter::serialize_unified_order(u);
                j[QStringLiteral("position_size")] = order.position_size;
                return j;
            },
            [&order]() {
                if (order.position_size == 0.0 && !(order.quantity > 0.0))
                    return UtReduceOnlyCheck{approval_rule::ReduceOnly::Yes,
                                             QStringLiteral("%1: flatten to 0 — the engine closes the open position "
                                                            "from the live book (reduce-only by construction)")
                                                 .arg(order.symbol)};
                return UtReduceOnlyCheck{approval_rule::ReduceOnly::No,
                                         QStringLiteral("%1: a smart order with target %2 / quantity %3 can open "
                                                        "exposure — only a flatten (target 0, no quantity) is an exit")
                                             .arg(order.symbol)
                                             .arg(order.position_size)
                                             .arg(order.quantity)};
            }))
        return {false, std::nullopt, gated->message};

    // Pre-flight validation. Smart orders previously reached the broker with no
    // checks at all — only the plain UnifiedOrder overload was wired.
    // Fields shared by the smart-order audit lines (the engine computes side / qty).
    const auto smart_fields = [&](const QString& venue, const QString& mode) {
        QList<LogField> f{{"venue", venue},
                          {"account", ut_audit_account(account_id)},
                          {"mode", mode},
                          {"symbol", order.symbol},
                          {"exchange", order.exchange},
                          {"target", order.position_size},
                          {"qty", order.quantity},
                          {"price", order.price}};
        if (!order.source.isEmpty())
            f.append(LogField("source", order.source));
        return f;
    };
    const QString smart_venue = account.trading_mode == "paper" ? QStringLiteral("paper") : account.broker_id;

    auto vr = OrderValidator::validate_smart(order);
    if (!vr.valid) {
        auto f = smart_fields(smart_venue, account.trading_mode);
        f.append(LogField("reason", "Validation failed: " + vr.errors.join("; ")));
        LOG_AUDIT(kUtAudit, logf("Smart order rejected", f));
        return {false, std::nullopt, "Validation failed: " + vr.errors.join("; ")};
    }

    // Risk gate on the TARGET exposure: the engine computes the delta from the
    // live book, so the size the account will be carrying is the meaningful
    // quantity to check (falling back to the explicit quantity when the target is
    // a flatten). Defaults are unlimited — see risk_block_reason.
    const double risk_qty = (order.position_size != 0.0) ? std::abs(order.position_size) : order.quantity;
    const QString risk_err = risk_block_reason(order.symbol, order.action, risk_qty, order.price,
                                               account.trading_mode == "paper", order.exchange);
    if (!risk_err.isEmpty()) {
        ut_audit_risk_rejected(account_id, account.trading_mode, order.symbol, order.action, risk_qty, risk_err);
        return {false, std::nullopt, "Risk check failed: " + risk_err};
    }
    {
        // Settings-driven gate on the same target exposure (see place_order).
        UnifiedOrder probe;
        probe.symbol = order.symbol;
        probe.exchange = order.exchange;
        probe.side = order.action;
        probe.quantity = risk_qty;
        probe.order_type = order.order_type;
        probe.price = order.price;
        probe.stop_price = order.trigger_price;
        probe.product_type = order.product_type;
        if (probe.quantity > 0) {
            const auto gate = OrderValidator::pre_trade_risk(account_id, probe, !local_paper(account));
            if (!gate.valid)
                return {false, std::nullopt, "Risk check failed: " + gate.errors.join("; ")};
        }
    }

    if (local_paper(account)) {
        // An open position goes by the bare symbol, as every order is booked, or by "EXCH:SYM"; the
        // adjustment goes on that row's own symbol, so that it nets against it.
        QString booked = order.symbol;
        double current = 0;
        for (const auto& p : pt_get_positions(account.paper_portfolio_id)) {
            if (p.quantity == 0 || product_from_broker_str(p.product) != order.product_type ||
                !paper_book::symbol_matches(p.symbol, order.symbol, order.exchange))
                continue;
            booked = p.symbol;
            current += position_is_short(p.side, p.quantity) ? -std::abs(p.quantity) : std::abs(p.quantity);
        }
        const auto adjust = target_adjustment(current, order.position_size, order.action, order.quantity);
        if (!adjust)
            return {true,
                    SmartOrderResult{false,
                                     {},
                                     {},
                                     0,
                                     current == 0 ? "No action needed. Position is zero."
                                                  : "No action needed. Position already at target."},
                    {}};
        UnifiedOrder step;
        step.symbol = booked;
        step.exchange = order.exchange;
        step.side = adjust->side;
        step.quantity = adjust->quantity;
        step.order_type = order.order_type;
        step.price = order.price;
        step.stop_price = order.trigger_price;
        step.product_type = order.product_type;
        step.source = order.source;
        const auto sent = send(account, step);
        if (!sent.success)
            return {false, std::nullopt, sent.message};
        return {true,
                SmartOrderResult{true, sent.order_id, adjust->side, adjust->quantity,
                                 QString("Paper: adjusted from %1 to %2").arg(current).arg(order.position_size)},
                {}};
    }

    const QString mode = broker_mode_tag(account);
    // Its size follows from the live position: only a target of nothing is sure to close.
    if (ActionCenter::instance().trading_locked() && (order.position_size != 0.0 || order.quantity > 0.0)) {
        const QString why = QStringLiteral("Trading is locked: only orders that close a position go out. Unlock it in "
                                           "the Action Center.");
        auto f = smart_fields(account.broker_id, mode);
        f.append(LogField("reason", why));
        LOG_AUDIT(kUtAudit, logf("Smart order rejected", f));
        return {false, std::nullopt, why};
    }
    auto* broker = ut_broker_for(account);
    if (!broker) {
        auto f = smart_fields(account.broker_id, mode);
        f.append(LogField("reason", "broker not found"));
        LOG_AUDIT(kUtAudit, logf("Smart order rejected", f));
        return {false, std::nullopt, "Broker not found: " + account.broker_id};
    }

    auto creds = AccountManager::instance().load_credentials(account_id);
    if (const QString refusal = paper_venue_refusal(account, *broker, creds); !refusal.isEmpty()) {
        auto f = smart_fields(account.broker_id, mode);
        f.append(LogField("reason", refusal));
        LOG_AUDIT(kUtAudit, logf("Smart order rejected", f));
        return {false, std::nullopt, refusal};
    }
    rate_limit_broker(account.broker_id);
    // SmartOrderEngine computes the delta and calls the broker itself: one line before,
    // one with the outcome (the order it sent, or why not).
    LOG_AUDIT(kUtAudit, logf("Smart order submitted", smart_fields(account.broker_id, mode)));
    QElapsedTimer sent;
    sent.start();
    auto smart = SmartOrderEngine::instance().execute(broker, creds, order);
    publish_orders_sent(account_id);
    {
        auto f = smart_fields(account.broker_id, mode);
        f.append(LogField("elapsed_ms", sent.elapsed()));
        if (smart.success && smart.data.has_value()) {
            f.append(LogField("order_id", smart.data->order_id));
            if (smart.data->action_taken) {
                f.append(LogField("side", order_side_str(smart.data->executed_action)));
                f.append(LogField("order_qty", smart.data->executed_quantity));
            }
            f.append(LogField("result", smart.data->message));
            LOG_AUDIT(kUtAudit, logf(smart.data->action_taken ? QStringLiteral("Smart order accepted")
                                                              : QStringLiteral("Smart order finished"),
                                     f));
        } else {
            f.append(LogField("reason", smart.error));
            LOG_AUDIT(kUtAudit, logf(outcome_unknown(smart.error) ? QStringLiteral("Smart order outcome unknown")
                                                                  : QStringLiteral("Smart order rejected"),
                                     f));
        }
    }
    return smart;
}

ApiResponse<QVector<BrokerQuote>> UnifiedTrading::get_multi_quotes(const QString& account_id,
                                                                   const QVector<QPair<QString, QString>>& symbols) {
    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    auto* broker = ut_broker_for(account);
    if (!broker)
        return {false, std::nullopt, "Broker not found: " + account.broker_id};

    auto creds = AccountManager::instance().load_credentials(account_id);
    return broker->get_multi_quotes(creds, symbols);
}

ApiResponse<MarketDepth> UnifiedTrading::get_market_depth(const QString& account_id, const QString& symbol,
                                                          const QString& exchange) {
    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return {false, std::nullopt, "Account not found: " + account_id};

    auto* broker = ut_broker_for(account);
    if (!broker)
        return {false, std::nullopt, "Broker not found: " + account.broker_id};

    auto creds = AccountManager::instance().load_credentials(account_id);
    return broker->get_market_depth(creds, symbol, exchange);
}

// ============================================================================
// Basket & Split Orders
// ============================================================================

namespace {
const BrokerOrderInfo* ut_find_order(const QVector<BrokerOrderInfo>& book, const QString& id) {
    for (const auto& o : book)
        if (o.order_id == id || (!o.exchange_order_id.isEmpty() && o.exchange_order_id == id))
            return &o;
    return nullptr;
}

/// Some brokers take an order and refuse it a moment later. Waits up to five seconds for their word on
/// these legs and names one that was refused, or nothing. BLOCKING.
QString ut_refused_leg(const QString& account_id, const QVector<BasketOrderResult::OrderResult>& legs) {
    for (int look = 0; look < 5; ++look) {
        QThread::msleep(1000);
        const auto book = UnifiedTrading::instance().order_book(account_id);
        bool waiting = !book.success || !book.data;
        for (const auto& leg : legs) {
            const BrokerOrderInfo* order = book.data ? ut_find_order(*book.data, leg.order_id) : nullptr;
            if (!order || !order_is_done(order->status)) {
                waiting = true;
                continue;
            }
            if (order_state(order->status) != QLatin1String("filled") && !(order->filled_qty > 0.0))
                return leg.symbol;
        }
        if (!waiting)
            break;
    }
    return {};
}
} // namespace

void UnifiedTrading::place_basket_orders(const QString& account_id, const BasketOrderRequest& basket_in,
                                         std::function<void(const BasketOrderResult&)> callback) {
    // Each leg keeps its own provenance (an agent step in progress overrides a screen-set one).
    BasketOrderRequest basket = basket_in;
    for (auto& leg : basket.orders)
        leg.source = ut_effective_source(leg.source);

    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty()) {
        BasketOrderResult result;
        result.total = basket.orders.size();
        for (const auto& order : basket.orders) {
            result.results.append({order.symbol, order.exchange, false, {}, "Account not found: " + account_id});
            result.failed++;
        }
        if (callback)
            callback(result);
        return;
    }

    // Approval gate (see place_order): a basket with an automated leg is queued whole,
    // as the "basketorder" entry the basket dialogs queue.
    QString gate_source;
    for (const auto& leg : basket.orders)
        if (approval_rule::needs_human_approval(leg.source)) {
            gate_source = leg.source;
            break;
        }
    if (!gate_source.isEmpty()) {
        if (auto gated = ut_approval_gate(account_id, QStringLiteral("basketorder"), gate_source, account.trading_mode,
                                          [&basket]() { return ActionCenter::serialize_basket_order(basket); })) {
            BasketOrderResult result;
            result.total = basket.orders.size();
            for (const auto& order : basket.orders) {
                result.results.append({order.symbol, order.exchange, false, {}, gated->message});
                result.failed++;
            }
            if (callback)
                callback(result);
            return;
        }
    }

    // Pre-flight validation. validate_basket had zero call sites, so a basket
    // reached the broker with no checks whatsoever — a leg with a bad exchange or
    // a zero quantity was only ever rejected by the broker itself, one leg at a
    // time, after the earlier legs had already filled.
    auto bvr = OrderValidator::validate_basket(basket);
    if (!bvr.valid) {
        const QString err = bvr.errors.join("; ");
        BasketOrderResult result;
        result.total = basket.orders.size();
        for (const auto& order : basket.orders) {
            result.results.append({order.symbol, order.exchange, false, {}, "Validation failed: " + err});
            result.failed++;
        }
        LOG_AUDIT(kUtAudit, "Basket rejected",
                  {{"account", ut_audit_account(account_id)},
                   {"mode", account.trading_mode},
                   {"strategy", basket.strategy_name},
                   {"legs", static_cast<int>(basket.orders.size())},
                   {"reason", "Validation failed: " + err}});
        if (callback)
            callback(result);
        return;
    }
    // Buys first: they are the cover, and free the margin, of what is sold after them.
    QVector<UnifiedOrder> orders = basket.orders;
    std::stable_partition(orders.begin(), orders.end(), [](const UnifiedOrder& o) { return o.side == OrderSide::Buy; });

    const bool together = basket.legs_belong_together;
    const QList<LogField> about{{"venue", local_paper(account) ? QStringLiteral("paper") : account.broker_id},
                                {"account", ut_audit_account(account_id)},
                                {"mode", account.trading_mode},
                                {"strategy", basket.strategy_name},
                                {"legs", static_cast<int>(orders.size())}};
    LOG_AUDIT(kUtAudit, logf("Basket submitted", about));
    // The batch sleeps between legs (rate-limit spacing), so it runs on the
    // blocking-jobs pool: never queued behind the global pool, and never holding
    // an order-pool thread a single BUY/CANCEL needs.
    (void)QtConcurrent::run(&blocking_thread_pool(), [this, account, orders, together, about, callback]() {
        BasketOrderResult result;
        result.total = static_cast<int>(orders.size());
        constexpr int kBatchSize = 10;
        QString failed_leg;
        for (int i = 0; i < orders.size(); ++i) {
            const UnifiedOrder& order = orders.at(i);
            // Nothing is sold before the broker has let its cover through.
            if (together && failed_leg.isEmpty() && i > 0 && order.side == OrderSide::Sell &&
                orders.at(i - 1).side == OrderSide::Buy && !local_paper(account))
                failed_leg = ut_refused_leg(account.account_id, result.results);
            BasketOrderResult::OrderResult r;
            r.symbol = order.symbol;
            r.exchange = order.exchange;
            if (together && !failed_leg.isEmpty()) {
                r.error = QStringLiteral("not sent, because %1 was refused").arg(failed_leg);
            } else {
                if (i > 0 && (i % kBatchSize) == 0)
                    QThread::msleep(1000); // brokers limit orders per second and per minute
                r.error = ut_objection(account, order, !local_paper(account));
                if (r.error.isEmpty()) {
                    const auto sent = send(account, order);
                    r.success = sent.success;
                    r.order_id = sent.order_id;
                    r.error = sent.success ? QString() : sent.message;
                }
                if (!r.success)
                    failed_leg = order.symbol;
            }
            ++(r.success ? result.successful : result.failed);
            result.results.append(r);
        }
        LOG_AUDIT(kUtAudit, logf("Basket finished",
                                 about + QList<LogField>{{"ok", result.successful}, {"failed", result.failed}}));
        QMetaObject::invokeMethod(
            this,
            [result, callback]() {
                if (callback)
                    callback(result);
            },
            Qt::QueuedConnection);
    });
}

void UnifiedTrading::place_split_orders(const QString& account_id, const SplitOrderRequest& request_in,
                                        std::function<void(const SplitOrderResult&)> callback) {
    SplitOrderRequest request = request_in;
    request.base_order.source = ut_effective_source(request_in.base_order.source); // every chunk carries it
    auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty()) {
        SplitOrderResult result;
        result.results.append(
            {request.base_order.symbol, request.base_order.exchange, false, {}, "Account not found: " + account_id});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    // Approval gate (see place_order): an automated split is queued whole, as the
    // "splitorder" entry ActionCenter::execute_pending runs on approval.
    if (auto gated = ut_approval_gate(account_id, QStringLiteral("splitorder"), request.base_order.source,
                                      account.trading_mode, [&request]() {
                                          QJsonObject j = ActionCenter::serialize_unified_order(request.base_order);
                                          j[QStringLiteral("splitsize")] = request.split_size;
                                          j[QStringLiteral("delay_between_ms")] = request.delay_between_ms;
                                          return j;
                                      })) {
        SplitOrderResult result;
        result.results.append({request.base_order.symbol, request.base_order.exchange, false, {}, gated->message});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    // A split refused before any chunk is sent (audited with its reason).
    const auto audit_split_refused = [&](const QString& reason) {
        auto f = ut_order_fields(account.broker_id, account_id, account.trading_mode, request.base_order);
        f.append(LogField("reason", reason));
        LOG_AUDIT(kUtAudit, logf("Split order rejected", f));
    };

    if (request.split_size <= 0) {
        audit_split_refused(QStringLiteral("invalid split size"));
        SplitOrderResult result;
        result.results.append(
            {request.base_order.symbol, request.base_order.exchange, false, {}, "Invalid split size"});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    // UnifiedOrder::quantity is a double. Truncating it to int made any fractional
    // quantity below 1 collapse to total = 0: the chunk loop never ran, and the
    // callback fired with chunks_successful == 0 AND chunks_failed == 0 — reported
    // as neither success nor failure, so the user believed the order had gone out.
    // Reject anything that is not a whole quantity of at least 1, and ROUND (not
    // truncate) the conversion so a 9.9999 carried in from a float calculation is
    // 10 chunks' worth, not 9.
    const double raw_qty = request.base_order.quantity;
    const long long rounded_qty = std::llround(raw_qty);
    if (raw_qty < 1.0 || std::fabs(raw_qty - static_cast<double>(rounded_qty)) > 1e-6) {
        audit_split_refused(QStringLiteral("quantity is not a whole number of at least 1"));
        SplitOrderResult result;
        result.results.append({request.base_order.symbol, request.base_order.exchange, false, {},
                               QString("Invalid quantity %1 for a split order — it must be a whole number of at "
                                       "least 1.")
                                   .arg(raw_qty)});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    // The checks see the full quantity: a split is one intent, not N small orders.
    if (const QString why = ut_objection(account, request.base_order, !local_paper(account), /*check_freeze=*/false);
        !why.isEmpty()) {
        SplitOrderResult result;
        result.results.append({request.base_order.symbol, request.base_order.exchange, false, {}, why});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    const int total = static_cast<int>(rounded_qty);
    const int total_orders = (total + request.split_size - 1) / request.split_size;
    if (total_orders > 100) {
        audit_split_refused(QStringLiteral("too many chunks (%1, maximum 100)").arg(total_orders));
        SplitOrderResult result;
        result.results.append({request.base_order.symbol,
                               request.base_order.exchange,
                               false,
                               {},
                               QString("Too many chunks (%1). Maximum is 100.").arg(total_orders)});
        result.chunks_failed++;
        if (callback)
            callback(result);
        return;
    }

    {
        auto f = ut_order_fields(local_paper(account) ? QStringLiteral("paper") : account.broker_id, account_id,
                                 account.trading_mode, request.base_order);
        f.append(LogField("chunks", total_orders));
        f.append(LogField("split_size", request.split_size));
        LOG_AUDIT(kUtAudit, logf("Split order submitted", f));
    }
    // Sleeps between chunks — blocking-jobs pool (see place_basket_orders).
    (void)QtConcurrent::run(&blocking_thread_pool(), [this, account, request, total, callback]() {
        SplitOrderResult result;
        double closes = OrderValidator::closing_quantity(account.account_id, request.base_order); // of the whole
        for (int left = total; left > 0; left -= request.split_size) {
            if (left < total)
                QThread::msleep(request.delay_between_ms);
            UnifiedOrder chunk = request.base_order;
            chunk.quantity = std::min(left, request.split_size);
            // Each chunk is an order of its own: with the same reference the broker would take the
            // second for a copy of the first.
            chunk.client_order_id.clear();
            const double part = std::min(closes, chunk.quantity);
            closes -= part;
            const auto sent = send(account, chunk, part);
            result.results.append(
                {chunk.symbol, chunk.exchange, sent.success, sent.order_id, sent.success ? QString() : sent.message});
            ++(sent.success ? result.chunks_successful : result.chunks_failed);
            if (sent.success)
                result.total_quantity_placed += static_cast<int>(chunk.quantity);
        }
        LOG_AUDIT(kUtAudit, "Split order finished",
                  {{"account", ut_audit_account(account.account_id)},
                   {"mode", account.trading_mode},
                   {"symbol", request.base_order.symbol},
                   {"ok", result.chunks_successful},
                   {"failed", result.chunks_failed},
                   {"qty_placed", result.total_quantity_placed}});
        QMetaObject::invokeMethod(
            this,
            [result, callback]() {
                if (callback)
                    callback(result);
            },
            Qt::QueuedConnection);
    });
}

// ============================================================================
// Basket unwind
// ============================================================================

QVector<UnifiedTrading::UnwindLegResult>
UnifiedTrading::unwind_basket_legs(const QString& account_id, const QVector<BasketOrderResult::OrderResult>& legs,
                                   const QString& source) {
    QVector<UnwindLegResult> out;
    QVector<BasketOrderResult::OrderResult> placed;
    for (const auto& l : legs)
        if (l.success && !l.order_id.isEmpty())
            placed.append(l);
    auto fail_all = [&](const QString& why) {
        LOG_AUDIT(kUtAudit, "Basket unwind refused",
                  {{"account", ut_audit_account(account_id)}, {"legs", static_cast<int>(placed.size())}, {"reason", why}});
        for (const auto& l : placed)
            out.append({l.symbol, l.order_id, false, {}, why});
        return out;
    };
    if (placed.isEmpty())
        return out;

    const auto account = AccountManager::instance().get_account(account_id);
    if (account.account_id.isEmpty())
        return fail_all("Account not found: " + account_id);

    if (local_paper(account)) {
        const auto book = pt_get_orders(account.paper_portfolio_id);
        const UtCloseFxBudget fx_budget;
        for (const auto& l : placed) {
            UnwindLegResult r{l.symbol, l.order_id, false, {}, {}};
            const PtOrder* o = nullptr;
            for (const auto& po : book)
                if (po.id == l.order_id)
                    o = &po;
            if (!o) {
                r.error = "paper order not found — check the order book";
                out.append(r);
                continue;
            }
            QStringList did;
            try {
                if (o->status == QLatin1String("pending") || o->status == QLatin1String("partial")) {
                    pt_cancel_order(o->id);
                    did << QStringLiteral("cancelled remainder");
                }
                if (o->filled_qty > 0.0) {
                    const double px = o->avg_price.value_or(o->price.value_or(0.0));
                    if (px <= 0.0)
                        throw std::runtime_error("no fill price to reverse at");
                    // The reversal is an exit: same FX rule as any close (never 1:1).
                    QString fx_reason;
                    if (!PaperMarkService::prepare_close_fx(account.paper_portfolio_id, o->symbol, l.exchange,
                                                            fx_budget.remaining_ms(), &fx_reason))
                        throw std::runtime_error(fx_reason.toStdString());
                    const QString opp = (o->side == QLatin1String("buy")) ? QStringLiteral("sell") : QStringLiteral("buy");
                    auto rev = pt_place_order(account.paper_portfolio_id, o->symbol, opp, "market", o->filled_qty, px,
                                              std::nullopt, /*reduce_only=*/true, o->exchange, o->product, source);
                    pt_fill_order(rev.id, px);
                    did << QString("reversed %1 @ %2 (paper)").arg(o->filled_qty).arg(px);
                }
                r.ok = true;
                r.action = did.isEmpty() ? QStringLiteral("nothing filled — nothing to unwind") : did.join("; ");
            } catch (const std::exception& e) {
                r.error = QString::fromUtf8(e.what());
                r.action = did.join("; ");
                LOG_WARN(kUtLog, logf("Basket unwind failed (paper)", {{"account", ut_audit_account(account_id)},
                                                                       {"order_id", o->id},
                                                                       {"symbol", o->symbol},
                                                                       {"error", e.what()}}));
            }
            out.append(r);
        }
        return out;
    }

    auto* broker = ut_broker_for(account);
    if (!broker)
        return fail_all("Broker not found: " + account.broker_id);
    const auto creds = AccountManager::instance().load_credentials(account_id);
    if (const QString refusal = paper_venue_refusal(account, *broker, creds); !refusal.isEmpty())
        return fail_all(refusal);

    auto book_resp = broker->get_orders(creds);
    if (!book_resp.success || !book_resp.data.has_value())
        return fail_all("order book unreadable (" + book_resp.error + ") — nothing unwound; check the broker");

    // Pass 1: cancel unfilled remainders.
    QHash<QString, QString> cancel_note;
    bool cancelled_any = false;
    for (const auto& l : placed) {
        const BrokerOrderInfo* info = ut_find_order(*book_resp.data, l.order_id);
        if (info && !order_is_done(info->status)) {
            rate_limit_broker(account.broker_id);
            const QString unwind_mode = broker_mode_tag(account);
            ut_audit_action("Order cancel requested", account.broker_id, account_id, unwind_mode,
                            {{"order_id", info->order_id}, {"source", "basket_unwind"}});
            const auto c = broker->cancel_order(creds, info->order_id);
            if (c.success)
                ut_audit_action("Order cancelled", account.broker_id, account_id, unwind_mode,
                                {{"order_id", info->order_id}, {"source", "basket_unwind"}});
            else
                ut_audit_action(outcome_unknown(c.error) ? "Order cancel outcome unknown" : "Order cancel rejected",
                                account.broker_id, account_id, unwind_mode,
                                {{"order_id", info->order_id}, {"source", "basket_unwind"}, {"reason", c.error}});
            cancel_note.insert(l.order_id, c.success ? QStringLiteral("cancelled remainder")
                                                     : QStringLiteral("cancel failed: ") + c.error);
            cancelled_any = true;
        }
    }
    // Pass 2: re-read so the reversal uses the FINAL filled quantity.
    if (cancelled_any) {
        auto again = broker->get_orders(creds);
        if (!again.success || !again.data.has_value()) {
            for (const auto& l : placed)
                out.append({l.symbol, l.order_id, false, cancel_note.value(l.order_id),
                            "order book unreadable after cancelling — fills unknown, NOT reversed; check the broker"});
            return out;
        }
        book_resp = again;
    }

    // What was sold is bought back first; what was bought covers it until then.
    const auto was_sold = [&](const BasketOrderResult::OrderResult& leg) {
        const BrokerOrderInfo* info = ut_find_order(*book_resp.data, leg.order_id);
        return info && order_side_from_str(info->side) == OrderSide::Sell;
    };
    std::stable_partition(placed.begin(), placed.end(), was_sold);
    const auto underlying = [](const QString& symbol) {
        const auto contract = contract_parts(symbol);
        return contract ? contract->underlying : symbol;
    };
    for (const auto& l : placed) {
        UnwindLegResult r{l.symbol, l.order_id, false, cancel_note.value(l.order_id), {}};
        const BrokerOrderInfo* info = ut_find_order(*book_resp.data, l.order_id);
        const auto open_short = std::find_if(out.cbegin(), out.cend(), [&](const UnwindLegResult& done) {
            return !done.ok && underlying(done.symbol) == underlying(l.symbol);
        });
        if (open_short != out.cend() && !was_sold(l)) {
            r.error = QString("kept, because it covers %1, which could not be bought back").arg(open_short->symbol);
            out.append(r);
            continue;
        }
        if (!info) {
            r.error = "not in the broker order book — cannot verify the fill, NOT reversed";
            out.append(r);
            continue;
        }
        double filled = info->filled_qty;
        if (filled <= 0.0 && order_state(info->status) == QLatin1String("filled"))
            filled = info->quantity; // brokers that report status but not filled_qty
        if (!order_is_done(info->status) && !cancel_note.value(l.order_id).startsWith("cancelled")) {
            r.error = "still open at the broker (cancel failed) — NOT reversed";
            out.append(r);
            continue;
        }
        if (filled <= 0.0) {
            r.ok = true;
            r.action = (r.action.isEmpty() ? QString() : r.action + "; ") + QStringLiteral("nothing filled");
            out.append(r);
            continue;
        }
        const auto side = order_side_from_str(info->side);
        if (!side) {
            r.error = QString("unrecognised side '%1' — NOT reversed").arg(info->side);
            out.append(r);
            continue;
        }
        UnifiedOrder rev;
        rev.symbol = l.symbol;
        rev.exchange = l.exchange.isEmpty() ? info->exchange : l.exchange;
        rev.side = (*side == OrderSide::Buy) ? OrderSide::Sell : OrderSide::Buy;
        rev.quantity = filled;
        rev.order_type = OrderType::Market;
        rev.product_type = broker->product_from_wire(info->product_type);
        rev.source = source; // an exit kind is verified reduce-only by place_order's gate
        const auto resp = place_order(account_id, rev);
        r.ok = resp.success;
        const QString step = QString("reversed %1 (%2 %3)")
                                 .arg(filled)
                                 .arg(QString::fromLatin1(order_side_str(rev.side)).toUpper(),
                                      QString::fromLatin1(product_to_broker_str(rev.product_type)));
        r.action = (r.action.isEmpty() ? QString() : r.action + "; ") + (resp.success ? step : QString());
        if (!resp.success)
            r.error = "reversal failed: " + resp.message;
        out.append(r);
    }
    return out;
}

} // namespace fincept::trading
