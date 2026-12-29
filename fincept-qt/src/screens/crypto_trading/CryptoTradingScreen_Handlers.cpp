// src/screens/crypto_trading/CryptoTradingScreen_Handlers.cpp
//
// User-action handlers: exchange/symbol switching, mode toggle, API config,
// order submit/cancel, order-book click, search.
//
// Part of the partial-class split of CryptoTradingScreen.cpp.
//
// LIVE orders (and cancels, closes, leverage / margin changes): the exchange, the
// account (credentials) and the full order are captured when the user acts, and
// every request names that session. An order is two daemon calls: prepare_order
// decides everything that would be sent (exact market, size in the exchange's
// own unit, price, params, client order id) without sending; the user confirms
// THAT; place_order rebuilds it and refuses if it differs (confirm_hash) or the
// account changed (account_id). The reply is read and classified accepted /
// rejected / unknown — an unknown outcome is looked up by its client order id,
// never re-sent.

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "core/symbol/SymbolContext.h"
#include "screens/crypto_trading/CryptoBottomPanel.h"
#include "screens/crypto_trading/CryptoChart.h"
#include "screens/crypto_trading/CryptoCredentials.h"
#include "screens/crypto_trading/CryptoOrderBook.h"
#include "screens/crypto_trading/CryptoOrderEntry.h"
#include "screens/crypto_trading/CryptoOrderListing.h"
#include "screens/crypto_trading/CryptoTickerBar.h"
#include "screens/crypto_trading/CryptoTradingScreen.h"
#include "screens/crypto_trading/CryptoWatchlist.h"
#include "storage/repositories/PaperTradingRepository.h"
#include "trading/ExchangeDaemonPool.h"
#include "trading/ExchangeSession.h"
#include "trading/ExchangeSessionManager.h"
#include "trading/ExitPlans.h"
#include "trading/OrderMatcher.h"
#include "trading/OrderSourceCapture.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/StyleSheets.h"
#include "ui/theme/Theme.h"

#include <QAbstractButton>
#include <QCompleter>
#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStringListModel>
#include <QStyle>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::screens {

using namespace fincept::trading;
using namespace fincept::screens::crypto;

static const QString TAG = "CryptoTrading";

namespace {
// Budgets (ms) the app waits for the daemon. place_order is only sent while
// at least 11 s of its budget is left (10 s HTTP timeout for the order POST).
constexpr int kPrepareTimeoutMs = 45000; // may load a cold market list first
constexpr int kPlaceTimeoutMs = 30000;
constexpr int kAccountCallTimeoutMs = 20000;
constexpr int kAccountListTimeoutMs = 45000; // the whole account: one request per product and kind of order
constexpr int kPriceTimeoutMs = 15000;
constexpr qint64 kReuseClientIdMs = 10LL * 60 * 1000;
constexpr int kDialogRows = 15; // orders / positions spelled out in one confirmation

// Closing-order side for a LIVE position as the exchange daemon reports it (the raw
// ccxt unified position). ccxt gives `contracts` as an ABSOLUTE size and the
// direction in `side` ("long" / "short"); a few venues leave `side` null and sign the
// size instead. Returns "sell" (close a long), "buy" (cover a short), or an empty
// string when the direction cannot be determined — the caller must then refuse to
// close rather than guess: a wrong guess sends a same-direction order that is either
// rejected or, where reduceOnly is not honoured, ADDS to the position.
QString live_close_side(const QJsonObject& p, double contracts) {
    const QString side = p.value("side").toString().trimmed().toLower();
    if (side == QLatin1String("long") || side == QLatin1String("buy"))
        return contracts < 0 ? QString() : QStringLiteral("sell"); // a negative size contradicts "long"
    if (side == QLatin1String("short") || side == QLatin1String("sell"))
        return QStringLiteral("buy");
    if (contracts < 0)
        return QStringLiteral("buy"); // no side, signed size: negative is unambiguously short
    return {};                        // no side and an unsigned size — direction unknown
}

QString new_client_token() {
    return QUuid::createUuid().toString(QUuid::Id128);
}

// Identity of a ticket (everything but its client id), for reusing the client
// order id when the same ticket is pressed again after an unknown outcome.
QString ticket_key(const QString& exchange, QJsonObject args) {
    args.remove(QStringLiteral("client_order_token"));
    return exchange + QLatin1Char('|') + QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
}

QString num_text(double v) {
    return QString::number(v, 'g', 12);
}

// Contract symbols ("BTC/USDC:USDC") with the same rule as PaperMarkService::
// prepare_symbol_fx / prepare_close_fx: a real rate, or (closing only) the factor
// this run already took from one; otherwise nothing is booked. (fmt::
// instrument_for_symbol reads the ":SETTLE" form as the quote asset too since the
// currency pass — this screen-level path predates that and gives the same answer.)
bool cth_is_contract_symbol(const QString& symbol) {
    return symbol.contains(QLatin1Char(':'));
}

bool cth_prepare_contract_fx(const QString& portfolio_id, const QString& symbol, const QString& account_ccy,
                             bool closing, QString* why) {
    const QString px_ccy = pair_quote_ccy(symbol);
    const QString acct = account_ccy.trimmed().toUpper();
    if (portfolio_id.isEmpty() || px_ccy.isEmpty() || acct.isEmpty() || px_ccy == acct)
        return true;
    if (const auto f = PaperMarkService::fx_factor(px_ccy, acct)) {
        pt_set_symbol_fx(portfolio_id, symbol, *f);
        return true;
    }
    if (closing && pt_has_symbol_fx(portfolio_id, symbol))
        return true; // the factor the open was booked at, taken from a real rate this run
    if (why)
        *why = closing ? QCoreApplication::translate("CryptoTrading",
                                                     "%3 was not closed: it is priced in %1 and this paper account "
                                                     "books cash in %2, and the %1 to %2 exchange rate has not "
                                                     "arrived yet (it is being fetched). Nothing was booked — try "
                                                     "again in a few seconds.")
                             .arg(px_ccy, acct, symbol)
                       : QCoreApplication::translate("CryptoTrading",
                                                     "The %1 to %2 exchange rate has not arrived yet (it is being "
                                                     "fetched). %3 is priced in %1 and this paper account books cash "
                                                     "in %2, so the order was not placed. Try again in a few seconds.")
                             .arg(px_ccy, acct, symbol);
    return false;
}

// The market descriptor of a prepare_order reply, as a ResolvedMarket (for describe()).
ResolvedMarket market_of(const QJsonObject& prepared) {
    const QJsonObject m = prepared.value("market").toObject();
    ResolvedMarket r;
    r.symbol = m.value("symbol").toString();
    r.kind = m.value("kind").toString();
    r.base = m.value("base").toString();
    r.quote = m.value("quote").toString();
    r.settle = m.value("settle").toString();
    r.linear = m.value("linear").toBool(false);
    r.inverse = m.value("inverse").toBool(false);
    r.contract_size = m.value("contract_size").toDouble();
    return r;
}

// One line naming a prepared order ("SELL 5 contracts of BTC/USDT:USDT (= 0.05 BTC), market, reduce-only").
// "base_amount" is null where the exchange's contract size is not known in coins: contracts only then.
QString prepared_line(const QJsonObject& p) {
    const ResolvedMarket m = market_of(p);
    QString size;
    if (p.value("amount_unit").toString() != QLatin1String("contracts"))
        size = QStringLiteral("%1 %2").arg(p.value("amount_text").toString(), p.value("base_ccy").toString());
    else if (p.value("base_amount").isDouble())
        size = QCoreApplication::translate("CryptoTrading", "%1 contracts (= %2 %3)")
                   .arg(p.value("amount_text").toString(), num_text(p.value("base_amount").toDouble()),
                        p.value("base_ccy").toString());
    else
        size = QCoreApplication::translate("CryptoTrading", "%1 contracts").arg(p.value("amount_text").toString());
    QString line = QStringLiteral("%1 %2 %3 — %4")
                       .arg(p.value("side").toString().toUpper(), size, m.symbol,
                            p.value("type").toString().toUpper().replace(QLatin1Char('_'), QLatin1Char('-')));
    if (!p.value("price").toString().isEmpty())
        line += QCoreApplication::translate("CryptoTrading", " at %1 %2").arg(p.value("price").toString(), m.quote);
    if (p.value("reduce_only").toBool(false))
        line += QCoreApplication::translate("CryptoTrading", ", reduce-only");
    if (!p.value("market_bound").toString().isEmpty())
        line += QCoreApplication::translate("CryptoTrading", ", fills only up to %1").arg(p.value("market_bound").toString());
    return line;
}

/// The first kDialogRows lines, and how many more there are.
QString dialog_rows(const QStringList& lines) {
    QStringList shown = lines.mid(0, kDialogRows);
    if (lines.size() > kDialogRows)
        shown << QCoreApplication::translate("CryptoTrading", "… and %1 more").arg(lines.size() - kDialogRows);
    return shown.join(QLatin1Char('\n'));
}

/// Places a paper market order and fills it at `price`. One that cannot be filled is
/// cancelled (its margin released) instead of staying in the book. Throws what the paper
/// engine throws. `leverage`: of a contract order; 0 = none (spot, or closing).
PtTrade fill_paper_market(const QString& venue, const QString& portfolio_id, const QString& symbol, const QString& side,
                          double qty, double price, bool reduce_only, const QString& source, double leverage) {
    const PtOrder order = pt_place_order(portfolio_id, symbol, side, QStringLiteral("market"), qty, price, std::nullopt,
                                         reduce_only, QString(), QString(), source, leverage);
    LOG_AUDIT("Orders", "Order submitted",
              {{"venue", venue},
               {"mode", "paper"},
               {"symbol", symbol},
               {"side", side},
               {"type", "market"},
               {"qty", qty},
               {"price", price},
               {"leverage", leverage},
               {"reduce_only", reduce_only},
               {"order_id", order.id},
               {"source", source}});
    try {
        const PtTrade trade = pt_fill_order(order.id, price);
        LOG_AUDIT("Orders", "Order accepted",
                  {{"venue", venue},
                   {"mode", "paper"},
                   {"symbol", symbol},
                   {"order_id", order.id},
                   {"status", "filled"},
                   {"filled_qty", trade.quantity},
                   {"fill_price", price}});
        return trade;
    } catch (...) {
        try {
            pt_cancel_order(order.id);
        } catch (const std::exception& e) {
            LOG_ERROR(TAG, QString("Unfilled paper order %1 could not be cancelled: %2").arg(order.id, e.what()));
        }
        throw;
    }
}

/// The side that closes a paper position. The engine stores a positive quantity and the
/// direction in `side`; older rows may carry a signed quantity.
QString paper_close_side(const PtPosition& p) {
    const QString dir = p.side.toLower();
    const bool is_short = dir == QLatin1String("short") || dir == QLatin1String("sell") || p.quantity < 0;
    return is_short ? QStringLiteral("buy") : QStringLiteral("sell");
}
} // namespace

void CryptoTradingScreen::on_exchange_changed(const QString& exchange) {
    if (exchange == exchange_id_)
        return;
    // LIVE was acknowledged for ONE venue (the arming dialog names it). Carrying it
    // over to another exchange let the leverage / margin controls and the ticket act
    // on the new venue's real account without that acknowledgement. Drop to PAPER
    // before switching; LIVE has to be re-armed (and re-confirmed) for the new venue.
    if (trading_mode_ == TradingMode::Live) {
        mode_btn_->setChecked(false);
        on_mode_toggled();
    }
    LOG_DEBUG(TAG, QString("Exchange changed: %1 → %2").arg(exchange_id_, exchange));
    exchange_id_ = exchange;
    // Each exchange has its own paper account: until the new one has loaded, no order and
    // no price of this exchange may reach the old one's.
    portfolio_id_.clear();
    portfolio_ = {};
    exchange_btn_->setText(exchange.toUpper());
    if (ws_transport_) {
        ws_transport_->setText(tr("DAEMON"));
        ws_transport_->setToolTip(tr("ws_stream.py via ccxt.pro — Python subprocess"));
    }

    // Phase 3: sessions stay warm for the app lifetime. Do NOT stop the old
    // exchange's WS — `ExchangeSessionManager` keeps it running so switching
    // back is instant. Dropping our hub subscriptions is enough to stop the
    // old exchange's ticks landing in our pending_* buffers; the session
    // keeps updating its cache and publishing to the hub in the background.
    hub_unsubscribe_topics();

    // Clear accumulated buffers — stale data from the old exchange is useless.
    pending_tickers_.clear();
    pending_orderbook_ = {};
    has_pending_orderbook_ = false;
    pending_primary_ticker_ = {};
    has_pending_primary_ = false;
    pending_candles_.clear();
    pending_trades_.clear();
    last_ws_state_ = -1; // re-evaluate feed mode after new stream connects

    // The previous venue's book / tape / candles are meaningless on the new one.
    market_info_cache_ = {};
    reset_market_panes(); // chart + book skeletons, captioned with the new venue
    orderbook_->clear();
    bottom_panel_->reset_market_data();
    bottom_panel_->set_exchange(exchange_id_);
    chart_->clear();
    chart_symbol_.clear();
    // And so is its resolved market: "checking" until the new venue answers.
    market_ = ResolvedMarket{};
    market_.exchange = exchange_id_;
    market_.requested = selected_symbol_;
    order_entry_->set_market(market_);
    order_entry_->set_venue(exchange_id_);
    bottom_panel_->set_scope_market(QString());
    apply_price_market();

    // Reset fetch guards — a prior in-flight fetch from the old exchange must
    // not suppress the first fetch against the new exchange.
    candles_fetching_.store(false);
    live_inflight_.store(0);

    // Re-initialize — attaches this screen to the new exchange's session (and
    // points the paper price feed at it). If that session's WS is already warm
    // (we visited it earlier), init_exchange skips the start, so there's no
    // second handshake.
    initialized_ = false;
    init_exchange();

    load_portfolio();

    // Chart history (left of "now") still needs one REST fetch — Kraken WS
    // only streams the current bar. Everything else (ticker, orderbook,
    // watchlist) repopulates from the new session's WS subscriptions within
    // ~1s of the handshake. Funding/OI is perp-only and stays on its 30s
    // market_info_timer_ — those endpoints aren't on the public WS feed.
    async_fetch_candles(selected_symbol_, chart_->current_timeframe());
    refresh_market_info();
    async_seed_trade_tape();     // the tape stays empty until the first streamed print otherwise
    async_fetch_market_limits(); // the resolved market, its minimums and what may be sent there
    update_futures_visibility(); // leverage/margin/reduce-only depend on perp-ness
    if (bottom_panel_->fee_view_visible())
        maybe_fetch_fees(false); // fees are per-exchange; FEES / MARKET is on screen

    ScreenStateManager::instance().notify_changed(this);
}

void CryptoTradingScreen::on_symbol_selected(const QString& typed) {
    QString symbol = typed.trimmed();
    if (symbol.isEmpty())
        return;
    // A unified pair always has a "/" ("BTC/USDT"). A bare ticker typed into the box
    // ("BTC") used to be subscribed as-is — a topic that never ticks — leaving the
    // whole screen waiting on a symbol that doesn't exist. Resolve it against the
    // watchlist's pairs; if nothing matches, put the current pair back instead.
    if (!symbol.contains(QLatin1Char('/'))) {
        QString match;
        for (const QString& s : watchlist_symbols_) {
            if (s.startsWith(symbol + QLatin1Char('/'), Qt::CaseInsensitive)) {
                match = s;
                break;
            }
        }
        if (match.isEmpty()) {
            LOG_WARN(TAG, QString("Ignoring symbol '%1' — expected BASE/QUOTE").arg(symbol));
            symbol_input_->setText(selected_symbol_);
            return;
        }
        symbol = match;
    }
    if (symbol == selected_symbol_) {
        symbol_input_->setText(selected_symbol_); // normalise a resolved/re-typed entry
        return;
    }
    switch_symbol(symbol);
    ScreenStateManager::instance().notify_changed(this);

    // Phase 7: publish to the linked group so other panels in the same
    // group switch to this pair. Source = `this` so on_group_symbol_changed
    // can suppress its own re-publish below.
    if (link_group_ != SymbolGroup::None) {
        SymbolRef ref;
        ref.symbol = symbol;
        ref.asset_class = QStringLiteral("crypto");
        ref.exchange = exchange_id_;
        SymbolContext::instance().set_group_symbol(link_group_, ref, this);
    }
}

void CryptoTradingScreen::on_market_choice(const QString& symbol) {
    // The ticket's "TRADE <market> INSTEAD": the user explicitly picks the
    // market the pair was shown from (or an alternative) as the pair to trade.
    if (!symbol.trimmed().isEmpty())
        on_symbol_selected(symbol.trimmed());
}

void CryptoTradingScreen::on_group_symbol_changed(const SymbolRef& ref) {
    // Phase 7: subscribe-side. Only react to crypto symbols — an inbound
    // equity ticker has nothing meaningful to do here. Empty asset_class
    // is treated as "unknown" and ignored to avoid surprising the user
    // with a stale cross-asset propagation.
    if (!ref.is_valid())
        return;
    if (ref.asset_class != QStringLiteral("crypto"))
        return;
    if (ref.symbol == selected_symbol_)
        return; // already showing this pair
    // Reuse the existing publish-suppressing path: switch_symbol mutates
    // selected_symbol_ but doesn't re-emit because we don't go through
    // on_symbol_selected. A LIVE order already being confirmed is unaffected:
    // it carries its own snapshot and is refused if the pair changed.
    switch_symbol(ref.symbol);
}

SymbolRef CryptoTradingScreen::current_symbol() const {
    if (selected_symbol_.isEmpty())
        return {};
    SymbolRef r;
    r.symbol = selected_symbol_;
    r.asset_class = QStringLiteral("crypto");
    r.exchange = exchange_id_;
    return r;
}

void CryptoTradingScreen::apply_price_market() {
    // The resolved market only when it is the one for the pair and venue on
    // screen (market_ lags a switch until async_fetch_market_limits() answers).
    const bool resolved =
        market_.valid() && market_.requested == selected_symbol_ && market_.exchange == exchange_id_;
    const QString pm = resolved ? market_.symbol : selected_symbol_;
    if (ticker_bar_)
        ticker_bar_->set_price_market(pm);
    if (orderbook_)
        orderbook_->set_price_market(pm);
    if (chart_)
        chart_->set_price_market(pm);
    if (bottom_panel_) {
        bottom_panel_->set_price_market(pm);
        const bool ours = market_.requested == selected_symbol_ && market_.exchange == exchange_id_;
        bottom_panel_->set_flow_market(ours ? market_ : ResolvedMarket{});
    }
}

void CryptoTradingScreen::switch_symbol(const QString& symbol) {
    LOG_DEBUG(TAG, QString("Symbol changed: %1 → %2").arg(selected_symbol_, symbol));
    selected_symbol_ = symbol;
    symbol_input_->setText(symbol);
    ticker_bar_->set_symbol(symbol);
    order_entry_->set_symbol(symbol);
    watchlist_->set_active_symbol(symbol);
    apply_price_market(); // the pair's quote asset until its market resolves

    // Drop per-symbol buffers tied to the old symbol to prevent cross-symbol leakage.
    has_pending_primary_ = false;
    pending_primary_ticker_ = {};
    has_pending_orderbook_ = false;
    pending_orderbook_ = {};
    pending_candles_.clear();
    pending_trades_.clear();
    market_info_cache_ = {};
    if (session()->is_ws_connected()) {
        report_live_feed(QString()); // a stopped order book or tape was the old pair's
        show_feed_message(QString(), QString());
    }

    // Drop what is on screen for the old pair too — the book (whose levels are
    // clickable), the tape, the depth chart, the MARKET-tab readouts and the
    // candles — instead of mixing them with the new pair's first updates.
    reset_market_panes(); // chart + book skeletons, captioned with the new pair
    orderbook_->clear();
    bottom_panel_->reset_market_data();
    chart_->clear();
    chart_symbol_.clear();

    session()->set_ws_primary_symbol(symbol);

    // Three of the five subscriptions (ticker/orderbook/trades + ohlc
    // pattern) are primary-symbol-specific and need to be re-bound to the
    // new symbol. The watchlist ticker pattern doesn't change. Simpler to
    // resubscribe wholesale than diff.
    hub_subscribe_topics();

    // WS-only mode: ticker + orderbook reflow naturally as the new symbol's
    // WS subscriptions kick in. Only history needs a REST fetch.
    async_fetch_candles(selected_symbol_, chart_->current_timeframe());
    refresh_market_info(); // funding / OI / mark are per-symbol and were only polled every 30 s
    async_seed_trade_tape();
    async_fetch_market_limits();
    update_futures_visibility(); // a perp↔spot symbol switch toggles the controls
    if (bottom_panel_->fee_view_visible())
        maybe_fetch_fees(false); // the new pair's fee schedule, FEES / MARKET being on screen
}

void CryptoTradingScreen::on_mode_toggled() {
    const bool is_live = mode_btn_->isChecked();

    // Arming LIVE turns every subsequent click on the ticket into real money
    // on a real exchange. It used to happen silently on one toggle click, with
    // only a colour change on a 22 px button to signal it. Require an explicit
    // acknowledgement; on decline, snap the toggle back rather than leaving
    // the button and the mode out of sync.
    if (is_live && trading_mode_ != TradingMode::Live) {
        const QString account = session() ? session()->account_label() : tr("no API key");
        const auto answer =
            QMessageBox::warning(this, tr("Switch to LIVE trading"),
                                 tr("LIVE mode places real orders on %1 with real funds (account: %2).\n\n"
                                    "Orders are irreversible once filled. Make sure the API key configured "
                                    "for this exchange is the account you intend to trade.\n\nSwitch to LIVE?")
                                     .arg(exchange_id_.toUpper(), account),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            mode_btn_->setChecked(false);
            return;
        }
    }

    const bool mode_changed = (trading_mode_ == TradingMode::Live) != is_live;
    trading_mode_ = is_live ? TradingMode::Live : TradingMode::Paper;
    mode_btn_->setText(is_live ? tr("LIVE") : tr("PAPER"));
    mode_btn_->setProperty("mode", is_live ? "live" : "paper");
    mode_btn_->style()->unpolish(mode_btn_);
    mode_btn_->style()->polish(mode_btn_);
    order_entry_->set_mode(!is_live);
    bottom_panel_->set_mode(!is_live);
    // Positions / orders / history / stats on screen belong to the mode just left —
    // paper rows used to sit next to the LIVE balance until (or, on a failed fetch,
    // instead of) the first live reply. Blank them; the refresh below refills them.
    if (mode_changed)
        bottom_panel_->clear_account_views();
    push_key_state(); // what the LIVE views say about this exchange's keys

    if (is_live) {
        live_data_timer_->start(5000);
        warm_live_session(); // authenticated client + market list ready before the first order
        refresh_live_data();
        maybe_fetch_fees(true); // the account's own fee tier, once on entering live
        async_fetch_leverage_info();
    } else {
        live_data_timer_->stop();
        refresh_portfolio();
    }
}

void CryptoTradingScreen::on_api_clicked() {
    auto* dlg = new CryptoCredentials(exchange_id_, this);
    // Show what is already stored (the session rehydrates it from SecureStorage at
    // start-up). The dialog always opened blank, so editing one field — e.g. just the
    // passphrase — meant re-typing everything, and there was no way to tell whether
    // keys were saved at all. set_values() existed for exactly this and had no caller.
    if (auto* sess = session()) {
        const ExchangeCredentials stored = sess->get_credentials();
        dlg->set_values(stored.api_key, stored.secret, stored.password, stored.wallet_address, stored.private_key);
    }
    // The keys belong to the exchange this dialog was opened for, even if the
    // screen switches meanwhile (they used to land on the global "current" one).
    const QString exchange = exchange_id_;
    connect(dlg, &CryptoCredentials::credentials_saved, this,
            [exchange](const QString& key, const QString& secret, const QString& pw, const QString& wallet,
                       const QString& pk) {
                ExchangeCredentials creds;
                creds.api_key = key;
                creds.secret = secret;
                creds.password = pw;
                creds.wallet_address = wallet;
                creds.private_key = pk;
                ExchangeSessionManager::instance().session(exchange)->set_credentials(creds);
                const bool cleared =
                    key.isEmpty() && secret.isEmpty() && pw.isEmpty() && wallet.isEmpty() && pk.isEmpty();
                LOG_INFO(TAG, (cleared ? "Credentials cleared for " : "Credentials saved for ") + exchange);
            });
    dlg->exec();
    dlg->deleteLater();
    // Saved, cleared or unchanged: the LIVE views and MY TRADES follow the key state.
    push_key_state();
    if (trading_mode_ == TradingMode::Live)
        refresh_live_data();
}

// ── LIVE context ─────────────────────────────────────────────────────────────

CryptoTradingScreen::LiveContext CryptoTradingScreen::live_context() const {
    LiveContext ctx;
    ctx.exchange = exchange_id_;
    ctx.selected_symbol = selected_symbol_;
    if (auto* s = session()) {
        ctx.creds = s->get_credentials();
        ctx.account_id = ExchangeDaemonPool::credential_fingerprint(ctx.creds);
        ctx.account_label = s->account_label();
    }
    return ctx;
}

bool CryptoTradingScreen::live_context_current(const LiveContext& ctx, QString* why) const {
    QString reason;
    if (trading_mode_ != TradingMode::Live)
        reason = tr("the screen is back in PAPER mode");
    else if (exchange_id_ != ctx.exchange)
        reason = tr("the exchange changed from %1 to %2").arg(ctx.exchange.toUpper(), exchange_id_.toUpper());
    else if (selected_symbol_ != ctx.selected_symbol)
        reason = tr("the pair changed from %1 to %2").arg(ctx.selected_symbol, selected_symbol_);
    else if (!session() || session()->account_id() != ctx.account_id)
        reason = tr("the API key for %1 changed").arg(ctx.exchange.toUpper());
    if (why)
        *why = reason;
    return reason.isEmpty();
}

void CryptoTradingScreen::warm_live_session() {
    // Build the authenticated client and load its market list now, so no order
    // waits on a 20 s market load inside its own time budget.
    QPointer<CryptoTradingScreen> self = this;
    const QString ex = exchange_id_;
    (void)QtConcurrent::run([self, ex]() {
        const QJsonObject r = ExchangeSessionManager::instance().session(ex)->request("warm", {}, 60000);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ex, r]() {
                if (!self || self->exchange_id_ != ex || self->trading_mode_ != TradingMode::Live)
                    return;
                if (r.contains("error")) {
                    LOG_WARN(TAG, QString("LIVE warm-up on %1 failed: %2").arg(ex, r.value("error").toString()));
                    self->order_entry_->show_notice(tr("LIVE on %1: %2").arg(ex.toUpper(), r.value("error").toString()),
                                                    QStringLiteral("warning"));
                } else if (r.value("markets_stale").toBool(false)) {
                    self->order_entry_->show_notice(tr("LIVE on %1: the market list could not be refreshed; orders "
                                                       "are refused until it can be.")
                                                        .arg(ex.toUpper()),
                                                    QStringLiteral("warning"));
                }
            },
            Qt::QueuedConnection);
    });
}

// ── Orders ───────────────────────────────────────────────────────────────────

void CryptoTradingScreen::on_order_submitted(const QString& side, const QString& order_type, double qty, double price,
                                             double stop_price, double sl, double tp) {
    // The ticket press. The order events themselves (submitted / accepted /
    // rejected / unknown) go to the audit log where the order is actually placed.
    LOG_INFO(TAG, fincept::logf("Order ticket submitted",
                                {{"venue", exchange_id_},
                                 {"mode", trading_mode_ == TradingMode::Paper ? "paper" : "live"},
                                 {"symbol", selected_symbol_},
                                 {"market", market_.symbol},
                                 {"side", side},
                                 {"type", order_type},
                                 {"qty", qty},
                                 {"price", price},
                                 {"stop", stop_price},
                                 {"sl", sl},
                                 {"tp", tp}}));
    if (trading_mode_ == TradingMode::Paper) {
        PaperTicket t = paper_ticket(side, order_type);
        t.qty = qty;
        t.price = price;
        t.stop_price = stop_price;
        t.sl = sl;
        t.tp = tp;
        submit_paper_order(t);
        return;
    }
    try {
        // ── LIVE ────────────────────────────────────────────────────────────
        QJsonObject args = live_order_args(side, order_type, qty, price, stop_price, sl, tp);
        if (args.isEmpty())
            return;
        const LiveContext ctx = live_context();
        // The same ticket pressed again shortly after an UNKNOWN outcome carries
        // the same client order id: an exchange that keeps ids unique rejects the
        // duplicate instead of placing a second order.
        const QString key = ticket_key(ctx.exchange, args);
        const bool reuse = key == last_unknown_key_ && !last_unknown_token_.isEmpty() &&
                           QDateTime::currentMSecsSinceEpoch() - last_unknown_at_ < kReuseClientIdMs;
        args["client_order_token"] = reuse ? last_unknown_token_ : new_client_token();
        submit_live_order(ctx, args);
    } catch (const std::exception& e) {
        LOG_ERROR(TAG, QString("Order failed: %1").arg(e.what()));
        QMessageBox::warning(this, tr("Order Failed"), tr("Order failed:\n%1").arg(QString::fromUtf8(e.what())));
    }
}

QJsonObject CryptoTradingScreen::live_order_args(const QString& side, const QString& order_type, double qty,
                                                 double price, double stop_price, double sl, double tp) {
    // The ticket already refused anything not provably right (unknown /
    // substituted market, unsupported stop or SL/TP); check the market once
    // more here, then snapshot the WHOLE order before anything is shown.
    if (!market_.valid() || market_.match != QLatin1String("exact") || !market_.tradable) {
        order_entry_->show_order_refusal(
            tr("⚠ %1 is not an exact market on %2; nothing was sent.").arg(selected_symbol_, exchange_id_.toUpper()));
        return {};
    }
    QJsonObject args;
    args["symbol"] = market_.symbol; // the resolved market, never the pair as typed
    args["requested"] = selected_symbol_;
    args["side"] = side;
    args["type"] = order_type;
    args["amount"] = qty; // base coins; the daemon converts to the exchange's unit
    args["amount_unit"] = QStringLiteral("base");
    if (price > 0)
        args["price"] = price;
    if (stop_price > 0)
        args["stop_price"] = stop_price;
    if (sl > 0)
        args["sl"] = sl;
    if (tp > 0)
        args["tp"] = tp;
    if (order_entry_->reduce_only())
        args["reduce_only"] = true;
    if (market_.is_contract()) {
        args["margin_mode"] = order_entry_->margin_mode();
        args["leverage"] = order_entry_->leverage();
    }
    return args;
}

// ── A ladder: several limit orders, one confirmation ─────────────────────────

void CryptoTradingScreen::on_ladder_submitted(const QString& side, const QVector<Rung>& rungs, double sl, double tp) {
    LOG_INFO(TAG,
             fincept::logf("Order ladder submitted", {{"venue", exchange_id_},
                                                      {"mode", trading_mode_ == TradingMode::Paper ? "paper" : "live"},
                                                      {"symbol", selected_symbol_},
                                                      {"side", side},
                                                      {"orders", static_cast<int>(rungs.size())}}));
    if (trading_mode_ == TradingMode::Paper) {
        PaperTicket t = paper_ticket(side, QStringLiteral("limit"));
        t.sl = sl;
        t.tp = tp;
        submit_paper_ladder(t, rungs);
        return;
    }
    QVector<QJsonObject> orders;
    for (const Rung& r : rungs) {
        QJsonObject args = live_order_args(side, QStringLiteral("limit"), r.size, r.price, 0.0, sl, tp);
        if (args.isEmpty())
            return;
        args["client_order_token"] = new_client_token();
        orders.append(args);
    }
    submit_live_ladder(live_context(), orders);
}

bool CryptoTradingScreen::confirm_ladder(const QString& text, int count, bool live) {
    QMessageBox box(live ? QMessageBox::Warning : QMessageBox::Question,
                    live ? tr("Confirm Live Orders") : tr("Confirm Paper Orders"), text,
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (auto* yes = box.button(QMessageBox::Yes)) {
        yes->setText(tr("Place %1 orders").arg(count));
        yes->setProperty("fincept_agent_risk", "order");
    }
    return box.exec() == QMessageBox::Yes;
}

void CryptoTradingScreen::submit_paper_ladder(PaperTicket t, const QVector<Rung>& rungs) {
    if (!paper_ticket_allowed(t) || !paper_ticket_fx(t))
        return;
    const QString base = t.symbol.section(QLatin1Char('/'), 0, 0);
    QStringList lines;
    double size = 0.0;
    for (const Rung& r : rungs) {
        lines << tr("%1 %2 %3 at %4")
                     .arg(t.side.toUpper(), format_size(r.size), base, pair_price_with_unit(r.price, t.symbol));
        size += r.size;
    }
    QString text = tr("Place these %1 PAPER limit orders in %2?").arg(rungs.size()).arg(t.symbol) +
                   QLatin1String("\n\n") + lines.join(QLatin1Char('\n')) + QLatin1String("\n\n") +
                   tr("Together %1 %2, at %3 on average if all fill.")
                       .arg(format_size(size), base, pair_price_with_unit(average_price(rungs), t.symbol));
    if (t.sl > 0)
        text += QLatin1Char('\n') + tr("Each with a stop loss at %1.").arg(pair_price_with_unit(t.sl, t.symbol));
    if (t.tp > 0)
        text += QLatin1Char('\n') + tr("Each with a take profit at %1.").arg(pair_price_with_unit(t.tp, t.symbol));
    if (!confirm_ladder(text, static_cast<int>(rungs.size()), false)) {
        order_entry_->show_notice(tr("Nothing was placed."), QStringLiteral("info"));
        return;
    }
    if (trading_mode_ != TradingMode::Paper || portfolio_id_ != t.portfolio_id) { // while the question was open
        order_entry_->show_order_refusal(tr("⚠ Not placed: the exchange or the mode has changed."));
        return;
    }
    int placed = 0;
    QString refusal;
    for (const Rung& r : rungs) {
        t.qty = r.size;
        t.price = r.price;
        try {
            place_paper_resting(t);
            ++placed;
        } catch (const std::exception& e) {
            refusal = QString::fromUtf8(e.what());
            audit_paper_refusal(t, refusal);
            break;
        }
    }
    refresh_portfolio();
    order_entry_->reset_after_fill(tr("%1 of %2 paper orders placed in %3").arg(placed).arg(rungs.size()).arg(t.symbol),
                                   refusal.isEmpty() ? QStringLiteral("info") : QStringLiteral("warning"));
    if (!refusal.isEmpty())
        QMessageBox::warning(
            this, tr("Ladder Not Complete"),
            tr("%1 of %2 orders were placed. The next one was refused:\n%3\n\nThe orders placed so far "
               "stay open; cancel them under ORDERS if you do not want them.")
                .arg(placed)
                .arg(rungs.size())
                .arg(refusal));
}

void CryptoTradingScreen::submit_live_ladder(const LiveContext& ctx, const QVector<QJsonObject>& args) {
    // Every order is checked before the first one is shown: a ladder goes out as it was confirmed, or not at all.
    order_entry_->set_submit_busy(true, tr("CHECKING…"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, args]() {
        auto* s = ExchangeSessionManager::instance().session(ctx.exchange);
        QVector<QJsonObject> prepared;
        QString problem;
        for (const QJsonObject& a : args) {
            const QJsonObject p = s->request_as("prepare_order", a, ctx.creds, kPrepareTimeoutMs);
            if (p.contains("error")) {
                problem = tr("order %1 of %2 at %3: %4")
                              .arg(prepared.size() + 1)
                              .arg(args.size())
                              .arg(num_text(a.value("price").toDouble()), p.value("error").toString());
                break;
            }
            prepared.append(p);
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, args, prepared, problem]() {
                if (!self)
                    return;
                self->order_entry_->set_submit_busy(false);
                QString why;
                if (!self->live_context_current(ctx, &why)) {
                    self->order_entry_->show_order_refusal(tr("⚠ Nothing was sent: %1.").arg(why));
                    return;
                }
                if (!problem.isEmpty()) {
                    self->order_entry_->show_order_refusal(tr("⚠ Nothing was sent: %1").arg(problem));
                    return;
                }
                QStringList lines, warnings;
                double value = 0.0;
                bool valued = true;
                for (const QJsonObject& p : prepared) {
                    lines << prepared_line(p);
                    valued = valued && p.value("notional").isDouble();
                    value += p.value("notional").toDouble();
                    for (const auto& w : p.value("warnings").toArray())
                        if (!warnings.contains(w.toString()))
                            warnings << w.toString();
                }
                const QJsonObject first = prepared.first();
                QStringList l;
                l << tr("Place these %1 LIVE orders with real funds?").arg(prepared.size()) << QString();
                l << tr("Exchange       %1   (%2)").arg(ctx.exchange.toUpper(), first.value("account").toString());
                l << tr("Market         %1").arg(market_of(first).describe()) << QString();
                l << lines << QString();
                if (valued)
                    l << tr("Together       ≈ %1")
                             .arg(fincept::ui::formatting::money(value, first.value("notional_ccy").toString()));
                if (!first.value("sl").toString().isEmpty())
                    l << tr("Each with a stop loss at %1").arg(first.value("sl").toString());
                if (!first.value("tp").toString().isEmpty())
                    l << tr("Each with a take profit at %1").arg(first.value("tp").toString());
                if (!first.value("margin_mode").toString().isEmpty())
                    l << tr("Margin mode    %1 (sent with the order)").arg(first.value("margin_mode").toString());
                if (first.value("leverage_sent").toInt() > 0)
                    l << tr("Leverage       %1x (sent with the order)").arg(first.value("leverage_sent").toInt());
                for (const QString& w : warnings)
                    l << tr("⚠ %1").arg(w);
                if (!self->confirm_ladder(l.join(QLatin1Char('\n')), static_cast<int>(prepared.size()), true)) {
                    self->order_entry_->show_notice(tr("Nothing was sent."), QStringLiteral("info"));
                    return;
                }
                self->place_prepared_batch(ctx, args, prepared, BatchKind::Ladder);
            },
            Qt::QueuedConnection);
    });
}

// ── PAPER orders ─────────────────────────────────────────────────────────────

CryptoTradingScreen::PaperTicket CryptoTradingScreen::paper_ticket(const QString& side,
                                                                   const QString& order_type) const {
    PaperTicket t;
    t.portfolio_id = portfolio_id_;
    t.exchange = exchange_id_;
    t.symbol = selected_symbol_;
    t.side = side;
    t.order_type = order_type;
    t.reduce_only = order_entry_->reduce_only();
    t.leverage = is_perp_market() ? std::max(1, order_entry_->leverage()) : 0;
    // Who placed it (audit "source"): the agent's while an agent pressed the ticket.
    t.source = capture_order_source(QStringLiteral("ticket"));
    return t;
}

void CryptoTradingScreen::audit_paper_refusal(const PaperTicket& t, const QString& reason) const {
    // The paper engine audits what it decides; a refusal before it is audited here.
    // Plain English; the portfolio id masked.
    LOG_AUDIT("Orders", "Order rejected",
              {{"venue", "paper"},
               {"mode", "paper"},
               {"portfolio", fincept::log_mask(t.portfolio_id)},
               {"exchange", t.exchange},
               {"symbol", t.symbol},
               {"side", t.side},
               {"type", t.order_type},
               {"qty", t.qty},
               {"reason", reason},
               {"source", t.source}});
}

void CryptoTradingScreen::with_current_prices(const QStringList& symbols, const PricesCallback& done) {
    auto* s = session();
    QHash<QString, double> streamed;
    QStringList ask;
    for (const QString& symbol : symbols) {
        // The last streamed price can be hours old: a stalled stream, a pair that left
        // the watchlist, a screen that was in the background.
        const double last =
            stream_price_fills_paper(s->cached_price_age_ms(symbol)) ? s->get_cached_price(symbol).last : 0.0;
        if (last > 0.0)
            streamed.insert(symbol, last);
        else
            ask << symbol;
    }
    if (ask.isEmpty()) {
        done(streamed, QString());
        return;
    }
    QPointer<CryptoTradingScreen> self = this;
    const QString ex = exchange_id_;
    (void)QtConcurrent::run([self, ex, ask, streamed, done]() {
        QJsonObject reply;
        try {
            reply = ExchangeSessionManager::instance().session(ex)->request(
                "fetch_tickers", {{"symbols", QJsonArray::fromStringList(ask)}}, kPriceTimeoutMs);
        } catch (...) {
            LOG_WARN(TAG, fincept::logf("fetch_tickers threw", {{"exchange", ex}}));
            reply = QJsonObject{{"error", QStringLiteral("the price request failed")}}; // the caller is waiting
        }
        QHash<QString, double> prices = streamed;
        for (const auto& v : reply.value("tickers").toArray()) {
            const QJsonObject row = v.toObject();
            const double last = row.value("last").toDouble();
            if (last > 0.0)
                prices.insert(row.value("symbol").toString(), last);
        }
        const QString error = reply.value("error").toString();
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, prices, error, done]() {
                if (self)
                    done(prices, error);
            },
            Qt::QueuedConnection);
    });
}

bool CryptoTradingScreen::paper_ticket_allowed(const PaperTicket& t) {
    // The paper portfolio loads asynchronously; before it has, there is no account.
    if (t.portfolio_id.isEmpty()) {
        audit_paper_refusal(t, QStringLiteral("the paper portfolio has not loaded yet"));
        QMessageBox::warning(this, tr("Order Rejected"),
                             tr("Paper order rejected:\nThe paper portfolio has not loaded yet. "
                                "Try again in a moment."));
        return false;
    }
    // The paper account books cash (margin, fee, realized P&L) in its own
    // currency; the pair is priced in its quote asset (USDT, EUR, BTC…).
    // A pair shown here from a market quoted in another asset ("UNI/USDT"
    // shown from "UNI/USD") would be booked at the wrong rate: refuse it,
    // as LIVE does, and name the market to choose instead.
    const QString pair_quote = crypto::pair_quote_ccy(t.symbol);
    if (market_.valid() && market_.symbol != t.symbol && !market_.quote.isEmpty() &&
        market_.quote.compare(pair_quote, Qt::CaseInsensitive) != 0) {
        audit_paper_refusal(t, QStringLiteral("the market shown is priced in another quote currency"));
        order_entry_->show_order_refusal(
            tr("⚠ Not placed: %1 is shown here from %2, which is priced in %3, not %4. Choose %2 to trade it.")
                .arg(t.symbol, market_.symbol, market_.quote, pair_quote));
        return false;
    }
    if (t.reduce_only) {
        bool can_reduce = false;
        for (const auto& p : pt_get_positions(t.portfolio_id))
            can_reduce = can_reduce || (p.symbol == t.symbol && p.quantity != 0 && paper_close_side(p) == t.side);
        if (!can_reduce) {
            audit_paper_refusal(t, QStringLiteral("reduce-only without a position to reduce"));
            order_entry_->show_order_refusal(
                t.side == QLatin1String("sell")
                    ? tr("⚠ Not placed: there is no long paper position in %1 to reduce.").arg(t.symbol)
                    : tr("⚠ Not placed: there is no short paper position in %1 to reduce.").arg(t.symbol));
            return false;
        }
    }
    return true;
}

void CryptoTradingScreen::submit_paper_order(const PaperTicket& t) {
    if (!paper_ticket_allowed(t))
        return;
    if (t.order_type != QLatin1String("market")) {
        book_paper_order(t, 0.0);
        return;
    }
    // A paper market order fills at once, so it needs the price of now — an old one would
    // hand out a profit or a loss the market never gave.
    order_entry_->set_submit_busy(true, tr("CHECKING…"));
    with_current_prices({t.symbol}, [this, t](const QHash<QString, double>& prices, const QString& error) {
        order_entry_->set_submit_busy(false);
        if (trading_mode_ != TradingMode::Paper || portfolio_id_ != t.portfolio_id || exchange_id_ != t.exchange ||
            selected_symbol_ != t.symbol) {
            audit_paper_refusal(t, QStringLiteral("the screen moved on while the price was fetched"));
            order_entry_->show_order_refusal(
                tr("⚠ Not placed: the pair, the exchange or the mode changed while the price of %1 was being fetched.")
                    .arg(t.symbol));
            return;
        }
        const double price = prices.value(t.symbol);
        if (!(price > 0.0)) {
            audit_paper_refusal(t, QStringLiteral("no current price for a market fill"));
            QMessageBox::warning(this, tr("Price Unavailable"),
                                 error.isEmpty()
                                     ? tr("%1 gives no current price for %2, so the paper market order was "
                                          "not placed. Try again, or place a limit order.")
                                           .arg(t.exchange.toUpper(), t.symbol)
                                     : tr("%1 gives no current price for %2 (%3), so the paper market order "
                                          "was not placed. Try again, or place a limit order.")
                                           .arg(t.exchange.toUpper(), t.symbol, error));
            return;
        }
        book_paper_order(t, price);
    });
}

bool CryptoTradingScreen::paper_ticket_fx(const PaperTicket& t) {
    QString fx_why;
    const bool fx_ready =
        cth_is_contract_symbol(t.symbol)
            ? cth_prepare_contract_fx(t.portfolio_id, t.symbol, portfolio_.currency, t.reduce_only, &fx_why)
            : PaperMarkService::prepare_symbol_fx(t.portfolio_id, t.symbol, QStringLiteral("CRYPTO"), &fx_why);
    if (!fx_ready) {
        LOG_WARN(TAG, QString("Paper order not placed (FX): %1").arg(fx_why));
        audit_paper_refusal(t, QStringLiteral("no exchange rate for the pair's quote currency yet"));
        order_entry_->show_order_refusal(tr("⚠ Not placed: %1").arg(fx_why));
    }
    return fx_ready;
}

void CryptoTradingScreen::place_paper_resting(const PaperTicket& t) {
    const auto positive = [](double v) { return v > 0 ? std::optional<double>(v) : std::nullopt; };
    const PtOrder order =
        pt_place_order(t.portfolio_id, t.symbol, t.side, t.order_type, t.qty, positive(t.price), positive(t.stop_price),
                       t.reduce_only, QString(), QString(), t.source, t.leverage);
    OrderMatcher::instance().add_order(order);
    LOG_AUDIT("Orders", "Order submitted",
              {{"venue", t.exchange},
               {"mode", "paper"},
               {"symbol", t.symbol},
               {"side", t.side},
               {"type", t.order_type},
               {"qty", t.qty},
               {"price", t.price},
               {"stop", t.stop_price},
               {"leverage", t.leverage},
               {"reduce_only", t.reduce_only},
               {"order_id", order.id},
               {"source", t.source}});
    LOG_AUDIT(
        "Orders", "Order accepted",
        {{"venue", t.exchange}, {"mode", "paper"}, {"symbol", t.symbol}, {"order_id", order.id}, {"status", "open"}});
    // The bracket belongs to this order: to the position it opens when it fills.
    if (t.sl > 0 || t.tp > 0)
        OrderMatcher::instance().set_sl_tp(t.portfolio_id, t.symbol, order.id, t.sl, t.tp);
}

void CryptoTradingScreen::book_paper_order(const PaperTicket& t, double market_price) {
    if (!paper_ticket_fx(t))
        return;
    try {
        QString message;
        if (t.order_type == QLatin1String("market")) {
            const PtTrade fill = fill_paper_market(t.exchange, t.portfolio_id, t.symbol, t.side, t.qty, market_price,
                                                   t.reduce_only, t.source, t.leverage);
            // The bracket belongs to this order: to the position it has just opened.
            if (t.sl > 0 || t.tp > 0)
                OrderMatcher::instance().set_sl_tp(t.portfolio_id, t.symbol, fill.order_id, t.sl, t.tp);
            message = tr("Paper %1 %2 %3 filled at %4")
                          .arg(t.side.toUpper(), crypto::format_size(fill.quantity), t.symbol,
                               crypto::pair_price_with_unit(market_price, t.symbol));
            if (fill.quantity < t.qty * (1.0 - 1e-9)) // reduce-only: no more than the open position
                message +=
                    QLatin1String(". ") +
                    tr("Reduce only: the position was smaller than the %1 ordered.").arg(crypto::format_size(t.qty));
        } else {
            place_paper_resting(t);
            message = tr("Paper %1 %2 order placed: %3 %4")
                          .arg(t.side.toUpper(), t.order_type.toUpper().replace(QLatin1Char('_'), QLatin1Char(' ')),
                               crypto::format_size(t.qty), t.symbol);
        }
        refresh_portfolio();
        // Confirm inline and clear the ticket so its quantity / prices / SL / TP can't ride
        // along on the next order.
        order_entry_->reset_after_fill(message);
    } catch (const std::exception& e) {
        // pt_place_order / pt_fill_order reject by throwing ("Insufficient margin", …).
        LOG_ERROR(TAG, QString("Paper order failed: %1").arg(e.what()));
        LOG_AUDIT("Orders", "Order rejected",
                  {{"venue", t.exchange},
                   {"mode", "paper"},
                   {"symbol", t.symbol},
                   {"side", t.side},
                   {"type", t.order_type},
                   {"qty", t.qty},
                   {"reason", QString::fromUtf8(e.what())}});
        QMessageBox::warning(this, tr("Order Rejected"),
                             tr("Paper order rejected:\n%1").arg(QString::fromUtf8(e.what())));
    }
}

void CryptoTradingScreen::on_paper_liquidated(const QVariantMap& event) {
    if (trading_mode_ != TradingMode::Paper || event.value(QStringLiteral("portfolio_id")).toString() != portfolio_id_)
        return;
    const QString symbol = event.value(QStringLiteral("symbol")).toString();
    order_entry_->show_notice(
        tr("⚠ The paper position %1 %2 was liquidated at %3: its loss had used the margin up.")
            .arg(event.value(QStringLiteral("side")).toString().toUpper(), symbol,
                 crypto::pair_price_with_unit(event.value(QStringLiteral("price")).toDouble(), symbol)),
        QStringLiteral("warning"));
    refresh_portfolio();
}

void CryptoTradingScreen::push_paper_holdings(const QVector<PtPosition>& positions) {
    double long_qty = 0.0;
    double short_qty = 0.0;
    for (const auto& p : positions) {
        if (p.symbol == selected_symbol_)
            (paper_close_side(p) == QLatin1String("sell") ? long_qty : short_qty) += std::abs(p.quantity);
    }
    order_entry_->set_held(long_qty, short_qty);
}

QString CryptoTradingScreen::book_paper_close(const PtPosition& p, double price, const QString& source) {
    // The released margin, fee and realized P&L are booked in the paper account's currency
    // at the pair's FX factor (lost on a restart): re-establish it from a real rate first.
    // None: the position stays open — never closed at 1:1. GUI thread: no waiting (wait_ms 0).
    QString fx_why;
    const bool fx_ready =
        cth_is_contract_symbol(p.symbol)
            ? cth_prepare_contract_fx(portfolio_id_, p.symbol, portfolio_.currency, true, &fx_why)
            : PaperMarkService::prepare_close_fx(portfolio_id_, p.symbol, QStringLiteral("CRYPTO"), 0, &fx_why);
    if (!fx_ready) {
        LOG_WARN(TAG, QString("Paper close of %1 not placed (FX): %2").arg(p.symbol, fx_why));
        return fx_why;
    }
    try {
        // Reduce-only: a close can never open the opposite position, whatever filled meanwhile.
        fill_paper_market(exchange_id_, portfolio_id_, p.symbol, paper_close_side(p), std::abs(p.quantity), price, true,
                          source, 0.0);
        return {};
    } catch (const std::exception& e) {
        LOG_ERROR(TAG, QString("Paper close of %1 failed: %2").arg(p.symbol, e.what()));
        return tr("%1 was not closed: %2").arg(p.symbol, QString::fromUtf8(e.what()));
    }
}

void CryptoTradingScreen::close_paper_positions(const QString& only_symbol) {
    if (portfolio_id_.isEmpty()) {
        QMessageBox::information(this, tr("Close Positions"),
                                 tr("The paper account has not loaded yet. Try again in a moment."));
        return;
    }
    if (account_action_busy_) {
        QMessageBox::information(this, tr("Close Positions"),
                                 tr("The previous cancel / close is still running — wait for its result."));
        return;
    }
    QStringList symbols;
    for (const auto& p : pt_get_positions(portfolio_id_)) {
        if (p.quantity != 0 && (only_symbol.isEmpty() || p.symbol == only_symbol) && !symbols.contains(p.symbol))
            symbols << p.symbol;
    }
    if (symbols.isEmpty()) {
        refresh_portfolio(); // closed meanwhile (a stop, another window)
        return;
    }
    account_action_busy_ = true;
    bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::ClosePositions, tr("CLOSING…"));
    with_current_prices(symbols, [this, pid = portfolio_id_, only_symbol](const QHash<QString, double>& prices,
                                                                          const QString& error) {
        account_action_busy_ = false;
        bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::None);
        if (trading_mode_ != TradingMode::Paper || portfolio_id_ != pid) {
            QMessageBox::warning(this, tr("Positions Not Closed"),
                                 tr("Nothing was closed: the exchange or the mode changed while the prices were being "
                                    "fetched."));
            return;
        }
        book_paper_closes(only_symbol, prices, error);
    });
}

void CryptoTradingScreen::book_paper_closes(const QString& only_symbol, const QHash<QString, double>& prices,
                                            const QString& error) {
    const QString source = only_symbol.isEmpty() ? QStringLiteral("close_all") : QStringLiteral("close_position");
    const QString account = portfolio_id_;
    QStringList not_closed;
    QVector<PtPosition> unpriced;
    for (const auto& p : pt_get_positions(portfolio_id_)) { // as they are now, not when the button was pressed
        if (p.quantity == 0 || (!only_symbol.isEmpty() && p.symbol != only_symbol))
            continue;
        const double price = prices.value(p.symbol);
        if (!(price > 0.0)) {
            unpriced.append(p);
            continue;
        }
        const QString why = book_paper_close(p, price, source);
        if (!why.isEmpty())
            not_closed << why;
    }
    if (!unpriced.isEmpty()) {
        // No price now: the exchange does not answer, or no longer lists the pair. The last
        // one known may be far from the market, so using it is the user's decision.
        QStringList rows;
        for (const auto& p : unpriced)
            rows << tr("%1 — last known price %2")
                        .arg(p.symbol, crypto::pair_price_with_unit(p.current_price, p.symbol));
        QString text =
            tr("%1 gives no current price for:").arg(exchange_id_.toUpper()) + QLatin1Char('\n') + dialog_rows(rows);
        if (!error.isEmpty())
            text += QLatin1String("\n\n") + tr("Reason: %1").arg(error);
        text += QLatin1String("\n\n") + tr("Close at the last known price? The market may be somewhere else by now, "
                                           "so the result would not be one you could have had.");
        const auto answer = QMessageBox::question(this, tr("No Current Price"), text,
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        for (const auto& p : unpriced) {
            if (answer != QMessageBox::Yes || portfolio_id_ != account)
                not_closed << tr("%1 was not closed: there is no current price for it.").arg(p.symbol);
            else if (!(p.current_price > 0.0))
                not_closed << tr("%1 was not closed: no price is known for it.").arg(p.symbol);
            else if (const QString why = book_paper_close(p, p.current_price, source); !why.isEmpty())
                not_closed << why;
        }
    }
    refresh_portfolio();
    if (!not_closed.isEmpty())
        QMessageBox::warning(this, tr("Positions Not Closed"), not_closed.join(QStringLiteral("\n\n")));
}

void CryptoTradingScreen::submit_live_order(const LiveContext& ctx, const QJsonObject& args) {
    // In-flight guard: the order is checked and sent on workers and the GUI
    // thread returns at once, so the submit button stays disabled until the end
    // — a double-click or held Ctrl+Enter must not start a second order (CR-07).
    order_entry_->set_submit_busy(true, tr("CHECKING…"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, args]() {
        QJsonObject prepared;
        try {
            prepared = ExchangeSessionManager::instance().session(ctx.exchange)->request_as(
                "prepare_order", args, ctx.creds, kPrepareTimeoutMs);
        } catch (...) {
            LOG_ERROR(TAG, fincept::logf("prepare_order threw",
                                         {{"exchange", ctx.exchange}, {"symbol", args.value("symbol").toString()}}));
            prepared = QJsonObject{{"error", QStringLiteral("could not check the order")}};
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, args, prepared]() {
                if (!self)
                    return;
                self->order_entry_->set_submit_busy(false);
                QString why;
                if (!self->live_context_current(ctx, &why)) {
                    self->order_entry_->show_order_refusal(tr("⚠ Nothing was sent: %1.").arg(why));
                    return;
                }
                if (prepared.contains("error")) {
                    QString msg = prepared.value("error").toString();
                    const QJsonArray alts = prepared.value("alternatives").toArray();
                    if (!alts.isEmpty() && !msg.contains(QStringLiteral("Choose one of"))) {
                        QStringList list;
                        for (const auto& a : alts)
                            list << a.toString();
                        msg += QLatin1Char('\n') + tr("Choose one of: %1").arg(list.join(", "));
                    }
                    LOG_WARN(TAG, QString("Order refused before sending (%1): %2").arg(ctx.exchange, msg));
                    self->order_entry_->show_order_refusal(tr("⚠ Not sent: %1").arg(msg));
                    return;
                }
                self->confirm_and_place(ctx, args, prepared);
            },
            Qt::QueuedConnection);
    });
}

QString CryptoTradingScreen::order_confirm_text(const LiveContext& ctx, const QJsonObject& p) const {
    const ResolvedMarket m = market_of(p);
    const QString base = p.value("base_ccy").toString();
    const QString quote = m.quote;
    const QString side = p.value("side").toString().toUpper();
    const QString type = p.value("type").toString().toUpper().replace(QLatin1Char('_'), QLatin1Char('-'));
    QStringList l;
    l << tr("Place this LIVE order with real funds?") << QString();
    l << tr("Exchange       %1   (%2)").arg(ctx.exchange.toUpper(), p.value("account").toString());
    l << tr("Market         %1").arg(m.describe());
    const QString requested = p.value("requested").toString();
    if (!requested.isEmpty() && requested != m.symbol)
        l << tr("               (selected pair: %1)").arg(requested);
    l << tr("Order          %1 %2").arg(side, type);
    if (p.value("qty_unit").toString() == QLatin1String("contracts"))
        l << tr("Quantity       %1 contracts").arg(num_text(p.value("qty").toDouble()));
    else
        l << tr("Quantity       %1 %2").arg(num_text(p.value("qty").toDouble()), base);
    if (m.kind != QLatin1String("spot")) {
        if (!p.value("base_amount").isDouble()) // a contract whose size in coins is not known here
            l << tr("Exchange size  %1 contracts").arg(p.value("amount_text").toString());
        else if (m.inverse)
            l << tr("Exchange size  %1 contracts × %2 %3 = %4 %3 (≈ %5 %6)")
                     .arg(p.value("amount_text").toString(), num_text(m.contract_size), quote,
                          num_text(p.value("notional").toDouble()), num_text(p.value("base_amount").toDouble()), base);
        else
            l << tr("Exchange size  %1 contracts × %2 %3 = %4 %3")
                     .arg(p.value("amount_text").toString(), num_text(m.contract_size), base,
                          num_text(p.value("base_amount").toDouble()));
    } else {
        l << tr("Exchange size  %1 %2").arg(p.value("amount_text").toString(), base);
    }
    if (!p.value("price").toString().isEmpty())
        l << tr("Limit price    %1 %2").arg(p.value("price").toString(), quote);
    if (!p.value("stop_price").toString().isEmpty())
        l << tr("Stop trigger   %1 %2 — triggers when the price %3 to it")
                 .arg(p.value("stop_price").toString(), quote,
                      side == QLatin1String("BUY") ? tr("rises") : tr("falls"));
    if (!p.value("sl").toString().isEmpty())
        l << tr("Stop loss      %1 %2 (closes at market when reached)").arg(p.value("sl").toString(), quote);
    if (!p.value("tp").toString().isEmpty())
        l << tr("Take profit    %1 %2 (closes at market when reached)").arg(p.value("tp").toString(), quote);
    // The exchange-precision strings above (price, stop, SL / TP, sizes) are shown
    // exactly as they will be sent; the estimates below go through the formatter,
    // each in its own currency (the notional in the daemon's notional_ccy, prices
    // in the market's quote asset).
    namespace fmt = fincept::ui::formatting;
    const double ref = p.value("ref_price").toDouble();
    if (p.value("notional").isDouble())
        l << tr("Notional       ≈ %1   (last price %2)")
                 .arg(fmt::money(p.value("notional").toDouble(), p.value("notional_ccy").toString()),
                      crypto::pair_price_with_unit(ref, m.symbol));
    else
        l << tr("Notional       not known   (last price %1)").arg(crypto::pair_price_with_unit(ref, m.symbol));
    if (!p.value("market_bound").toString().isEmpty())
        l << tr("Market order   fills only up to %1 (%2 from %3); any part that cannot fill there is cancelled")
                 .arg(p.value("market_bound").toString(),
                      fmt::pct(p.value("slippage").toString().toDouble() * 100.0, 2, false),
                      crypto::pair_price_with_unit(ref, m.symbol));
    if (p.value("spend").toDouble() > 0.0)
        l << tr("Market buy     sent as a spend of ≈ %1; the coins received depend on the fill price")
                 .arg(fmt::money(p.value("spend").toDouble(), quote));
    if (!p.value("margin_mode").toString().isEmpty())
        l << tr("Margin mode    %1 (sent with the order)").arg(p.value("margin_mode").toString());
    if (p.value("leverage_sent").toInt() > 0)
        l << tr("Leverage       %1x (sent with the order)").arg(p.value("leverage_sent").toInt());
    if (p.value("reduce_only").toBool(false))
        l << tr("Reduce-only    yes — can only shrink an open position");
    if (!p.value("client_order_id").isNull() && !p.value("client_order_id").toVariant().toString().isEmpty())
        l << tr("Client id      %1").arg(p.value("client_order_id").toVariant().toString());
    const QJsonArray warnings = p.value("warnings").toArray();
    if (!warnings.isEmpty()) {
        l << QString();
        for (const auto& w : warnings)
            l << tr("⚠ %1").arg(w.toString());
    }
    return l.join(QLatin1Char('\n'));
}

void CryptoTradingScreen::confirm_and_place(const LiveContext& ctx, const QJsonObject& args,
                                            const QJsonObject& prepared) {
    // C6: everything shown here comes from the prepared order (the snapshot taken
    // before the dialog), and exactly that is what place_order sends.
    QMessageBox box(QMessageBox::Warning, tr("Confirm Live Order"), order_confirm_text(ctx, prepared),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (auto* yes = box.button(QMessageBox::Yes))
        yes->setText(tr("Place order"));
    if (auto* yes = box.button(QMessageBox::Yes))
        yes->setProperty("fincept_agent_risk", "order");
    box.setDetailedText(tr("Exact exchange request (ccxt create_order):\n") +
                        QString::fromUtf8(QJsonDocument(prepared.value("create_order").toObject())
                                              .toJson(QJsonDocument::Indented)));
    if (box.exec() != QMessageBox::Yes) {
        order_entry_->show_notice(tr("Order not sent."), QStringLiteral("info"));
        return;
    }
    // Anything that moved while the dialog was open (a linked symbol group, a
    // state restore, an agent, another window's key change) cancels it.
    QString why;
    if (!live_context_current(ctx, &why) || prepared.value("account_id").toString() != ctx.account_id) {
        if (why.isEmpty())
            why = tr("the API key changed");
        QMessageBox::warning(this, tr("Order Not Sent"), tr("Nothing was sent: %1.").arg(why));
        return;
    }
    QJsonObject place = args;
    place["confirm_hash"] = prepared.value("confirm_hash");
    place["ref_price"] = prepared.value("ref_price");
    place["account_id"] = ctx.account_id;
    order_entry_->set_submit_busy(true, tr("SENDING…"));
    // Who placed it, captured AFTER the confirmation on the GUI thread: an agent that
    // answered the dialog inside its step is the agent; a person who pressed "Place
    // order" is outside any agent step, so the order is the person's ("ticket").
    // Carried to the outcome lines in a local copy of the prepared order (never sent).
    QJsonObject prepared_src = prepared;
    prepared_src[QStringLiteral("_order_source")] = capture_order_source(QStringLiteral("ticket"));
    LOG_AUDIT("Orders", "Order submitted",
              {{"venue", ctx.exchange},
               {"account", fincept::log_mask(ctx.account_id)},
               {"mode", "live"},
               {"symbol", prepared.value("market").toObject().value("symbol").toString()},
               {"side", prepared.value("side").toString()},
               {"type", prepared.value("type").toString()},
               {"qty", prepared.value("amount_text").toString()},
               {"price", prepared.value("price").toString()},
               {"stop", prepared.value("stop_price").toString()},
               {"client_id", prepared.value("client_order_id").toVariant().toString()},
               {"source", prepared_src.value(QStringLiteral("_order_source")).toString()}});
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, args, prepared = prepared_src, place]() {
        QJsonObject reply;
        try {
            reply = ExchangeSessionManager::instance().session(ctx.exchange)->request_as("place_order", place,
                                                                                         ctx.creds, kPlaceTimeoutMs);
        } catch (...) {
            LOG_ERROR(TAG, fincept::logf("place_order threw, outcome unknown",
                                         {{"exchange", ctx.exchange},
                                          {"symbol", place.value("symbol").toString()},
                                          {"side", place.value("side").toString()},
                                          {"qty", place.value("amount").toDouble()}}));
            reply = QJsonObject{{"error", QStringLiteral("unexpected error while sending")},
                                {"code", "UNKNOWN_ERROR"}};
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, args, prepared, reply]() {
                if (!self)
                    return;
                self->order_entry_->set_submit_busy(false);
                self->report_order_outcome(ctx, args, prepared, reply);
            },
            Qt::QueuedConnection);
    });
}

void CryptoTradingScreen::report_order_outcome(const LiveContext& ctx, const QJsonObject& args,
                                               const QJsonObject& prepared, const QJsonObject& reply) {
    QString outcome = crypto::account_change_outcome(reply);
    if (outcome == QLatin1String("accepted") && reply.value("exchange").toString() != ctx.exchange) {
        // The daemon echoes the venue; a mismatch should be impossible — treat as unknown.
        LOG_ERROR(TAG, QString("Order reply from '%1' for an order sent to '%2'")
                           .arg(reply.value("exchange").toString(), ctx.exchange));
        outcome = QStringLiteral("unknown");
    }
    const QString symbol = prepared.value("market").toObject().value("symbol").toString();
    const QString side = prepared.value("side").toString().toUpper();
    const QString type = prepared.value("type").toString().toUpper();
    const QString token = args.value("client_order_token").toString();
    const QString key = ticket_key(ctx.exchange, args);
    const QString err = reply.value("error").toString();
    const QString audit_cid = prepared.value("client_order_id").toVariant().toString();
    const QString audit_source = prepared.value(QStringLiteral("_order_source")).toString(); // see confirm_and_place
    if (outcome == QLatin1String("accepted"))
        LOG_AUDIT("Orders", "Order accepted",
                  {{"venue", ctx.exchange},
                   {"mode", "live"},
                   {"symbol", symbol},
                   {"side", side},
                   {"type", type},
                   {"client_id", audit_cid},
                   {"order_id", reply.value("id").toVariant().toString()},
                   {"status", reply.value("status").toString()},
                   {"source", audit_source}});
    else if (outcome == QLatin1String("rejected"))
        LOG_AUDIT("Orders", "Order rejected",
                  {{"venue", ctx.exchange},
                   {"mode", "live"},
                   {"symbol", symbol},
                   {"side", side},
                   {"type", type},
                   {"client_id", audit_cid},
                   {"reason", err},
                   {"source", audit_source}});
    else
        LOG_AUDIT("Orders", "Order outcome unknown",
                  {{"venue", ctx.exchange},
                   {"mode", "live"},
                   {"symbol", symbol},
                   {"side", side},
                   {"type", type},
                   {"client_id", audit_cid},
                   {"reason", err.isEmpty() ? QStringLiteral("no reply") : err},
                   {"source", audit_source}});

    if (outcome == QLatin1String("accepted")) {
        if (last_unknown_key_ == key)
            last_unknown_key_.clear();
        const QString id = reply.value("id").toVariant().toString();
        const QString status = reply.value("status").toString();
        const QJsonArray mismatch = reply.value("mismatch").toArray();
        const QString line = tr("%1 accepted %2 %3 %4 — order %5%6")
                                 .arg(ctx.exchange.toUpper(), side, type, symbol, id,
                                      status.isEmpty() ? QString() : tr(", status %1").arg(status));
        if (!mismatch.isEmpty()) {
            QStringList diffs;
            for (const auto& d : mismatch)
                diffs << d.toString();
            QMessageBox::warning(this, tr("Order Accepted — Check It"),
                                 tr("%1 accepted order %2 but reports details that differ from what was sent:\n%3\n\n"
                                    "Check the order on the exchange.")
                                     .arg(ctx.exchange.toUpper(), id, diffs.join(QLatin1Char('\n'))));
        } else if (status == QLatin1String("canceled") || status == QLatin1String("cancelled") ||
                   status == QLatin1String("rejected") || status == QLatin1String("expired")) {
            QMessageBox::information(this, tr("Order %1").arg(status),
                                     tr("%1 accepted order %2 and reports it %3 (filled %4). An immediate-or-cancel "
                                        "or post-only order that cannot execute ends this way.")
                                         .arg(ctx.exchange.toUpper(), id, status,
                                              reply.value("filled").toVariant().toString()));
        }
        order_entry_->reset_after_fill(line);
        refresh_live_account();
        return;
    }
    if (outcome == QLatin1String("rejected")) {
        // Definitely not placed: keep the ticket so it can be corrected.
        order_entry_->show_order_refusal(tr("⚠ Not placed: %1").arg(err));
        QMessageBox::warning(this, tr("Order Not Placed"),
                             tr("%1 did not place the %2 %3 order on %4:\n\n%5")
                                 .arg(ctx.exchange.toUpper(), side, type, symbol, err));
        return;
    }
    // Unknown: it may exist. Never re-send; refresh and look it up.
    last_unknown_token_ = token;
    last_unknown_key_ = key;
    last_unknown_at_ = QDateTime::currentMSecsSinceEpoch();
    const QString cid = prepared.value("client_order_id").toVariant().toString();
    order_entry_->reset_after_fill(tr("No confirmation for the last order — looking it up on %1…")
                                       .arg(ctx.exchange.toUpper()),
                                   QStringLiteral("warning"));
    QMessageBox::warning(
        this, tr("Order Not Confirmed"),
        tr("%1 has not confirmed the %2 %3 %4 order (%5).\n\n"
           "It MAY have been placed. Nothing was re-sent. Open Orders and Positions refresh now%6.\n\n"
           "If you enter the identical order again within 10 minutes it carries the same client order id, so an "
           "exchange that keeps ids unique rejects it as a duplicate.")
            .arg(ctx.exchange.toUpper(), side, type, symbol, err.isEmpty() ? tr("no reply") : err,
                 cid.isEmpty() ? tr("; this order carries no client order id, so check Open Orders")
                               : tr(", and the order is looked up by its client order id %1 in 3 s and again in "
                                    "10 s")
                                     .arg(cid)));
    reconcile_after_unconfirmed();
    if (!cid.isEmpty())
        look_up_unconfirmed_order(ctx, {symbol, token, cid, type.startsWith(QLatin1String("STOP"))}, 0);
}

void CryptoTradingScreen::look_up_unconfirmed_order(const LiveContext& ctx, const UnconfirmedOrder& order,
                                                    int attempt) {
    QPointer<CryptoTradingScreen> self = this;
    QTimer::singleShot(attempt == 0 ? 3000 : 7000, this, [self, ctx, order, attempt]() {
        if (!self)
            return;
        (void)QtConcurrent::run([self, ctx, order, attempt]() {
            const QJsonObject r = ExchangeSessionManager::instance()
                                      .session(ctx.exchange)
                                      ->request_as("find_order",
                                                   {{"symbol", order.symbol},
                                                    {"client_order_token", order.token},
                                                    {"client_order_id", order.client_id}},
                                                   ctx.creds, kAccountListTimeoutMs);
            if (!self)
                return;
            QMetaObject::invokeMethod(
                self,
                [self, ctx, order, attempt, r]() {
                    if (!self)
                        return;
                    const QString venue = ctx.exchange.toUpper();
                    const crypto::OrderLookup found = crypto::order_lookup_result(r);
                    if (found == crypto::OrderLookup::Found) {
                        const QJsonObject o = r.value("order").toObject();
                        if (self->last_unknown_token_ == order.token)
                            self->last_unknown_key_.clear();
                        self->order_entry_->show_notice(
                            tr("The unconfirmed order IS on %1: order %2, status %3, filled %4 of %5 — do not "
                               "place it again.")
                                .arg(venue, o.value("id").toVariant().toString(), o.value("status").toString(),
                                     o.value("filled").toVariant().toString(), o.value("amount").toVariant().toString()),
                            QStringLiteral("warning"));
                        self->refresh_live_account();
                        return;
                    }
                    if (attempt == 0 && found != crypto::OrderLookup::Unsupported) {
                        self->look_up_unconfirmed_order(ctx, order, 1);
                        return;
                    }
                    QString text;
                    switch (found) {
                        case crypto::OrderLookup::Found:
                            break;
                        case crypto::OrderLookup::Failed:
                            text = tr("Could not look the unconfirmed order up on %1 (%2) — check Open Orders on the "
                                      "exchange before placing it again.")
                                       .arg(venue, r.value("error").toString());
                            break;
                        case crypto::OrderLookup::Unsupported:
                            text = tr("%1: %2 — check Open Orders.").arg(venue, r.value("reason").toString());
                            break;
                        case crypto::OrderLookup::Incomplete:
                            // Not in the lists that answered: that proves nothing.
                            text = tr("The order with client id %1 was not found on %2, but not every list could be "
                                      "read, so it may still be there. Check Open Orders and the order history on the "
                                      "exchange before entering it again.")
                                       .arg(order.client_id, venue);
                            for (const QString& gap : crypto::listing_gaps(r, venue))
                                text += QLatin1Char(' ') + gap;
                            break;
                        case crypto::OrderLookup::NotThere:
                            text = tr("No order with client id %1 on %2 (open and recent orders searched): most likely "
                                      "it was not placed. Check the exchange before entering it again.")
                                       .arg(order.client_id, venue);
                            break;
                    }
                    if (order.is_stop &&
                        (found == crypto::OrderLookup::Incomplete || found == crypto::OrderLookup::NotThere))
                        text += QLatin1Char(' ') + tr("A stop that has already triggered is listed as a new order with "
                                                      "another id: look at your positions too.");
                    self->order_entry_->show_notice(text, QStringLiteral("warning"));
                },
                Qt::QueuedConnection);
        });
    });
}

void CryptoTradingScreen::on_cancel_order(const QString& order_id, const QString& order_symbol, const QString& kind) {
    LOG_AUDIT("Orders", "Order cancel requested",
              {{"venue", exchange_id_},
               {"mode", trading_mode_ == TradingMode::Paper ? "paper" : "live"},
               {"order_id", order_id},
               {"symbol", order_symbol}});
    if (trading_mode_ == TradingMode::Paper) {
        if (kind == QLatin1String(CryptoBottomPanel::kExitPlanKind)) {
            ExitPlans::instance().cancel(order_id.toLongLong());
            refresh_portfolio();
            return;
        }
        try {
            pt_cancel_order(order_id);
            OrderMatcher::instance().remove_order(order_id);
            LOG_AUDIT("Orders", "Order cancelled",
                      {{"venue", exchange_id_}, {"mode", "paper"}, {"order_id", order_id}, {"symbol", order_symbol}});
            refresh_portfolio();
        } catch (const std::exception& e) {
            LOG_ERROR(TAG, QString("Cancel failed: %1").arg(e.what()));
            QMessageBox::warning(this, tr("Cancel Failed"),
                                 tr("Could not cancel the order:\n%1").arg(QString::fromUtf8(e.what())));
        }
        return;
    }
    // The order's OWN symbol (the exchange's market symbol from the Open Orders
    // row); the selected pair only when the row has none and it is exact.
    const QString symbol = !order_symbol.isEmpty() ? order_symbol
                           : (market_.valid() && market_.match == QLatin1String("exact")) ? market_.symbol
                                                                                           : QString();
    if (symbol.isEmpty()) {
        QMessageBox::warning(this, tr("Cancel Failed"),
                             tr("Order %1 has no market to cancel it on; cancel it on the exchange.").arg(order_id));
        return;
    }
    const LiveContext ctx = live_context();
    // No confirmation (a fast cancel matters): the row says "CANCELLING…" and its button
    // is disabled until the exchange answers, so a second press cannot race the first.
    bottom_panel_->set_order_cancelling(order_id, true);
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, order_id, symbol, kind]() {
        QJsonObject args{{"order_id", order_id}, {"symbol", symbol}};
        if (!kind.isEmpty())
            args["kind"] = kind; // a stop is cancelled in its own list
        const QJsonObject r = ExchangeSessionManager::instance()
                                  .session(ctx.exchange)
                                  ->request_as("cancel_order", args, ctx.creds, kAccountCallTimeoutMs);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, r, order_id, symbol, venue = ctx.exchange]() {
                if (!self)
                    return;
                self->bottom_panel_->set_order_cancelling(order_id, false);
                const QString outcome = crypto::account_change_outcome(r);
                const QString err = r.value("error").toString();
                if (outcome == QLatin1String("accepted"))
                    LOG_AUDIT("Orders", "Order cancelled",
                              {{"venue", venue}, {"mode", "live"}, {"order_id", order_id}, {"symbol", symbol}});
                else if (outcome == QLatin1String("rejected"))
                    LOG_AUDIT("Orders", "Order cancel rejected",
                              {{"venue", venue},
                               {"mode", "live"},
                               {"order_id", order_id},
                               {"symbol", symbol},
                               {"reason", err}});
                else
                    LOG_AUDIT("Orders", "Order cancel outcome unknown",
                              {{"venue", venue},
                               {"mode", "live"},
                               {"order_id", order_id},
                               {"symbol", symbol},
                               {"reason", err.isEmpty() ? QStringLiteral("no reply") : err}});
                if (outcome == QLatin1String("unknown")) {
                    LOG_ERROR(TAG, QString("Live cancel not confirmed: %1").arg(err));
                    QMessageBox::warning(self, tr("Cancel Not Confirmed"),
                                         tr("The exchange has not confirmed the cancel of order %1 yet (%2).\n\n"
                                            "The order may already be cancelled or may still be open — check "
                                            "Open Orders, which refresh over the next few seconds.")
                                             .arg(order_id, err));
                    self->reconcile_after_unconfirmed();
                    return;
                }
                if (outcome == QLatin1String("rejected"))
                    QMessageBox::warning(self, tr("Cancel Failed"), tr("Could not cancel the order:\n%1").arg(err));
                self->refresh_live_account();
            },
            Qt::QueuedConnection);
    });
}

void CryptoTradingScreen::on_ob_price_clicked(double price) {
    // Fill the ticket's limit-price box. This used to call set_current_price(),
    // which only overwrites the MARK readout and the cost-basis price, so a
    // book click never reached the order ticket at all. The book is the stream
    // of the resolved market — the same market an order goes to.
    order_entry_->set_limit_price(price);
}

void CryptoTradingScreen::on_search_requested(const QString& filter) {
    QPointer<CryptoTradingScreen> self = this;
    const QString ex = exchange_id_;
    (void)QtConcurrent::run([self, filter, ex]() {
        if (!self)
            return;
        // Spot pairs and perpetuals: the daemon returns what the ticket can trade there.
        auto markets = ExchangeSessionManager::instance().session(ex)->fetch_markets(QString(), filter);
        QMetaObject::invokeMethod(
            self,
            [self, markets, ex]() {
                if (!self || self->exchange_id_ != ex)
                    return;
                self->watchlist_->set_search_results(markets);
            },
            Qt::QueuedConnection);
    });
}

bool CryptoTradingScreen::is_perp_market() const {
    // From the resolved market: a Hyperliquid spot token or a spot pair is not a
    // perp even on a perps venue. Until it is known, a settled pair
    // ("BTC/USDC:USDC") or the perps venue is the best guess for the controls.
    if (market_.valid())
        return market_.is_contract();
    return exchange_id_ == QLatin1String("hyperliquid") || selected_symbol_.contains(QLatin1Char(':'));
}

void CryptoTradingScreen::update_futures_visibility() {
    if (order_entry_)
        order_entry_->set_futures_mode(is_perp_market());
}

// ── Bulk actions (H7: scope explicit, listed fresh, defaults to the market on screen) ──

void CryptoTradingScreen::on_cancel_all_orders() {
    if (trading_mode_ == TradingMode::Paper) {
        if (portfolio_id_.isEmpty())
            return;
        // What the table lists: resting orders, partly filled ones too.
        const auto open = PaperTradingRepository::instance().get_open_orders(portfolio_id_);
        QStringList failed;
        if (open.is_err())
            failed << tr("The open orders could not be read: %1").arg(QString::fromStdString(open.error()));
        for (const auto& o : open.is_ok() ? open.value() : QVector<PtOrder>{}) {
            try {
                pt_cancel_order(o.id);
                OrderMatcher::instance().remove_order(o.id);
                LOG_AUDIT("Orders", "Order cancelled",
                          {{"venue", exchange_id_},
                           {"mode", "paper"},
                           {"order_id", o.id},
                           {"symbol", o.symbol},
                           {"source", "cancel_all"}});
            } catch (const std::exception& e) { // the others are still cancelled
                LOG_ERROR(TAG, QString("Paper cancel of %1 failed: %2").arg(o.id, e.what()));
                failed << tr("%1 %2 %3 was not cancelled: %4")
                              .arg(o.side.toUpper(), crypto::format_size(o.quantity), o.symbol,
                                   QString::fromUtf8(e.what()));
            }
        }
        // And the stops and targets, which stand in the same table.
        for (const auto& plan : ExitPlans::instance().plans_of(portfolio_id_))
            if (exit_is_open(plan))
                ExitPlans::instance().cancel(plan.id);
        refresh_portfolio();
        if (!failed.isEmpty())
            QMessageBox::warning(this, tr("Cancel All Orders"), dialog_rows(failed));
        return;
    }
    if (account_action_busy_) {
        QMessageBox::information(this, tr("Cancel Orders"),
                                 tr("The previous cancel / close is still running — wait for its result."));
        return;
    }
    const LiveContext ctx = live_context();
    const QString scope = market_.valid() && market_.match == QLatin1String("exact") ? market_.symbol : QString();
    account_action_busy_ = true;
    bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::CancelOrders, tr("READING ORDERS…"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, scope]() {
        auto* s = ExchangeSessionManager::instance().session(ctx.exchange);
        // Fresh: the market in scope, then the whole account (some venues refuse
        // an account-wide listing; then only the scope can be offered).
        QJsonObject in_scope;
        if (!scope.isEmpty())
            in_scope = s->request_as("fetch_open_orders", {{"symbol", scope}}, ctx.creds, kAccountCallTimeoutMs);
        const QJsonObject all = s->request_as("fetch_open_orders", {}, ctx.creds, kAccountListTimeoutMs);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, scope, in_scope, all]() {
                if (!self)
                    return;
                self->account_action_busy_ = false;
                self->bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::None);
                QString why;
                if (!self->live_context_current(ctx, &why)) {
                    QMessageBox::warning(self, tr("Not Cancelled"), tr("Nothing was sent: %1.").arg(why));
                    return;
                }
                self->confirm_cancel_orders(ctx, scope, in_scope, all);
            },
            Qt::QueuedConnection);
    });
}

void CryptoTradingScreen::confirm_cancel_orders(const LiveContext& ctx, const QString& scope,
                                                const QJsonObject& in_scope, const QJsonObject& all) {
    const QString venue = ctx.exchange.toUpper();
    const crypto::OpenOrderSplit found =
        crypto::split_open_orders(in_scope.value("orders").toArray(), all.value("orders").toArray(), scope);
    const QJsonArray scoped = found.here;
    const QJsonArray every = crypto::merge_open_orders(found.here, found.elsewhere);
    const int others = static_cast<int>(found.elsewhere.size());
    // What these lists do not show cannot be cancelled from here, and must not go unsaid.
    QStringList scope_gaps = crypto::listing_gaps(in_scope, venue);
    if (in_scope.contains("error"))
        scope_gaps
            << tr("The open orders of %1 could not be listed: %2").arg(scope, in_scope.value("error").toString());
    QStringList gaps = scope_gaps + crypto::listing_gaps(all, venue);
    if (all.contains("error"))
        gaps << tr("The orders of the whole account could not be listed: %1").arg(all.value("error").toString());
    gaps.removeDuplicates();

    const QString where = scope.isEmpty() ? tr("the whole %1 account").arg(venue) : scope;
    if (every.isEmpty()) {
        if (gaps.isEmpty())
            QMessageBox::information(this, tr("Cancel Live Orders"), tr("No open orders on %1.").arg(venue));
        else
            QMessageBox::warning(this, tr("Cancel Live Orders"),
                                 tr("No open orders were listed, but the list is not complete. Check %1 itself.\n\n%2")
                                     .arg(venue, gaps.join(QLatin1Char('\n'))));
        return;
    }
    QStringList lines;
    for (const auto& v : scoped)
        lines << crypto::open_order_line(v.toObject());
    QString text = tr("Cancel these LIVE orders on %1 (%2)?\n\n").arg(where, ctx.account_label) +
                   (lines.isEmpty() ? tr("(none on %1)").arg(where) : dialog_rows(lines));
    if (others > 0) {
        QStringList other_lines;
        for (const auto& v : found.elsewhere)
            other_lines << crypto::open_order_line(v.toObject());
        text += QLatin1String("\n\n") +
                tr("%1 other open order(s) on other markets are NOT affected unless you choose the whole account:")
                    .arg(others) +
                QLatin1Char('\n') + dialog_rows(other_lines);
    }
    if (!gaps.isEmpty())
        text += QLatin1String("\n\n") + tr("Not in this list, so not cancelled here:") + QLatin1Char('\n') +
                gaps.join(QLatin1Char('\n'));
    QMessageBox box(QMessageBox::Warning, tr("Cancel Live Orders"), text, QMessageBox::NoButton, this);
    QAbstractButton* scope_btn =
        scoped.isEmpty()
            ? nullptr
            : box.addButton(tr("Cancel orders on %1 (%2)").arg(where).arg(scoped.size()), QMessageBox::AcceptRole);
    QAbstractButton* all_btn = others > 0
                                   ? box.addButton(tr("Cancel orders on the whole account (%1)").arg(every.size()),
                                                   QMessageBox::DestructiveRole)
                                   : nullptr;
    for (QAbstractButton* b : {scope_btn, all_btn})
        if (b)
            b->setProperty("fincept_agent_risk", "order");
    QPushButton* keep = box.addButton(tr("Keep"), QMessageBox::RejectRole);
    box.setDefaultButton(keep);
    box.setEscapeButton(keep);
    box.exec();
    const QAbstractButton* clicked = box.clickedButton();
    if (!clicked || (clicked != scope_btn && clicked != all_btn))
        return;
    QString why;
    if (!live_context_current(ctx, &why)) {
        QMessageBox::warning(this, tr("Not Cancelled"), tr("Nothing was sent: %1.").arg(why));
        return;
    }
    if (clicked == all_btn)
        cancel_orders(ctx, every, gaps);
    else
        cancel_orders(ctx, scoped, scope.isEmpty() ? gaps : scope_gaps);
}

void CryptoTradingScreen::cancel_orders(const LiveContext& ctx, const QJsonArray& orders, const QStringList& gaps) {
    account_action_busy_ = true;
    bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::CancelOrders, tr("CANCELLING…"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, orders, gaps]() {
        auto* s = ExchangeSessionManager::instance().session(ctx.exchange);
        int done = 0;
        QStringList refused;
        QStringList unknown;
        for (const auto& v : orders) {
            const QJsonObject o = v.toObject();
            const QString id = o.value("id").toVariant().toString();
            const QString symbol = o.value("symbol").toString();
            if (id.isEmpty()) {
                refused << tr("%1 — the exchange gives no id to cancel it with").arg(crypto::open_order_line(o));
                continue;
            }
            // "kind": a stop is cancelled in its own list, or the exchange answers "no such order".
            const QJsonObject r = s->request_as(
                "cancel_order", {{"order_id", id}, {"symbol", symbol}, {"kind", crypto::open_order_kind(o)}}, ctx.creds,
                kAccountCallTimeoutMs);
            const QString outcome = crypto::account_change_outcome(r);
            const QString err = r.value("error").toString();
            if (outcome == QLatin1String("accepted")) {
                ++done;
                LOG_AUDIT("Orders", "Order cancelled",
                          {{"venue", ctx.exchange},
                           {"mode", "live"},
                           {"order_id", id},
                           {"symbol", symbol},
                           {"source", "cancel_all"}});
                continue;
            }
            const bool rejected = outcome == QLatin1String("rejected");
            LOG_AUDIT("Orders", rejected ? "Order cancel rejected" : "Order cancel outcome unknown",
                      {{"venue", ctx.exchange},
                       {"mode", "live"},
                       {"order_id", id},
                       {"symbol", symbol},
                       {"reason", err.isEmpty() ? QStringLiteral("no reply") : err},
                       {"source", "cancel_all"}});
            (rejected ? refused : unknown)
                << tr("%1 — %2").arg(crypto::open_order_line(o), err.isEmpty() ? tr("no reply") : err);
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, done, refused, unknown, gaps]() {
                if (!self)
                    return;
                self->account_action_busy_ = false;
                self->bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::None);
                LOG_INFO(TAG, QString("Cancelled %1 live order(s), %2 refused, %3 not confirmed")
                                  .arg(done)
                                  .arg(refused.size())
                                  .arg(unknown.size()));
                if (unknown.isEmpty())
                    self->refresh_live_account();
                else
                    self->reconcile_after_unconfirmed();
                if (refused.isEmpty() && unknown.isEmpty() && gaps.isEmpty())
                    return;
                QStringList parts{tr("%1 order(s) cancelled.").arg(done)};
                if (!refused.isEmpty())
                    parts << tr("NOT cancelled (%1):").arg(refused.size()) + QLatin1Char('\n') + dialog_rows(refused);
                if (!unknown.isEmpty())
                    parts
                        << tr("Not confirmed (%1) — cancelled or still open, check Open Orders:").arg(unknown.size()) +
                               QLatin1Char('\n') + dialog_rows(unknown);
                if (!gaps.isEmpty())
                    parts << tr("Orders this list did not show are still open, if there are any:") + QLatin1Char('\n') +
                                 gaps.join(QLatin1Char('\n'));
                QMessageBox::warning(self, tr("Cancel Live Orders"), parts.join(QStringLiteral("\n\n")));
            },
            Qt::QueuedConnection);
    });
}

void CryptoTradingScreen::on_close_all_positions() {
    if (trading_mode_ == TradingMode::Paper)
        close_paper_positions(QString());
    else
        close_live_positions(QString());
}

void CryptoTradingScreen::on_close_position(const QString& symbol) {
    if (symbol.isEmpty())
        return;
    if (trading_mode_ == TradingMode::Paper)
        close_paper_positions(symbol);
    else
        close_live_positions(symbol);
}

void CryptoTradingScreen::close_live_positions(const QString& only_symbol) {
    // H5 / H7: positions are read fresh; each close is prepared like a ticket
    // order (reduce-only, sized in the position's own contracts, a slippage
    // bound where the venue has no market orders, e.g. Hyperliquid) and listed
    // in one confirmation; only what was listed is sent.
    if (account_action_busy_) {
        QMessageBox::information(this, tr("Close Positions"),
                                 tr("The previous cancel / close is still running — wait for its result."));
        return;
    }
    const LiveContext ctx = live_context();
    const QString scope = !only_symbol.isEmpty() ? only_symbol
                          : (market_.valid() && market_.match == QLatin1String("exact")) ? market_.symbol
                                                                                          : QString();
    const QString ticket_margin = order_entry_->margin_mode();
    const int ticket_leverage = order_entry_->leverage();
    account_action_busy_ = true;
    bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::ClosePositions, tr("READING POSITIONS…"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, scope, only_symbol, ticket_margin, ticket_leverage]() {
        auto* s = ExchangeSessionManager::instance().session(ctx.exchange);
        // One position: ask for its market (an account-wide list may leave its kind of
        // contract out). All of them: every kind of contract the exchange has.
        const QJsonObject pos =
            only_symbol.isEmpty()
                ? s->request_as("fetch_positions", {}, ctx.creds, kAccountListTimeoutMs)
                : s->request_as("fetch_positions", {{"symbol", only_symbol}}, ctx.creds, kAccountCallTimeoutMs);
        QVector<QJsonObject> args_in, prep_in, args_out, prep_out;
        // Positions that cannot be closed from here, and lists that did not answer: both are named.
        QStringList problems = crypto::listing_gaps(pos, ctx.exchange.toUpper());
        for (const auto& v : pos.value("positions").toArray()) {
            const QJsonObject p = v.toObject();
            const QString sym = p.value("symbol").toString();
            const double contracts = p.value("contracts").toDouble();
            if (sym.isEmpty() || contracts == 0)
                continue;
            if (!only_symbol.isEmpty() && sym != only_symbol)
                continue;
            const QString close_side = live_close_side(p, contracts);
            if (close_side.isEmpty()) {
                problems << tr("%1: the exchange did not report whether this position is long or short (side "
                               "\"%2\"), so it is not closed here — close it on the exchange.")
                                .arg(sym, p.value("side").toString());
                continue;
            }
            QString margin = p.value("marginMode").toString().toLower();
            if (margin != QLatin1String("cross") && margin != QLatin1String("isolated"))
                margin = ticket_margin;
            int lev = static_cast<int>(p.value("leverage").toDouble());
            if (lev < 1)
                lev = ticket_leverage;
            QJsonObject a{{"symbol", sym},
                          {"side", close_side},
                          {"type", "market"},
                          {"amount", std::abs(contracts)},
                          {"amount_unit", "contracts"},
                          {"reduce_only", true},
                          {"whole_position", true},
                          {"margin_mode", margin},
                          {"leverage", lev},
                          {"client_order_token", new_client_token()}};
            const QJsonObject own = p.value("close_args").toObject(); // e.g. which isolated position it is
            for (auto it = own.constBegin(); it != own.constEnd(); ++it)
                a.insert(it.key(), it.value());
            const QJsonObject prep = s->request_as("prepare_order", a, ctx.creds, kPrepareTimeoutMs);
            if (prep.contains("error")) {
                problems << tr("%1: cannot be closed from here — %2").arg(sym, prep.value("error").toString());
                continue;
            }
            const bool in_scope = scope.isEmpty() || sym == scope;
            (in_scope ? args_in : args_out).append(a);
            (in_scope ? prep_in : prep_out).append(prep);
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, scope, only_symbol, pos, args_in, prep_in, args_out, prep_out, problems]() {
                if (!self)
                    return;
                self->account_action_busy_ = false;
                self->bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::None);
                QString why;
                if (!self->live_context_current(ctx, &why)) {
                    QMessageBox::warning(self, tr("Positions Not Closed"), tr("Nothing was sent: %1.").arg(why));
                    return;
                }
                if (pos.contains("error")) {
                    QMessageBox::warning(self, tr("Close Positions"),
                                         tr("Could not read positions from %1:\n%2")
                                             .arg(ctx.exchange.toUpper(), pos.value("error").toString()));
                    return;
                }
                const QString where = scope.isEmpty() ? tr("the whole %1 account").arg(ctx.exchange.toUpper()) : scope;
                if (prep_in.isEmpty() && prep_out.isEmpty()) {
                    if (problems.isEmpty())
                        QMessageBox::information(self, tr("Close Positions"), tr("No open position on %1.").arg(where));
                    else
                        QMessageBox::warning(self, tr("Close Positions"),
                                             tr("There is nothing that can be closed from here:\n\n%1")
                                                 .arg(problems.join(QLatin1Char('\n'))));
                    return;
                }
                QStringList lines;
                for (const auto& p : prep_in)
                    lines << prepared_line(p);
                QString text = tr("Close these LIVE positions on %1 (%2) with reduce-only market orders?\n\n")
                                   .arg(where, ctx.account_label) +
                               (lines.isEmpty() ? tr("(no open position on %1)").arg(where) : dialog_rows(lines));
                if (!prep_out.isEmpty()) {
                    QStringList other_lines;
                    for (const auto& p : prep_out)
                        other_lines << prepared_line(p);
                    text += QLatin1String("\n\n") +
                            tr("%1 position(s) on other markets are NOT affected unless you choose the whole account:")
                                .arg(prep_out.size()) +
                            QLatin1Char('\n') + dialog_rows(other_lines);
                }
                if (!problems.isEmpty())
                    text += QLatin1String("\n\n") + tr("Not closed from here:") + QLatin1Char('\n') +
                            problems.join(QLatin1Char('\n'));
                QMessageBox box(QMessageBox::Warning, tr("Close Live Positions"), text, QMessageBox::NoButton, self);
                QAbstractButton* scope_btn =
                    prep_in.isEmpty()
                        ? nullptr
                        : box.addButton(tr("Close positions on %1 (%2)").arg(where).arg(prep_in.size()),
                                        QMessageBox::AcceptRole);
                QAbstractButton* all_btn =
                    (!prep_out.isEmpty() && only_symbol.isEmpty())
                        ? box.addButton(tr("Close positions on the whole account (%1)")
                                            .arg(prep_in.size() + prep_out.size()),
                                        QMessageBox::DestructiveRole)
                        : nullptr;
                for (QAbstractButton* b : {scope_btn, all_btn})
                    if (b)
                        b->setProperty("fincept_agent_risk", "order");
                QPushButton* keep = box.addButton(tr("Keep"), QMessageBox::RejectRole);
                box.setDefaultButton(keep);
                box.setEscapeButton(keep);
                box.exec();
                const QAbstractButton* clicked = box.clickedButton();
                if (!clicked || clicked == keep || (clicked != scope_btn && clicked != all_btn))
                    return;
                QVector<QJsonObject> a = args_in, p = prep_in;
                if (clicked == all_btn) {
                    a += args_out;
                    p += prep_out;
                }
                self->place_prepared_batch(ctx, a, p, BatchKind::Close);
            },
            Qt::QueuedConnection);
    });
}

void CryptoTradingScreen::place_prepared_batch(const LiveContext& ctx, const QVector<QJsonObject>& args,
                                               const QVector<QJsonObject>& prepared, BatchKind kind) {
    const bool closes = kind == BatchKind::Close;
    const QString title = closes ? tr("Close Live Positions") : tr("Live Orders");
    QString why;
    if (!live_context_current(ctx, &why)) {
        QMessageBox::warning(this, title, tr("Nothing was sent: %1.").arg(why));
        return;
    }
    if (closes) {
        account_action_busy_ = true;
        bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::ClosePositions, tr("CLOSING…"));
    } else {
        order_entry_->set_submit_busy(true, tr("SENDING…"));
    }
    // As for one order: whoever answered the question.
    const QString source = closes ? QStringLiteral("position_close") : capture_order_source(QStringLiteral("ticket"));
    QPointer<CryptoTradingScreen> self = this;
    (void)QtConcurrent::run([self, ctx, args, prepared, title, closes, source]() {
        auto* s = ExchangeSessionManager::instance().session(ctx.exchange);
        QStringList lines;
        int unknown = 0;
        int accepted = 0;
        bool ended = false;
        UnconfirmedOrder lost;
        for (int i = 0; i < args.size() && i < prepared.size(); ++i) {
            if (ended) {
                lines << tr("– %1 — not sent").arg(prepared_line(prepared[i]));
                continue;
            }
            QJsonObject place = args[i];
            place["confirm_hash"] = prepared[i].value("confirm_hash");
            place["ref_price"] = prepared[i].value("ref_price");
            place["account_id"] = ctx.account_id;
            const QString close_symbol = prepared[i].value("market").toObject().value("symbol").toString();
            LOG_AUDIT("Orders", "Order submitted",
                      {{"venue", ctx.exchange},
                       {"account", fincept::log_mask(ctx.account_id)},
                       {"mode", "live"},
                       {"symbol", close_symbol},
                       {"side", prepared[i].value("side").toString()},
                       {"type", prepared[i].value("type").toString()},
                       {"qty", prepared[i].value("amount_text").toString()},
                       {"price", prepared[i].value("price").toString()},
                       {"client_id", prepared[i].value("client_order_id").toVariant().toString()},
                       {"source", source}});
            const QJsonObject r = s->request_as("place_order", place, ctx.creds, kPlaceTimeoutMs);
            QString outcome = crypto::account_change_outcome(r);
            if (outcome == QLatin1String("accepted") && r.value("exchange").toString() != ctx.exchange)
                outcome = QStringLiteral("unknown");
            LOG_AUDIT("Orders", closes ? "Position close result" : "Ladder order result",
                      {{"venue", ctx.exchange},
                       {"mode", "live"},
                       {"symbol", close_symbol},
                       {"outcome", outcome},
                       {"order_id", r.value("id").toVariant().toString()},
                       {"reason", r.value("error").toString()}});
            const QString what = prepared_line(prepared[i]);
            ended = !closes && outcome != QLatin1String("accepted");
            if (outcome == QLatin1String("accepted"))
                ++accepted;
            if (outcome == QLatin1String("accepted"))
                lines << tr("✓ %1 — order %2%3")
                             .arg(what, r.value("id").toVariant().toString(),
                                  r.value("status").toString().isEmpty() ? QString()
                                                                         : tr(", %1").arg(r.value("status").toString()));
            else if (outcome == QLatin1String("rejected"))
                lines << tr("✗ %1 — not placed: %2").arg(what, r.value("error").toString());
            else {
                ++unknown;
                lost = {close_symbol, args[i].value("client_order_token").toString(),
                        prepared[i].value("client_order_id").toVariant().toString(), false};
                lines << tr("? %1 — NOT CONFIRMED, it may have been placed (%2); not re-sent")
                             .arg(what, r.value("error").toString());
            }
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, ctx, lines, unknown, accepted, lost, title, closes]() {
                if (!self)
                    return;
                if (closes) {
                    self->account_action_busy_ = false;
                    self->bottom_panel_->set_bulk_busy(CryptoBottomPanel::BulkAction::None);
                } else {
                    self->order_entry_->set_submit_busy(false);
                    const bool all = accepted == lines.size();
                    // The ticket is emptied whatever happened: pressed again it would place the first orders twice.
                    self->order_entry_->reset_after_fill(
                        tr("%1 of %2 orders placed on %3").arg(accepted).arg(lines.size()).arg(ctx.exchange.toUpper()),
                        all ? QStringLiteral("info") : QStringLiteral("warning"));
                    if (unknown > 0 && !lost.client_id.isEmpty())
                        self->look_up_unconfirmed_order(ctx, lost, 0);
                }
                // Each order was written to the audit log as it was answered.
                LOG_DEBUG(TAG, title + ": " + lines.join(" | "));
                QMessageBox::information(self, title, lines.join(QLatin1Char('\n')));
                if (unknown > 0)
                    self->reconcile_after_unconfirmed();
                else
                    self->refresh_live_account();
            },
            Qt::QueuedConnection);
    });
}

// ============================================================================
// Refresh Functions
// ============================================================================

// ============================================================================
// WS Update Coalescing — flush accumulated data to UI at 10fps
// ============================================================================

} // namespace fincept::screens
