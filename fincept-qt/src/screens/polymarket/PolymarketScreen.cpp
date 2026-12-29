#include "screens/polymarket/PolymarketScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/common/CommandRows.h"
#include "screens/polymarket/PolymarketActivityFeed.h"
#include "screens/polymarket/PolymarketBrowsePanel.h"
#include "screens/polymarket/PolymarketCommandBar.h"
#include "screens/polymarket/PolymarketDetailPanel.h"
#include "screens/polymarket/PolymarketLeaderboard.h"
#include "screens/polymarket/PolymarketOrderBlotter.h"
#include "screens/polymarket/PolymarketPriceChart.h"
#include "screens/polymarket/PolymarketStatusBar.h"
#include "screens/polymarket/PredictionAccountDialog.h"
#include "services/polymarket/PolymarketService.h"
#include "services/prediction/MarketFigures.h"
#include "services/prediction/PredictionCredentialStore.h"
#include "services/prediction/PredictionExchangeAdapter.h"
#include "services/prediction/PredictionExchangeRegistry.h"
#include "services/prediction/kalshi/KalshiAdapter.h"
#include "services/prediction/polymarket/PolymarketAdapter.h"
#include "trading/OrderSourceCapture.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QPointer>
#include <QRegularExpression>
#include <QSplitter>
#include <QTimeZone>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>
#include <memory>
#include <utility>

namespace pm_fmt = fincept::ui::formatting;

namespace fincept::screens {

namespace pred = fincept::services::prediction;
namespace pmx = fincept::services::polymarket;
using namespace fincept::screens::polymarket;

static QString kPolymarketId() {
    return QStringLiteral("polymarket");
}

// ── Constructor / Destructor ────────────────────────────────────────────────

PolymarketScreen::PolymarketScreen(QWidget* parent) : QWidget(parent) {
    setObjectName("polyScreen");
    setStyleSheet(QString("background: %1;").arg(ui::colors::BG_BASE()));
    build_ui();

    // The exchange accents re-derive the sub-panels' own stylesheets and rebuild
    // rows / chips (stylesheets, show / hide, size hints): run once the appearance
    // change has settled, never inside theme_changed.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this,
            [this]() { refresh_presentation_colors(); });

    // Polymarket-only enrichments (price summary, top holders, comments,
    // related markets) only fire when the active adapter is Polymarket, but
    // the underlying service signals are always connected so the screen
    // doesn't re-wire every exchange swap. The guard lives at emit time.
    connect_polymarket_extras();

    refresh_timer_ = new QTimer(this);
    refresh_timer_->setInterval(60000);
    connect(refresh_timer_, &QTimer::timeout, this, &PolymarketScreen::on_refresh);

    // A list request that neither answers nor fails must not leave the skeleton up.
    list_watchdog_ = new QTimer(this);
    list_watchdog_->setSingleShot(true);
    list_watchdog_->setInterval(45000);
    connect(list_watchdog_, &QTimer::timeout, this, [this]() {
        LOG_WARN("PredictionMarkets", logf("Market list request did not answer in time",
                                           {{"exchange", wired_adapter_id_}, {"view", active_view_}, {"timeout_s", 45}}));
        command_bar_->set_loading(false);
        browse_panel_->set_error(tr("The exchange did not answer. Check your connection, then try again."));
        settle_detail_without_list(tr("The market list could not be loaded — use RETRY on the left."));
    });

    LOG_DEBUG("PredictionMarkets", "Screen constructed");
}

PolymarketScreen::~PolymarketScreen() {
    unsubscribe_current();
    disconnect_active_adapter();
    for (const auto& c : polymarket_extras_connections_)
        QObject::disconnect(c);
    polymarket_extras_connections_.clear();
}

// ── Visibility (P3) ─────────────────────────────────────────────────────────

void PolymarketScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh_timer_->start();
    if (first_show_) {
        first_show_ = false;

        auto& reg = pred::PredictionExchangeRegistry::instance();
        const QStringList ids = reg.available_ids();
        QStringList labels;
        labels.reserve(ids.size());
        for (const auto& id : ids) {
            auto* adapter = reg.adapter(id);
            labels.push_back(adapter ? adapter->display_name() : id);
        }
        if (ids.isEmpty()) {
            command_bar_->set_exchanges({kPolymarketId()}, {"Polymarket"}, kPolymarketId());
        } else {
            command_bar_->set_exchanges(ids, labels, reg.active_id());
        }

        // Listen for adapter-side credential / error events across every
        // registered adapter so the status bar + account chip stay in sync
        // regardless of which exchange is active.
        for (const QString& id : reg.available_ids()) {
            if (auto* a = reg.adapter(id)) {
                connect(a, &pred::PredictionExchangeAdapter::credentials_changed, this, [this]() {
                    refresh_account_state();
                    // The trade ticket + blotter were only (de)activated when an adapter was
                    // wired, so connecting (or clearing) an account left them stale until the
                    // user switched exchange and back.
                    refresh_trading_state();
                });
            }
        }

        // Wire the initially-active adapter and pull the first view (or the restored
        // search — restore_state() puts the saved query in the box but never ran it).
        connect_active_adapter();
        // Reflect any previously-saved credentials in the account chip and the TRADE
        // tab — a stored account that cannot be read is shown as such, not as "none".
        refresh_account_state();
        const QString restored_query = command_bar_->search_text().trimmed();
        if (!restored_query.isEmpty())
            on_search_submitted(restored_query);
        else
            load_current_view();
    }
    if (has_selection_ && !subscribed_asset_ids_.isEmpty()) {
        if (auto* a = active_adapter())
            a->subscribe_market(subscribed_asset_ids_);
    }
    // A list that arrived while the screen was hidden: select its first market now.
    if (auto_select_pending_)
        auto_select_default();
}

void PolymarketScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    refresh_timer_->stop();
    // Drop the live market subscription while hidden (D3 / P3): showEvent re-subscribes
    // subscribed_asset_ids_, which is kept. Without this the socket (and its order-book
    // delta stream) stayed open for the whole time the screen was off-screen.
    if (has_selection_ && !subscribed_asset_ids_.isEmpty()) {
        if (auto* a = active_adapter())
            a->unsubscribe_market(subscribed_asset_ids_);
    }
}

// ── UI Build ────────────────────────────────────────────────────────────────

void PolymarketScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    command_bar_ = new PolymarketCommandBar(this);
    root->addWidget(command_bar_);

    const QString splitter_css = QString("QSplitter::handle { background: %1; }").arg(ui::colors::BORDER_MED());

    // Splitters join the screen before they are filled and every panel is built
    // inside its final parent: moving finished panels into a new parent re-computes
    // the stylesheet of every widget in them.
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setHandleWidth(1);
    splitter->setStyleSheet(splitter_css);
    root->addWidget(splitter, 1);

    // Browse panel: slightly wider for readability, fixed range so it
    // never squeezes so small cards become unreadable.
    browse_panel_ = new PolymarketBrowsePanel(splitter);
    browse_panel_->setMinimumWidth(300);
    browse_panel_->setMaximumWidth(460);


    // Order blotter: collapsed by default, expands when account is connected.
    auto* detail_splitter = new QSplitter(Qt::Vertical, splitter);
    detail_panel_ = new PolymarketDetailPanel(detail_splitter);
    order_blotter_ = new PolymarketOrderBlotter(detail_splitter);
    order_blotter_->setMinimumHeight(110);
    order_blotter_->setVisible(false);

    detail_splitter->setHandleWidth(1);
    detail_splitter->setStyleSheet(splitter_css);
    detail_splitter->addWidget(detail_panel_);
    detail_splitter->addWidget(order_blotter_);
    detail_splitter->setStretchFactor(0, 3);
    detail_splitter->setStretchFactor(1, 1);
    detail_splitter->setSizes({700, 160});

    leaderboard_ = new PolymarketLeaderboard(splitter);
    leaderboard_->setMinimumWidth(260);
    leaderboard_->setMaximumWidth(320);
    leaderboard_->setVisible(false);
    // Double-click a trader -> their public Polymarket profile (trader_clicked had no
    // receiver). Only well-formed wallet addresses are turned into a URL.
    connect(leaderboard_, &PolymarketLeaderboard::trader_clicked, this, [](const QString& address) {
        static const QRegularExpression kWalletRe(QStringLiteral("^0x[0-9a-fA-F]{40}$"));
        if (kWalletRe.match(address).hasMatch())
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://polymarket.com/profile/") + address));
    });

    splitter->addWidget(browse_panel_);
    splitter->addWidget(detail_splitter);
    splitter->addWidget(leaderboard_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({380, 800, 0});

    // Blotter signals — dispatch through the active adapter, which is
    // cast to the Kalshi-specific type for amend/batch-cancel operations.
    connect(order_blotter_, &PolymarketOrderBlotter::refresh_order, this,
            &PolymarketScreen::on_order_refresh_requested);
    connect(order_blotter_, &PolymarketOrderBlotter::amend_order, this, &PolymarketScreen::on_order_amend_requested);
    connect(order_blotter_, &PolymarketOrderBlotter::cancel_order, this, &PolymarketScreen::on_order_cancel_requested);
    connect(order_blotter_, &PolymarketOrderBlotter::cancel_all, this,
            &PolymarketScreen::on_orders_cancel_all_requested);
    connect(order_blotter_, &PolymarketOrderBlotter::history_requested, this,
            &PolymarketScreen::on_account_history_requested);
    connect(order_blotter_, &PolymarketOrderBlotter::refresh_requested, this, &PolymarketScreen::refresh_account_rows);
    connect(order_blotter_, &PolymarketOrderBlotter::market_requested, this, [this](const QString& market_id) {
        opening_market_id_ = market_id;
        pred::MarketKey key;
        key.market_id = market_id;
        if (auto* a = active_adapter())
            a->fetch_market(key); // -> market_detail_ready
    });

    status_bar_ = new PolymarketStatusBar;
    root->addWidget(status_bar_);

    // Command bar signals
    connect(command_bar_, &PolymarketCommandBar::view_changed, this, &PolymarketScreen::on_view_changed);
    connect(command_bar_, &PolymarketCommandBar::category_changed, this, &PolymarketScreen::on_category_changed);
    connect(command_bar_, &PolymarketCommandBar::search_submitted, this, &PolymarketScreen::on_search_submitted);
    connect(command_bar_, &PolymarketCommandBar::sort_changed, this, &PolymarketScreen::on_sort_changed);
    connect(command_bar_, &PolymarketCommandBar::refresh_clicked, this, &PolymarketScreen::on_refresh);
    connect(command_bar_, &PolymarketCommandBar::exchange_changed, this, &PolymarketScreen::on_exchange_changed);
    connect(command_bar_, &PolymarketCommandBar::account_clicked, this, &PolymarketScreen::open_account_dialog);
    connect(command_bar_, &PolymarketCommandBar::account_retry_clicked, this,
            &PolymarketScreen::retry_stored_credentials);

    // Browse panel: RETRY / REFRESH on its failure and no-results pages, CLEAR FILTERS.
    connect(browse_panel_, &PolymarketBrowsePanel::retry_requested, this, &PolymarketScreen::on_refresh);
    connect(browse_panel_, &PolymarketBrowsePanel::clear_filters_requested, this, [this]() {
        command_bar_->set_search_text(QString());
        on_category_changed(QStringLiteral("ALL")); // reloads
    });

    // Detail panel: RETRY on a failed tab re-requests the selected market's data;
    // the TRADE tab's CONNECT ACCOUNT / RETRY (unreadable stored credential).
    connect(detail_panel_, &PolymarketDetailPanel::reload_requested, this, [this]() {
        if (has_selection_)
            select_market(selected_market_);
    });
    connect(detail_panel_, &PolymarketDetailPanel::connect_account_requested, this,
            &PolymarketScreen::open_account_dialog);
    connect(detail_panel_, &PolymarketDetailPanel::retry_credentials_requested, this,
            &PolymarketScreen::retry_stored_credentials);

    // Browse panel signals
    connect(browse_panel_, &PolymarketBrowsePanel::market_selected, this, &PolymarketScreen::on_market_selected);
    connect(browse_panel_, &PolymarketBrowsePanel::event_selected, this, &PolymarketScreen::on_event_selected);

    // Detail panel signals
    connect(detail_panel_, &PolymarketDetailPanel::interval_changed, this, &PolymarketScreen::on_interval_changed);
    connect(detail_panel_, &PolymarketDetailPanel::outcome_changed, this, &PolymarketScreen::on_outcome_changed);
    connect(detail_panel_, &PolymarketDetailPanel::related_market_clicked, this,
            &PolymarketScreen::on_related_market_clicked);
    connect(detail_panel_, &PolymarketDetailPanel::check_order_requested, this, [this]() {
        if (auto* a = active_adapter())
            a->check_pending_order();
    });
    connect(detail_panel_, &PolymarketDetailPanel::dismiss_order_requested, this, [this]() {
        auto* a = active_adapter();
        if (!a || !a->pending_order())
            return;
        LOG_AUDIT("Orders", "Unanswered order dismissed by the user",
                  {{"venue", a->id()}, {"client_id", a->pending_order()->request.client_order_id}});
        a->dismiss_pending_order();
    });
    connect(detail_panel_, &PolymarketDetailPanel::place_order, this, [this](const pred::OrderRequest& req) {
        auto* a = active_adapter();
        if (a && a->id() != req.key.exchange_id) {
            // The confirmation dialog runs an event loop, in which the exchange was changed.
            pred::OrderResult refused;
            refused.error_message = tr("Not sent: the exchange was changed while the order was being confirmed.");
            detail_panel_->on_order_result(refused);
            return;
        }
        if (a) {
            // Who placed it (audit "source"), captured here on the GUI thread right after
            // the panel's confirmation — the adapter answers later (credentials, network):
            // the agent's while an agent confirmed it, else the ticket.
            pred::OrderRequest sourced = req;
            sourced.source = fincept::trading::capture_order_source(QStringLiteral("ticket"));
            a->place_order(sourced);
        }
    });
}

void PolymarketScreen::open_account_dialog() {
    {
        auto* dlg = new PredictionAccountDialog(this);
        auto& reg = pred::PredictionExchangeRegistry::instance();
        dlg->set_active_exchange(reg.active_id());
        connect(dlg, &PredictionAccountDialog::credentials_saved, this, [this](const QString& id) {
            auto& reg = pred::PredictionExchangeRegistry::instance();
            QString read_error;
            if (id == kPolymarketId()) {
                // reload_credentials() keeps the adapter's key on a read error (and reports it).
                if (auto* pm = dynamic_cast<pred::polymarket_ns::PolymarketAdapter*>(reg.adapter(kPolymarketId())))
                    pm->reload_credentials();
            } else if (id == QStringLiteral("kalshi")) {
                if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(reg.adapter(QStringLiteral("kalshi")))) {
                    auto creds = pred::PredictionCredentialStore::load_kalshi(&read_error);
                    if (!read_error.isEmpty()) {
                        // Stored but unreadable is not "no account": keep the key the adapter
                        // holds (clearing it here showed "no account" and disabled trading).
                        LOG_WARN("PredictionMarkets",
                                 logf("Stored Kalshi credentials could not be read after saving; the adapter keeps "
                                      "its current key",
                                      {{"exchange", id}}));
                    } else if (creds) {
                        ks->set_credentials(*creds);
                    } else {
                        ks->set_credentials({}); // CLEAR: the adapter kept the old key, so trading stayed enabled
                    }
                }
            }
            refresh_account_state();
            if (!read_error.isEmpty() && status_bar_)
                status_bar_->set_selected(tr("Could not read the stored credential — RETRY"));
            LOG_INFO("PredictionMarkets", "Credentials saved for " + id);
        });
        QPointer<PredictionAccountDialog> dlg_guard = dlg;
        connect(dlg, &PredictionAccountDialog::test_requested, this, [dlg_guard](const QString& id) {
            auto* adapter = pred::PredictionExchangeRegistry::instance().adapter(id);
            if (!adapter) {
                if (dlg_guard)
                    dlg_guard->set_test_result(id, false,
                                               PolymarketScreen::tr("No adapter registered for %1").arg(id));
                return;
            }
            if (id == kPolymarketId()) {
                if (auto* pm = dynamic_cast<pred::polymarket_ns::PolymarketAdapter*>(adapter))
                    pm->reload_credentials();
            } else if (id == QStringLiteral("kalshi")) {
                if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(adapter)) {
                    QString read_error;
                    auto creds = pred::PredictionCredentialStore::load_kalshi(&read_error);
                    if (!read_error.isEmpty()) {
                        // Nothing to test with: say why instead of testing the old key.
                        if (dlg_guard)
                            dlg_guard->set_test_result(id, false, read_error);
                        return;
                    }
                    if (creds)
                        ks->set_credentials(*creds);
                }
            }
            // Report the round-trip back into the dialog. Previously the Test
            // button fired fetch_balance() and the user saw nothing at all.
            // Both connections are scoped to the dialog and one-shot.
            if (dlg_guard) {
                auto ok_conn = std::make_shared<QMetaObject::Connection>();
                auto err_conn = std::make_shared<QMetaObject::Connection>();
                *ok_conn = QObject::connect(
                    adapter, &pred::PredictionExchangeAdapter::balance_ready, dlg_guard.data(),
                    [dlg_guard, id, ok_conn, err_conn](const pred::AccountBalance& b) {
                        QObject::disconnect(*ok_conn);
                        QObject::disconnect(*err_conn);
                        if (dlg_guard)
                            dlg_guard->set_test_result(id, true, pm_fmt::money(b.available, b.currency));
                    });
                *err_conn = QObject::connect(
                    adapter, &pred::PredictionExchangeAdapter::error_occurred, dlg_guard.data(),
                    [dlg_guard, id, ok_conn, err_conn](const QString& ctx, const QString& msg) {
                        if (!ctx.contains(QStringLiteral("balance"), Qt::CaseInsensitive))
                            return; // unrelated adapter error — keep waiting
                        QObject::disconnect(*ok_conn);
                        QObject::disconnect(*err_conn);
                        if (dlg_guard)
                            dlg_guard->set_test_result(id, false, msg);
                    });
            }
            adapter->fetch_balance();
        });
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        dlg->open();
    }
}

// ── Active-adapter wiring ───────────────────────────────────────────────────

pred::PredictionExchangeAdapter* PolymarketScreen::active_adapter() const {
    return pred::PredictionExchangeRegistry::instance().active();
}

bool PolymarketScreen::active_is_polymarket() const {
    return pred::PredictionExchangeRegistry::instance().active_id() == kPolymarketId();
}

void PolymarketScreen::connect_active_adapter() {
    disconnect_active_adapter();

    auto* a = active_adapter();
    if (!a) {
        LOG_WARN("PredictionMarkets",
                 logf("Prediction exchange not wired: no active exchange adapter is registered",
                      {{"active_id", pred::PredictionExchangeRegistry::instance().active_id()}}));
        return;
    }
    wired_adapter_id_ = a->id();

    // Read-side signals emit prediction::* types — both Polymarket and
    // Kalshi adapters conform, so sub-panels receive identical payloads
    // regardless of the underlying exchange.
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::markets_ready, this,
                                    &PolymarketScreen::on_markets_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::events_ready, this,
                                    &PolymarketScreen::on_events_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::search_results_ready, this,
                                    &PolymarketScreen::on_search_results_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::tags_ready, this,
                                    &PolymarketScreen::on_tags_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::order_book_ready, this,
                                    &PolymarketScreen::on_order_book_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::price_history_ready, this,
                                    &PolymarketScreen::on_price_history_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::recent_trades_ready, this,
                                    &PolymarketScreen::on_trades_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::leaderboard_ready, this,
                                    &PolymarketScreen::on_leaderboard_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::error_occurred, this,
                                    &PolymarketScreen::on_adapter_error);

    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::open_orders_ready, this,
                                    &PolymarketScreen::on_open_orders_ready);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::order_cancelled, this,
                                    [this, a](const QString& oid, bool ok, const QString& err) {
                                        // The exchange answered: the row leaves (cancelled) or is
                                        // restored (refused). Audit lines come from the adapter.
                                        if (order_blotter_)
                                            order_blotter_->set_cancel_done(oid, ok);
                                        if (!ok) {
                                            LOG_WARN("PredictionMarkets", "Cancel failed: " + err);
                                            // Tell the user — the row just stays in the blotter otherwise.
                                            if (status_bar_)
                                                status_bar_->set_selected(
                                                    tr("Cancel failed (%1): %2").arg(oid.left(10), err));
                                            return;
                                        }
                                        // Refresh the full list after cancel confirms. Cancel-all on
                                        // Polymarket fans out one cancel per order, each of which used
                                        // to trigger its own fetch_open_orders (a Python process each) —
                                        // coalesce them into one.
                                        const int seq = ++orders_refresh_seq_;
                                        QTimer::singleShot(400, this, [this, a, seq]() {
                                            if (seq == orders_refresh_seq_)
                                                a->fetch_open_orders();
                                        });
                                    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::balance_ready, this,
                                    [this](const pred::AccountBalance& b) {
                                        if (detail_panel_)
                                            detail_panel_->set_balance(b);
                                    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::positions_ready, this,
                                    [this](const QVector<pred::PredictionPosition>& p) {
                                        if (detail_panel_)
                                            detail_panel_->set_positions(p);
                                        if (order_blotter_)
                                            order_blotter_->set_positions(p);
                                    });
    // A market opened from the account's own rows, which the list on the left may not hold.
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::market_detail_ready, this,
                                    [this](const pred::PredictionMarket& m) {
                                        if (opening_market_id_.isEmpty() || m.key.market_id != opening_market_id_)
                                            return;
                                        on_market_selected(m);
                                    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::order_placed, this,
                                    [this, a](const pred::OrderResult& r) {
                                        if (detail_panel_)
                                            detail_panel_->on_order_result(r);
                                        // Also when nobody can say: what is there is the best evidence.
                                        if (r.outcome != pred::OrderOutcome::Rejected || r.looked_up) {
                                            a->fetch_balance();
                                            a->fetch_positions();
                                            a->fetch_open_orders();
                                        }
                                    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::pending_order_changed, this, [this, a]() {
        if (detail_panel_)
            detail_panel_->set_pending_order(a->pending_order());
    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::trading_fee_ready, this,
                                    [this](const QString& market_id, const pred::TradingFee& fee) {
                                        if (detail_panel_)
                                            detail_panel_->set_trading_fee(market_id, fee);
                                    });
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::ws_price_updated, this,
                                    &PolymarketScreen::on_ws_price_updated);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::ws_orderbook_updated, this,
                                    &PolymarketScreen::on_ws_orderbook_updated);
    adapter_connections_ << connect(a, &pred::PredictionExchangeAdapter::ws_connection_changed, this,
                                    &PolymarketScreen::on_ws_connection_changed);

    // Kalshi-specific extensions — surfaced via KalshiAdapter's own signals
    // (exchange status, WS trade/lifecycle, batch candles, market detail
    // from lifecycle refreshes). Cast + connect only when the active
    // adapter is Kalshi. Auto-disconnects on ~QObject / adapter destroy.
    if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::exchange_status_ready, this,
                                        &PolymarketScreen::on_kalshi_exchange_status);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::exchange_schedule_ready, this,
                                        &PolymarketScreen::on_kalshi_exchange_schedule);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::ws_trade_received, this,
                                        &PolymarketScreen::on_kalshi_ws_trade);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::ws_market_lifecycle_changed, this,
                                        &PolymarketScreen::on_kalshi_market_lifecycle);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::batch_candles_ready, this,
                                        &PolymarketScreen::on_kalshi_batch_candles);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::historical_markets_ready, this,
                                        [this](const QVector<pred::PredictionMarket>& markets,
                                               const QString& /*cursor*/) { on_markets_ready(markets); });
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::market_detail_ready, this,
                                        &PolymarketScreen::on_kalshi_market_detail);
        // The event is loaded for its fee anyway; its questions feed the ANALYSIS tab.
        adapter_connections_ << connect(
            ks, &pred::PredictionExchangeAdapter::event_detail_ready, this, [this](const pred::PredictionEvent& event) {
                if (!detail_panel_ || !has_selection_ || event.key.event_id != selected_market_.key.event_id)
                    return;
                const QVariant one = event.extras.value(QStringLiteral("mutually_exclusive"));
                detail_panel_->set_event_exclusivity(!one.isValid() ? pred::Exclusivity::Unknown
                                                     : one.toBool() ? pred::Exclusivity::OnlyOne
                                                                    : pred::Exclusivity::Several);
                detail_panel_->set_event_markets(event.title, event.markets);
            });
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::series_detail_ready, this,
                                        &PolymarketScreen::on_kalshi_series_detail);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::single_order_ready, this,
                                        &PolymarketScreen::on_kalshi_single_order);
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::order_amended, this,
                                        [this, ks](const QString& oid, bool ok, const QString& err) {
                                            if (!ok) {
                                                LOG_WARN("PredictionMarkets", "Amend failed: " + err);
                                                if (status_bar_)
                                                    status_bar_->set_selected(
                                                        tr("Amend failed (%1): %2").arg(oid.left(10), err));
                                            }
                                            ks->fetch_order(oid); // what the order is now, either way
                                        });
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::orders_batch_cancelled, this,
                                        [this, ks](const QStringList&, bool ok, const QString& err) {
                                            if (!ok) {
                                                LOG_WARN("PredictionMarkets", "Batch cancel failed: " + err);
                                                if (status_bar_)
                                                    status_bar_->set_selected(tr("Cancel-all failed: %1").arg(err));
                                            }
                                            ks->fetch_open_orders();
                                        });
        adapter_connections_ << connect(ks, &pred::kalshi_ns::KalshiAdapter::account_history_ready, this,
                                        [this](const QString& kind, const QVariantList& rows,
                                               const QString& request_cursor, const QString& next_cursor) {
                                            if (order_blotter_)
                                                order_blotter_->set_history_page(kind, rows, request_cursor,
                                                                                 next_cursor);
                                        });
        // Kick off the exchange status + schedule fetch; results land in the
        // status bar. These are cheap endpoints with long TTL on Kalshi's
        // side, so one call per adapter swap is fine.
        ks->fetch_exchange_status();
        ks->fetch_exchange_schedule();
    }

    // Install the per-exchange presentation profile across every sub-panel
    // that has per-exchange visual identity. This fans out accent color,
    // price formatters, view pill set, stat visibility, and status-badge
    // wording in a single call so the whole surface stays internally
    // consistent. Done before `list_tags()` so the command bar's category
    // row is built in the right mode before tags arrive.
    install_presentation(polymarket::ExchangePresentation::for_adapter(a));
    if (detail_panel_)
        detail_panel_->set_pending_order(a->pending_order());
    if (const auto& order = a->pending_order(); order && order->from_last_run)
        a->check_pending_order();

    // Leaderboard panel is currently Polymarket-only (Kalshi has no public
    // leaderboard endpoint). Show it only when the adapter advertises it.
    const auto caps = a->capabilities();
    leaderboard_->setVisible(caps.has_leaderboard);
    if (caps.has_leaderboard) {
        // Nothing ever requested the leaderboard, so the panel stayed empty (see
        // on_leaderboard_ready). The service caches it for 5 minutes.
        leaderboard_->set_loading(true);
        a->fetch_leaderboard(50);
    }

    // Tags are populated per-adapter so the category row reflects the
    // active exchange's taxonomy.
    a->list_tags();

    // WS status resets on adapter swap — the new adapter's connection
    // state takes over.
    on_ws_connection_changed(a->is_ws_connected());
}

void PolymarketScreen::disconnect_active_adapter() {
    for (const auto& c : adapter_connections_)
        QObject::disconnect(c);
    adapter_connections_.clear();
    wired_adapter_id_.clear();
}

void PolymarketScreen::install_presentation(const polymarket::ExchangePresentation& p) {
    // Fan-out order matters slightly: command bar first so view pills are
    // rebuilt before we reset active_view_; detail panel next so status
    // badge re-renders with the new profile before any data callback lands.
    if (command_bar_)
        command_bar_->set_presentation(p);
    if (detail_panel_)
        detail_panel_->set_presentation(p);
    if (browse_panel_)
        browse_panel_->set_presentation(p);
    if (status_bar_) {
        status_bar_->set_brand(p.display_name, p.accent);
        // Exchange status is only meaningful for exchanges that expose a
        // status endpoint. Clear it on every swap so stale text from a
        // previous exchange doesn't leak.
        status_bar_->set_exchange_status({});
        status_bar_->set_next_session({});
    }

    // Order blotter + trade ticket: both gated on having credentials.
    {
        auto* a = active_adapter();
        const bool has_creds = a && a->has_credentials();
        if (detail_panel_)
            detail_panel_->set_trading_enabled(has_creds);
        if (detail_panel_ && a) {
            // GTC is the baseline; FOK / FAK only where the adapter can actually place them.
            const auto caps = a->capabilities();
            QStringList types{QStringLiteral("GTC")};
            if (caps.supports_fok)
                types << QStringLiteral("FOK");
            if (caps.supports_fak)
                types << QStringLiteral("FAK");
            detail_panel_->set_order_types(types);
            // Fallback tick / min size for the ticket until the selected market's book
            // has arrived with its own (or if that fetch fails) — an off-tick price is
            // then rejected before the confirm dialog instead of being rounded after it.
            detail_panel_->set_exchange_constraints(caps.default_tick_size, caps.min_order_size);
        }
        if (has_creds && a) {
            a->fetch_balance();
            a->fetch_positions();
        }
    }

    if (order_blotter_) {
        auto* a = active_adapter();
        const bool has_creds = a && a->has_credentials();
        order_blotter_->setVisible(has_creds);
        if (a) {
            const auto caps = a->capabilities();
            order_blotter_->set_capabilities(caps.supports_decrease_order, // amend ≈ Kalshi-only
                                             caps.supports_batch_orders);
            // ACCOUNT HISTORY (settlements / archived fills / archived orders) is Kalshi-only.
            order_blotter_->set_history_supported(dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a) != nullptr);
            order_blotter_->set_presentation(p);
            if (has_creds) {
                a->fetch_open_orders();
                order_blotter_->reset_history(); // the lists belonged to the previous exchange
            } else {
                order_blotter_->clear();
            }
        }
    }

    // The detail panel's embedded sub-widgets (chart, trades) are built
    // inside the panel and reachable via its own plumbing — set_presentation
    // on the panel is enough. But the panel doesn't expose them, so we
    // reach through here to keep the chart + feed consistent. This is the
    // only cross-widget reach in the refactor; everything else is panel-local.
    // Anchored off named children so we don't bake in a friend relationship.
    if (detail_panel_) {
        if (auto* chart = detail_panel_->findChild<PolymarketPriceChart*>())
            chart->set_presentation(p);
        if (auto* feed = detail_panel_->findChild<PolymarketActivityFeed*>())
            feed->set_presentation(p);
    }

    // If the active view from the previous exchange doesn't exist in the
    // new profile's view list, fall back to its default. Keeps the pill
    // row in a valid state after Polymarket→Kalshi (SPORTS/TRENDING drop).
    if (!p.view_names.contains(active_view_)) {
        active_view_ = p.default_view.isEmpty() ? QStringLiteral("MARKETS") : p.default_view;
        if (command_bar_)
            command_bar_->set_active_view(active_view_);
    }
}

void PolymarketScreen::refresh_presentation_colors() {
    // Only the visual setters — install_presentation() also refetches balances
    // and orders, which a theme change must not trigger.
    const auto p = wired_adapter_id_.isEmpty() ? polymarket::ExchangePresentation::for_polymarket()
                                               : polymarket::ExchangePresentation::for_id(wired_adapter_id_);
    if (command_bar_)
        command_bar_->set_presentation(p);
    if (detail_panel_) {
        detail_panel_->set_presentation(p);
        if (auto* chart = detail_panel_->findChild<PolymarketPriceChart*>())
            chart->set_presentation(p);
        if (auto* feed = detail_panel_->findChild<PolymarketActivityFeed*>())
            feed->set_presentation(p);
    }
    if (browse_panel_)
        browse_panel_->set_presentation(p);
    if (order_blotter_)
        order_blotter_->set_presentation(p);
    if (status_bar_)
        status_bar_->set_brand(p.display_name, p.accent);
}

void PolymarketScreen::refresh_account_rows() {
    auto* a = active_adapter();
    if (!a || !a->has_credentials())
        return;
    a->fetch_positions();
    a->fetch_open_orders();
}

void PolymarketScreen::refresh_trading_state() {
    auto* a = active_adapter();
    const bool has_creds = a && a->has_credentials();
    if (detail_panel_)
        detail_panel_->set_trading_enabled(has_creds);
    if (order_blotter_) {
        order_blotter_->setVisible(has_creds);
        if (!has_creds)
            order_blotter_->clear();
        else
            order_blotter_->reset_history(); // possibly another account now
    }
    if (has_creds && a) {
        a->fetch_balance();
        a->fetch_positions();
        a->fetch_open_orders();
    }
}

void PolymarketScreen::refresh_account_state() {
    QString pm_err;
    QString ks_err;
    const bool has_pm = pred::PredictionCredentialStore::load_polymarket(&pm_err).has_value();
    const bool has_ks = pred::PredictionCredentialStore::load_kalshi(&ks_err).has_value();
    pm_read_error_ = pm_err;
    ks_read_error_ = ks_err;

    QString label;
    if (has_pm && has_ks)
        label = tr("Polymarket + Kalshi");
    else if (has_pm)
        label = tr("Polymarket");
    else if (has_ks)
        label = tr("Kalshi");
    command_bar_->set_account_status(has_pm || has_ks, label);

    // The active exchange's stored account unreadable: the chip and its TRADE tab say
    // so with RETRY. With no readable account at all, any unreadable one does too.
    const QString active = pred::PredictionExchangeRegistry::instance().active_id();
    const QString active_err = active == kPolymarketId()             ? pm_err
                               : active == QStringLiteral("kalshi") ? ks_err
                                                                     : QString();
    QString chip_err = active_err;
    if (chip_err.isEmpty() && !has_pm && !has_ks)
        chip_err = !pm_err.isEmpty() ? pm_err : ks_err;
    command_bar_->set_account_unreadable(chip_err);
    if (detail_panel_)
        detail_panel_->set_account_read_error(active_err);
}

void PolymarketScreen::retry_stored_credentials() {
    auto& reg = pred::PredictionExchangeRegistry::instance();
    // Polymarket: reload_credentials() installs a readable set and keeps the
    // adapter's own on a read error (reporting it as a "credentials" error).
    if (auto* pm = dynamic_cast<pred::polymarket_ns::PolymarketAdapter*>(reg.adapter(kPolymarketId())))
        pm->reload_credentials();
    // Kalshi: install a readable set; an unreadable or absent one leaves the adapter
    // as it is (a retry is never a "clear").
    if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(reg.adapter(QStringLiteral("kalshi")))) {
        QString read_error;
        if (auto creds = pred::PredictionCredentialStore::load_kalshi(&read_error); creds && read_error.isEmpty())
            ks->set_credentials(*creds);
    }
    refresh_account_state();
    refresh_trading_state();
    if (status_bar_)
        status_bar_->set_selected(pm_read_error_.isEmpty() && ks_read_error_.isEmpty()
                                      ? tr("Stored accounts read again")
                                      : tr("Could not read the stored credential — RETRY"));
}

void PolymarketScreen::connect_polymarket_extras() {
    auto& svc = pmx::PolymarketService::instance();
    polymarket_extras_connections_ << connect(&svc, &pmx::PolymarketService::price_summary_ready, this,
                                              &PolymarketScreen::on_price_summary_received);
    polymarket_extras_connections_ << connect(&svc, &pmx::PolymarketService::top_holders_ready, this,
                                              &PolymarketScreen::on_top_holders_received);
    polymarket_extras_connections_ << connect(&svc, &pmx::PolymarketService::comments_ready, this,
                                              &PolymarketScreen::on_comments_received);
    // Whether only one of an event's questions can come true stands in the book of each of them. Without the mark
    // it is not known: some events that exclude each other were set up without it.
    polymarket_extras_connections_ << connect(
        &svc, &pmx::PolymarketService::order_book_ready, this, [this](const pmx::OrderBook& book) {
            if (detail_panel_ && active_is_polymarket() && is_primary_asset(book.asset_id))
                detail_panel_->set_event_exclusivity(book.neg_risk ? pred::Exclusivity::OnlyOne
                                                                   : pred::Exclusivity::Unknown);
        });
    polymarket_extras_connections_ << connect(&svc, &pmx::PolymarketService::related_markets_ready, this,
                                              &PolymarketScreen::on_related_markets_received);
    // OPEN INT on the overview: select_market() requests it, but nothing listened,
    // so the stat always read "—". Match the reply to the market still selected.
    polymarket_extras_connections_ << connect(
        &svc, &pmx::PolymarketService::open_interest_ready, this, [this](const QVector<pmx::OpenInterest>& rows) {
            if (!active_is_polymarket() || !detail_panel_ || !has_selection_)
                return;
            for (const auto& oi : rows) {
                if (oi.condition_id.compare(selected_market_.key.market_id, Qt::CaseInsensitive) == 0) {
                    detail_panel_->set_open_interest(oi.open_interest);
                    return;
                }
            }
        });
}

// ── Command Bar Slots ───────────────────────────────────────────────────────

void PolymarketScreen::on_view_changed(const QString& view) {
    active_view_ = view;
    if (command_bar_) {
        command_bar_->set_active_view(view);
        // Picking a view leaves search mode — clear the query so a later refresh
        // doesn't re-run the stale search over the view the user just chose.
        command_bar_->set_search_text(QString());
    }
    if (status_bar_)
        status_bar_->set_view(view);
    load_current_view();
    LOG_DEBUG("PredictionMarkets", "View: " + view);
}

void PolymarketScreen::on_category_changed(const QString& category) {
    active_category_ = category;
    if (command_bar_) {
        command_bar_->set_active_category(category);
        command_bar_->set_search_text(QString()); // see on_view_changed
    }
    ScreenStateManager::instance().notify_changed(this);
    // restore_state() runs before the first show: the first show loads the view
    // (only a visible screen fetches).
    if (!first_show_)
        load_current_view();
}

void PolymarketScreen::on_search_submitted(const QString& query) {
    if (query.isEmpty()) {
        load_current_view();
        return;
    }
    auto* a = active_adapter();
    if (!a)
        return;
    begin_list_load(tr("\"%1\"").arg(query));
    a->search(query, 50);
}

void PolymarketScreen::begin_list_load(const QString& filter_context) {
    refresh_reload_pending_ = false;
    command_bar_->set_loading(true);
    browse_panel_->set_filter_context(filter_context);
    browse_panel_->set_loading(true);
    // Nothing selected yet: the detail side shows a skeleton until the list arrives
    // and its first market is selected (auto_select_default).
    if (!has_selection_)
        detail_panel_->show_no_market(/*loading=*/true);
    ++request_generation_;
    list_watchdog_->start();
}

void PolymarketScreen::on_sort_changed(const QString& sort_by) {
    active_sort_ = sort_by;
    if (!first_show_) {
        if (command_bar_)
            command_bar_->set_search_text(QString()); // see on_view_changed
        load_current_view();
    }
}

void PolymarketScreen::on_refresh() {
    // Honour an active search. The 60 s auto-refresh and the ↻ button both called
    // load_current_view() unconditionally, which replaced the user's search results
    // with the default list while the query was still sitting in the search box.
    const QString query = command_bar_ ? command_bar_->search_text().trimmed() : QString();
    if (!query.isEmpty())
        on_search_submitted(query);
    else
        load_current_view();
    // Set after the call (both loaders clear it): the reply re-renders the same
    // list, so the browse panel keeps the user's page / scroll / highlighted card.
    refresh_reload_pending_ = true;
    refresh_account_rows(); // what the positions are worth moves with the prices
    // Cached 5 min in the service, so this is cheap on most ticks.
    if (auto* a = active_adapter()) {
        if (a->capabilities().has_leaderboard)
            a->fetch_leaderboard(50);
        // The selected market's figures too, with a live feed as well: Polymarket's
        // streams the book and the last price, Kalshi's the prices and trades, and
        // neither the chart or the rest. Each reply is matched to the still-selected
        // market by its handler.
        if (has_selection_) {
            if (!selected_market_.outcomes.isEmpty())
                a->fetch_order_book(selected_market_.outcomes.first().asset_id);
            a->fetch_recent_trades(selected_market_.key, 100);
            fetch_chart_history(/*show_loading=*/false); // quiet: the curve stays until the new one lands
            if (dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
                if (!selected_market_.key.market_id.isEmpty())
                    a->fetch_market(selected_market_.key); // → on_kalshi_market_detail
            } else if (active_is_polymarket() && !selected_market_.outcomes.isEmpty()) {
                pmx::PolymarketService::instance().fetch_price_summary(selected_market_.outcomes.first().asset_id);
            }
        }
    }
}

void PolymarketScreen::on_exchange_changed(const QString& exchange_id) {
    auto& reg = pred::PredictionExchangeRegistry::instance();
    if (reg.active_id() == exchange_id)
        return;

    // Drop the current market subscription before swapping adapters — the
    // old adapter is the one that owns that WS channel.
    unsubscribe_current();
    has_selection_ = false;
    selected_market_ = {};

    // Clear search state and per-adapter caches so the new exchange starts clean.
    command_bar_->set_search_text(QString());
    batch_candles_cache_.clear();

    reg.set_active(exchange_id);
    LOG_DEBUG("PredictionMarkets", "Active exchange -> " + exchange_id);

    // Clear the rendered surface so stale markets from the previous
    // exchange don't sit under the new one.
    browse_panel_->clear();
    detail_panel_->clear();
    if (status_bar_) {
        auto* a = reg.adapter(exchange_id);
        status_bar_->set_selected(tr("Showing %1 data").arg(a ? a->display_name() : exchange_id));
    }

    connect_active_adapter();
    refresh_account_state(); // the TRADE tab names what the new exchange needs (or why it is unreadable)
    load_current_view();
}

// ── Browse Panel Slots ──────────────────────────────────────────────────────

void PolymarketScreen::on_market_selected(const pred::PredictionMarket& market) {
    select_market(market);
    ScreenStateManager::instance().notify_changed(this); // reopen on this market next time
}

void PolymarketScreen::on_event_selected(const pred::PredictionEvent& event) {
    if (event.markets.isEmpty())
        return;
    // The question its card shows first.
    const auto look = polymarket::ExchangePresentation::for_id(event.key.exchange_id);
    const auto chance = [&look](const pred::PredictionMarket& m) { return look.display_probability(m, 0); };
    select_market(event.markets[pred::likeliest_markets(event, chance).first()]);
    ScreenStateManager::instance().notify_changed(this);
}

// ── Detail Panel Slots ──────────────────────────────────────────────────────

void PolymarketScreen::on_interval_changed(const QString& interval) {
    chart_interval_ = interval;
    fetch_chart_history();
}

void PolymarketScreen::on_outcome_changed(int index) {
    if (index < 0)
        return;
    chart_outcome_idx_ = index;
    fetch_chart_history();
}

void PolymarketScreen::fetch_chart_history(bool show_loading) {
    // The interval handler always fetched outcome 0 and the outcome handler always
    // used "1d", so changing one silently reset the other (and selecting a market
    // fetched "1d" while the toolbar could still read 1W). One helper now.
    if (!has_selection_ || selected_market_.outcomes.isEmpty())
        return;
    auto* a = active_adapter();
    if (!a)
        return;
    if (wired_adapter_id_ == QStringLiteral("fincept")) {
        // The Fincept preview has no price history (every request answers "demo
        // preview"): say so instead of showing a failure with RETRY.
        detail_panel_->set_load_unavailable(PolymarketDetailPanel::Load::Chart,
                                            tr("Price history is not part of the Fincept markets preview."));
        return;
    }
    if (show_loading)
        detail_panel_->set_loading(PolymarketDetailPanel::Load::Chart);
    const int idx = qBound(0, chart_outcome_idx_, static_cast<int>(selected_market_.outcomes.size()) - 1);

    int fidelity = 5;
    if (chart_interval_ == "1h" || chart_interval_ == "6h")
        fidelity = 1;
    else if (chart_interval_ == "1w")
        fidelity = 30;
    else if (chart_interval_ == "1m" || chart_interval_ == "max")
        fidelity = 60;

    a->fetch_price_history(selected_market_.outcomes[idx].asset_id, chart_interval_, fidelity);
}

void PolymarketScreen::on_related_market_clicked(const pred::PredictionMarket& market) {
    select_market(market);
}

// ── Data Loading ────────────────────────────────────────────────────────────

void PolymarketScreen::load_current_view() {
    auto* a = active_adapter();
    if (!a) {
        LOG_WARN("PredictionMarkets",
                 logf("Market list not loaded: no active exchange adapter", {{"view", active_view_}}));
        browse_panel_->set_error(tr("No prediction exchange is available in this build."));
        settle_detail_without_list(QString());
        return;
    }

    const QString category = (active_category_ == "ALL") ? QString() : active_category_;
    // TRENDING ignores the category filter; every other view applies it.
    begin_list_load(active_view_ == QStringLiteral("TRENDING") ? QString() : category);

    if (active_view_ == "TRENDING") {
        // 24 h volume, so TRENDING differs from MARKETS (lifetime volume).
        a->list_markets(QString(), QStringLiteral("volume24hr"), 100, 0);
    } else if (active_view_ == "MARKETS") {
        a->list_markets(category, active_sort_, 100, 0);
    } else if (active_view_ == "EVENTS") {
        a->list_events(category, active_sort_, 100, 0);
    } else if (active_view_ == "SPORTS") {
        a->list_markets(QStringLiteral("sports"), active_sort_, 100, 0);
    } else if (active_view_ == "RESOLVED" || active_view_ == "SETTLED") {
        // The adapter interface has no closed-markets filter, so this view used to show the
        // OPEN events sorted by end date — not resolved ones at all. Go to the exchanges'
        // own status filters: Kalshi /events?status=settled, Polymarket /events?closed=true
        // (the adapter is wired to PolymarketService's events_ready either way). Closed
        // events are ordered by volume — Gamma's endDate order puts far-future placeholder
        // dates first.
        if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
            ks->list_events_by_status(QStringLiteral("settled"), category, 100);
        } else if (active_is_polymarket()) {
            pmx::PolymarketService::instance().fetch_events(active_sort_, 100, 0, /*closed=*/true);
        } else {
            a->list_events(category, QStringLiteral("endDate"), 100, 0);
        }
    } else if (active_view_ == "HISTORY") {
        // Kalshi-only: archived markets served by /historical/markets. No
        // Polymarket equivalent, so the pill is hidden for Polymarket via
        // the ExchangePresentation view_names list.
        if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
            ks->fetch_historical_markets(category, 100, QString());
        } else {
            a->list_markets(category, active_sort_, 100, 0);
        }
    } else {
        a->list_markets(category, active_sort_, 100, 0);
    }
}

void PolymarketScreen::select_market(const pred::PredictionMarket& market) {
    opening_market_id_.clear(); // one asked for before must not replace this choice when it arrives
    unsubscribe_current();
    selected_market_ = market;
    has_selection_ = true;

    detail_panel_->set_market(market);
    if (status_bar_)
        status_bar_->set_selected(market.question);

    auto* a = active_adapter();
    if (!a)
        return;

    // Every tab of the detail panel shows a loading state in its own shape for what
    // is requested below, and its "nothing for this market" state for what is not.
    using Load = PolymarketDetailPanel::Load;
    if (!market.outcomes.isEmpty()) {
        detail_panel_->set_loading(Load::Book);
        a->fetch_order_book(market.outcomes.first().asset_id);
        // set_market() above reset the chart's outcome combo to the first outcome; the
        // interval combo keeps the user's choice.
        chart_outcome_idx_ = 0;
        fetch_chart_history();
    } else {
        detail_panel_->set_order_book({});
        detail_panel_->set_price_history({});
    }
    detail_panel_->set_loading(Load::Trades);
    a->fetch_recent_trades(market.key, 100);

    a->fetch_trading_fee(market);
    // Refresh positions for the newly-selected market (only if credentialed).
    if (a->has_credentials())
        a->fetch_positions();

    // Kalshi: fetch series detail for fee-info tooltip. Cached in the
    // adapter so repeat selections of markets in the same series don't
    // refetch. Triggers on_kalshi_series_detail.
    if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
        const QString series = market.extras.value(QStringLiteral("series_ticker")).toString();
        if (!series.isEmpty())
            ks->fetch_series_detail(series);
        else if (detail_panel_)
            detail_panel_->set_series_tooltip({});
    }

    if (active_is_polymarket()) {
        // Polymarket-only enrichments. Kalshi exposes none of these today.
        auto& svc = pmx::PolymarketService::instance();
        if (!market.outcomes.isEmpty())
            svc.fetch_price_summary(market.outcomes.first().asset_id);
        const QString condition_id = market.key.market_id; // Polymarket: condition_id
        if (!condition_id.isEmpty()) {
            detail_panel_->set_loading(Load::Holders);
            svc.fetch_top_holders(condition_id, 20);
            svc.fetch_open_interest({condition_id});
        } else {
            detail_panel_->set_top_holders({});
        }
        bool ok = false;
        const int event_id = market.key.event_id.toInt(&ok);
        if (ok && event_id > 0) {
            detail_panel_->set_loading(Load::Comments);
            detail_panel_->set_loading(Load::Related);
            svc.fetch_comments(event_id, 50);
            svc.fetch_related_markets(event_id);
        } else {
            detail_panel_->set_comments({});
            detail_panel_->set_related_markets({});
            detail_panel_->event_unavailable();
        }
    }

    subscribe_to_market(market);
}

void PolymarketScreen::subscribe_to_market(const pred::PredictionMarket& market) {
    subscribed_asset_ids_.clear();
    subscribed_asset_ids_.reserve(market.outcomes.size());
    for (const auto& o : market.outcomes) {
        if (!o.asset_id.isEmpty())
            subscribed_asset_ids_.push_back(o.asset_id);
    }
    if (subscribed_asset_ids_.isEmpty())
        return;
    if (auto* a = active_adapter())
        a->subscribe_market(subscribed_asset_ids_);
}

void PolymarketScreen::unsubscribe_current() {
    if (subscribed_asset_ids_.isEmpty())
        return;
    if (auto* a = active_adapter())
        a->unsubscribe_market(subscribed_asset_ids_);
    subscribed_asset_ids_.clear();
}

// ── Adapter response handlers ───────────────────────────────────────────────

void PolymarketScreen::on_markets_ready(const QVector<pred::PredictionMarket>& markets) {
    const bool keep_position = std::exchange(refresh_reload_pending_, false);
    list_watchdog_->stop();
    command_bar_->set_loading(false);
    browse_panel_->set_loading(false);
    browse_panel_->set_markets(markets, keep_position);
    command_bar_->set_market_count(markets.size());
    status_bar_->set_count(markets.size(), tr("markets"));
    auto_select_default();

    // No Kalshi /markets/candlesticks batch here any more: it fired for up to 50
    // tickers on every list load, but the browse cards have no sparkline to draw
    // and nothing else read the result (only the cache-skip check did) — a
    // rate-limited request per page load for nothing. Re-add it together with a
    // browse-panel sparkline consumer.
}

void PolymarketScreen::on_events_ready(const QVector<pred::PredictionEvent>& events) {
    const bool keep_position = std::exchange(refresh_reload_pending_, false);
    list_watchdog_->stop();
    command_bar_->set_loading(false);
    browse_panel_->set_loading(false);
    browse_panel_->set_events(events, keep_position);
    command_bar_->set_market_count(events.size());
    status_bar_->set_count(events.size(), tr("events"));
    auto_select_default();
}

void PolymarketScreen::on_search_results_ready(const QVector<pred::PredictionMarket>& markets,
                                               const QVector<pred::PredictionEvent>& events) {
    const bool keep_position = std::exchange(refresh_reload_pending_, false);
    list_watchdog_->stop();
    command_bar_->set_loading(false);
    browse_panel_->set_loading(false);
    if (!markets.isEmpty()) {
        browse_panel_->set_markets(markets, keep_position);
        command_bar_->set_market_count(markets.size());
        status_bar_->set_count(markets.size(), tr("markets"));
    } else if (!events.isEmpty()) {
        browse_panel_->set_events(events, keep_position);
        command_bar_->set_market_count(events.size());
        status_bar_->set_count(events.size(), tr("events"));
    } else {
        // Clear the list: leaving the previous rows up next to "0 results" made
        // them look like the search hits.
        browse_panel_->set_markets({});
        command_bar_->set_market_count(0);
        status_bar_->set_count(0, tr("results"));
    }
    auto_select_default();
}

void PolymarketScreen::auto_select_default() {
    if (has_selection_ || !browse_panel_ || !detail_panel_)
        return;
    if (!isVisible()) {
        // Only the visible screen loads: the first market is selected on the next show.
        auto_select_pending_ = true;
        return;
    }
    auto_select_pending_ = false;
    const QString active_id = pred::PredictionExchangeRegistry::instance().active_id();
    const QString preferred =
        (restored_market_exchange_.isEmpty() || restored_market_exchange_ == active_id) ? restored_market_id_
                                                                                        : QString();
    pred::PredictionMarket market;
    if (!browse_panel_->pick_default(preferred, &market)) {
        settle_detail_without_list(browse_panel_->item_count() > 0
                                       ? QString()
                                       : tr("This list is empty — pick another view or category above."));
        return;
    }
    // The saved market is preferred once; later lists start from their first card.
    restored_market_id_.clear();
    restored_market_exchange_.clear();
    select_market(market);
}

void PolymarketScreen::settle_detail_without_list(const QString& reason) {
    if (!has_selection_ && detail_panel_)
        detail_panel_->show_no_market(/*loading=*/false, reason);
}

void PolymarketScreen::on_tags_ready(const QStringList& tags) {
    command_bar_->set_categories(tags);
}

// The order book panel always shows the selected market's PRIMARY outcome (the one
// select_market() fetches). Replies are matched on asset id so a slow response for
// the previously-selected market — or the other outcome's book (Kalshi emits both
// the yes and no book per REST call; Polymarket streams one per token) — can't
// overwrite it, nor poison the ticket's tick/min-size limits taken from the book.
// An empty asset id (adapters that don't tag it) is accepted as before.
bool PolymarketScreen::is_primary_asset(const QString& asset_id) const {
    if (!has_selection_)
        return false;
    if (asset_id.isEmpty() || selected_market_.outcomes.isEmpty())
        return true;
    return selected_market_.outcomes.first().asset_id == asset_id;
}

void PolymarketScreen::on_order_book_ready(const pred::PredictionOrderBook& book) {
    if (detail_panel_ && is_primary_asset(book.asset_id))
        detail_panel_->set_order_book(book);
}

void PolymarketScreen::on_price_history_ready(const pred::PriceHistory& history) {
    if (!detail_panel_ || !has_selection_)
        return;
    // Drop a reply for a market/outcome that is no longer selected (history requests
    // are issued per outcome, and a slow one used to repaint the chart under the
    // newly-selected market).
    if (!history.asset_id.isEmpty()) {
        bool belongs = false;
        for (const auto& o : selected_market_.outcomes) {
            if (o.asset_id == history.asset_id) {
                belongs = true;
                break;
            }
        }
        if (!belongs)
            return;
    }
    detail_panel_->set_price_history(history);
}

void PolymarketScreen::on_trades_ready(const QVector<pred::PredictionTrade>& trades) {
    if (!detail_panel_ || !has_selection_)
        return;
    // Polymarket tags trades with the condition id, Kalshi with "<ticker>:yes"; ignore a
    // reply that belongs to a previously-selected market.
    if (!trades.isEmpty()) {
        const QString& aid = trades.first().asset_id;
        const QString& mid = selected_market_.key.market_id;
        if (!aid.isEmpty() && !mid.isEmpty() && aid != mid && !aid.startsWith(mid + QLatin1Char(':')))
            return;
    }
    detail_panel_->set_trades(trades);
}

void PolymarketScreen::on_leaderboard_ready(const QVariantList& entries) {
    // The adapter forwards PolymarketService's leaderboard as a QVariantList of maps
    // (rank / address / display_name / profile_image / pnl / volume / num_trades).
    // This handler used to be a no-op and nothing requested the data, so the panel
    // sat on "Leaderboard data not available" forever.
    if (!leaderboard_)
        return;
    QVector<pmx::LeaderboardEntry> rows;
    rows.reserve(entries.size());
    for (const QVariant& v : entries) {
        const QVariantMap m = v.toMap();
        pmx::LeaderboardEntry e;
        e.rank = m.value(QStringLiteral("rank")).toInt();
        e.address = m.value(QStringLiteral("address")).toString();
        e.display_name = m.value(QStringLiteral("display_name")).toString();
        e.profile_image = m.value(QStringLiteral("profile_image")).toString();
        e.pnl = m.value(QStringLiteral("pnl")).toDouble();
        e.volume = m.value(QStringLiteral("volume")).toDouble();
        e.num_trades = m.value(QStringLiteral("num_trades")).toInt();
        rows.push_back(e);
    }
    leaderboard_->set_entries(rows);
}

void PolymarketScreen::on_adapter_error(const QString& ctx, const QString& msg) {
    // An account-history failure (Kalshi) goes to the history list that asked for
    // the page; it says nothing about the market list, so that loading state stays.
    {
        using KA = pred::kalshi_ns::KalshiAdapter;
        for (const QString& kind : {KA::history_settlements(), KA::history_fills(), KA::history_orders()}) {
            if (ctx != KA::history_ctx(kind))
                continue;
            LOG_WARN("PredictionMarkets", logf("Account history request failed",
                                               {{"exchange", wired_adapter_id_}, {"list", kind}, {"error", msg}}));
            if (order_blotter_)
                order_blotter_->set_history_error(kind, msg);
            if (status_bar_)
                status_bar_->set_selected(QString("%1: %2").arg(ctx, msg));
            return;
        }
    }
    LOG_WARN("PredictionMarkets", logf("Prediction exchange request failed",
                                       {{"exchange", wired_adapter_id_}, {"context", ctx}, {"error", msg}}));
    if (status_bar_)
        status_bar_->set_selected(QString("%1: %2").arg(ctx, msg));

    // A refused / unanswered single cancel names no order: restore the rows still
    // marked "cancelling…" and re-read the open orders, which are the truth.
    if (ctx == QLatin1String("cancel_order") && order_blotter_) {
        order_blotter_->clear_cancels_pending();
        if (auto* a = active_adapter()) {
            const int seq = ++orders_refresh_seq_;
            QTimer::singleShot(400, this, [this, a, seq]() {
                if (seq == orders_refresh_seq_ && active_adapter() == a)
                    a->fetch_open_orders();
            });
        }
        return;
    }

    // Which area the failure belongs to (contexts of PolymarketService, KalshiRestClient,
    // the adapters and the Fincept preview adapter). Only a failed LIST ends the list's
    // loading state — a failed order book used to clear it while the list was still
    // on its way. A list load that never answers is caught by list_watchdog_.
    static const QStringList kListCtx = {
        QStringLiteral("FetchMarkets"),         QStringLiteral("FetchMarketsByTag"),
        QStringLiteral("FetchEvents"),          QStringLiteral("FetchEventsByTag"),
        QStringLiteral("SearchMarkets"),        QStringLiteral("search"),
        QStringLiteral("Kalshi.fetch_markets"), QStringLiteral("Kalshi.fetch_events"),
        QStringLiteral("Kalshi.fetch_historical_markets"), QStringLiteral("list_markets"),
        QStringLiteral("list_events")};
    using Load = PolymarketDetailPanel::Load;
    auto feed_of = [](const QString& c, Load* out) {
        static const QList<QPair<QStringList, Load>> kFeeds = {
            {{QStringLiteral("OrderBook"), QStringLiteral("Kalshi.fetch_order_book"), QStringLiteral("fetch_order_book")},
             Load::Book},
            {{QStringLiteral("PriceHistory"), QStringLiteral("Kalshi.fetch_candlesticks"),
              QStringLiteral("Kalshi.fetch_historical_candlesticks"), QStringLiteral("fetch_price_history")},
             Load::Chart},
            {{QStringLiteral("FetchTrades"), QStringLiteral("Kalshi.fetch_market_trades"),
              QStringLiteral("Kalshi.fetch_historical_trades"), QStringLiteral("fetch_recent_trades")},
             Load::Trades},
            {{QStringLiteral("FetchTopHolders")}, Load::Holders},
            {{QStringLiteral("FetchComments")}, Load::Comments},
            {{QStringLiteral("FetchRelatedMarkets")}, Load::Related},
        };
        for (const auto& f : kFeeds) {
            if (f.first.contains(c)) {
                *out = f.second;
                return true;
            }
        }
        return false;
    };
    if (kListCtx.contains(ctx)) {
        list_watchdog_->stop();
        refresh_reload_pending_ = false;
        command_bar_->set_loading(false);
        browse_panel_->set_error(msg);
        settle_detail_without_list(tr("The market list could not be loaded — use RETRY on the left."));
    } else if (Load which = Load::Book; feed_of(ctx, &which)) {
        if (has_selection_ && detail_panel_)
            detail_panel_->set_load_error(which, msg);
    } else if (ctx == QStringLiteral("Kalshi.fetch_event")) {
        if (detail_panel_)
            detail_panel_->event_unavailable();
    } else if (ctx == QStringLiteral("credentials")) {
        // A stored account that could not be read (PolymarketAdapter::reload_credentials).
        refresh_account_state();
    }
    // A failed leaderboard fetch would otherwise leave the panel on "Loading…".
    if (ctx == QStringLiteral("FetchLeaderboard") && leaderboard_)
        leaderboard_->set_unavailable(msg);
}

// ── WebSocket handlers ──────────────────────────────────────────────────────

void PolymarketScreen::on_ws_price_updated(const QString& asset_id, double price) {
    if (!detail_panel_ || !has_selection_)
        return;
    for (int i = 0; i < selected_market_.outcomes.size(); ++i) {
        if (selected_market_.outcomes[i].asset_id == asset_id) {
            selected_market_.outcomes[i].price = price;
            if (selected_market_.key.exchange_id == QStringLiteral("kalshi")) {
                // A side's best bid; the other side's ask is what is left of the dollar.
                const bool yes = i == 0;
                selected_market_.extras[yes ? QStringLiteral("yes_bid_dollars") : QStringLiteral("no_bid_dollars")] =
                    price;
                selected_market_.extras[yes ? QStringLiteral("no_ask_dollars") : QStringLiteral("yes_ask_dollars")] =
                    1.0 - price;
            }
            detail_panel_->set_market(selected_market_);
            if (i == 0 && active_is_polymarket()) // there it is the price of a trade
                detail_panel_->set_last_trade(price);
            return;
        }
    }
}

void PolymarketScreen::on_ws_orderbook_updated(const QString& asset_id, const pred::PredictionOrderBook& book) {
    // Every subscribed outcome streams its own book; only the displayed (primary) one
    // may reach the panel, otherwise it flickers between the YES and NO books.
    if (detail_panel_ && is_primary_asset(asset_id))
        detail_panel_->set_order_book(book);
}

void PolymarketScreen::on_ws_connection_changed(bool connected) {
    command_bar_->set_ws_status(connected);
    status_bar_->set_ws_status(connected);
}

// ── Polymarket-only enrichment handlers ─────────────────────────────────────

void PolymarketScreen::on_price_summary_received(const QString& token_id, const pmx::PriceSummary& summary) {
    if (!active_is_polymarket() || !detail_panel_ || !is_primary_asset(token_id))
        return;
    detail_panel_->set_price_summary(summary);
}

void PolymarketScreen::on_top_holders_received(const QString& condition_id, const QVector<pmx::TopHolder>& holders) {
    if (!active_is_polymarket() || !detail_panel_ || !has_selection_ || condition_id != selected_market_.key.market_id)
        return;
    detail_panel_->set_top_holders(holders);
}

void PolymarketScreen::on_comments_received(int event_id, const QVector<pmx::Comment>& comments) {
    if (!active_is_polymarket() || !detail_panel_ || !has_selection_ ||
        QString::number(event_id) != selected_market_.key.event_id)
        return;
    detail_panel_->set_comments(comments);
}

void PolymarketScreen::on_related_markets_received(int event_id, const QVector<pmx::Market>& markets) {
    if (!active_is_polymarket() || !detail_panel_ || !has_selection_ ||
        QString::number(event_id) != selected_market_.key.event_id)
        return;
    // Legacy polymarket::Market → prediction::PredictionMarket shim. The
    // detail panel only cares about question + volume for the related-market
    // cards, so we fill in the minimum.
    QVector<pred::PredictionMarket> out;
    out.reserve(markets.size());
    for (const auto& m : markets) {
        pred::PredictionMarket pm;
        pm.key.exchange_id = kPolymarketId();
        pm.key.market_id = m.condition_id;
        pm.question = m.question;
        pm.volume = m.volume;
        pm.liquidity = m.liquidity;
        pm.active = m.active;
        pm.closed = m.closed;
        for (const auto& o : m.outcomes) {
            pred::Outcome po;
            po.name = o.name;
            po.price = o.price;
            pm.outcomes.push_back(po);
        }
        // Map clob_token_ids into outcomes so the user can click through
        // and drive select_market() with a full asset_id list.
        for (int i = 0; i < m.clob_token_ids.size() && i < pm.outcomes.size(); ++i)
            pm.outcomes[i].asset_id = m.clob_token_ids[i];
        pm.extras["slug"] = m.slug;
        // What selecting it from the list needs as well.
        pm.extras["group_title"] = m.group_title;
        pm.extras["trading_fee"] = QVariant::fromValue(m.fee);
        pm.end_date_iso = m.end_date;
        pm.key.event_id = QString::number(event_id);
        out.push_back(pm);
    }
    detail_panel_->set_related_markets(out);
    detail_panel_->set_event_markets(QString(), out);
}

// ── Kalshi-specific handlers ────────────────────────────────────────────────

void PolymarketScreen::on_kalshi_exchange_status(const QJsonObject& status) {
    if (!status_bar_)
        return;
    // Kalshi responds with { "exchange_active": bool, "trading_active": bool,
    // "exchange_estopped": bool } on /exchange/status. We map this to a
    // user-facing label: PAUSED if estopped, OPEN if both booleans true,
    // CLOSED otherwise.
    const bool exchange_active = status.value("exchange_active").toBool();
    const bool trading_active = status.value("trading_active").toBool();
    const bool estopped = status.value("exchange_estopped").toBool();
    QString label;
    if (estopped)
        label = QStringLiteral("PAUSED");
    else if (exchange_active && trading_active)
        label = QStringLiteral("OPEN");
    else if (exchange_active)
        label = QStringLiteral("MAINT");
    else
        label = QStringLiteral("CLOSED");
    status_bar_->set_exchange_status(label);
}

void PolymarketScreen::on_kalshi_exchange_schedule(const QJsonObject& schedule) {
    if (!status_bar_)
        return;
    // Today's trading hours. Live shape (checked 2026-11-16):
    //   schedule.standard_hours[] = { start_time, end_time,
    //                                 monday: [{open_time:"00:00", close_time:"00:00"}], tuesday: […], … }
    // with times in US Eastern. The old code read standard_hours[0].open_time,
    // which does not exist, so the label never appeared. Pick the period that
    // covers now, then today's (ET) weekday windows; "00:00"–"00:00" is all day.
    // Anything unexpected leaves the label empty rather than showing nonsense.
    const QTimeZone et(QByteArrayLiteral("America/New_York"));
    const QDateTime now_utc = QDateTime::currentDateTimeUtc();
    const auto standard = schedule.value("schedule").toObject().value("standard_hours").toArray();
    QString hours;
    if (et.isValid()) {
        static const char* const kDays[] = {"monday", "tuesday", "wednesday", "thursday",
                                            "friday", "saturday", "sunday"};
        const QDateTime now_et = now_utc.toTimeZone(et);
        const QString day_key = QString::fromLatin1(kDays[now_et.date().dayOfWeek() - 1]);
        for (const auto& v : standard) {
            const auto period = v.toObject();
            const QDateTime from = QDateTime::fromString(period.value("start_time").toString(), Qt::ISODate);
            const QDateTime to = QDateTime::fromString(period.value("end_time").toString(), Qt::ISODate);
            if ((from.isValid() && now_utc < from) || (to.isValid() && now_utc >= to))
                continue;
            QStringList windows;
            for (const auto& w : period.value(day_key).toArray()) {
                const auto win = w.toObject();
                const QString open = win.value("open_time").toString();
                QString close = win.value("close_time").toString();
                if (open.isEmpty() || close.isEmpty())
                    continue;
                if (close == QStringLiteral("00:00"))
                    close = QStringLiteral("24:00");
                windows << (open == QStringLiteral("00:00") && close == QStringLiteral("24:00")
                                ? tr("all day")
                                : QStringLiteral("%1–%2").arg(open, close));
            }
            if (!windows.isEmpty())
                hours = tr("Hours today (ET): %1").arg(windows.join(QStringLiteral(", ")));
            break;
        }
    }
    status_bar_->set_next_session(hours);
}

void PolymarketScreen::on_kalshi_ws_trade(const pred::PredictionTrade& trade) {
    if (!detail_panel_ || !has_selection_)
        return;
    // Only surface trades for the currently-selected market. Kalshi's trade
    // channel broadcasts across all subscribed tickers, so we filter here.
    const QString aid_prefix = selected_market_.key.market_id + QStringLiteral(":");
    if (!trade.asset_id.startsWith(aid_prefix))
        return;
    if (auto* feed = detail_panel_->findChild<polymarket::PolymarketActivityFeed*>())
        feed->append_trade(trade);
    selected_market_.extras[QStringLiteral("last_price_dollars")] = trade.price; // in YES terms, as Kalshi quotes
    detail_panel_->set_last_trade(trade.price);
}

void PolymarketScreen::on_kalshi_market_lifecycle(const QString& ticker, const QString& status) {
    LOG_DEBUG("PredictionMarkets", QStringLiteral("Kalshi lifecycle: %1 → %2").arg(ticker, status));
    // When a visible market flips status, refresh just that row. Avoid
    // reloading the whole view — a market going paused/closed shouldn't
    // disturb the rest of the browse panel.
    if (!active_adapter())
        return;
    // If the currently-selected market just flipped, refresh detail too.
    if (has_selection_ && selected_market_.key.market_id == ticker) {
        pred::MarketKey k;
        k.market_id = ticker;
        active_adapter()->fetch_market(k);
    }
}

void PolymarketScreen::on_kalshi_batch_candles(const QHash<QString, pred::PriceHistory>& histories) {
    // Store for sparkline consumers (browse panel cards). The browse panel
    // will re-read from the cache on its next rebuild.
    for (auto it = histories.constBegin(); it != histories.constEnd(); ++it)
        batch_candles_cache_.insert(it.key(), it.value());
    // If the browse panel exposes a set_sparklines() hook, wire it here.
    // Without a hook it's still useful for the detail chart which checks
    // the cache before issuing its own fetch.
}

void PolymarketScreen::on_kalshi_market_detail(const pred::PredictionMarket& market) {
    // Single-row refresh triggered by a lifecycle event. Update the browse
    // panel row in place if possible; otherwise no-op (panel won't show
    // stale data because the full-view refresh will replace it soon).
    // /markets/{ticker} carries no series ticker (only list replies stamp it);
    // keep the one the selection already had so fee tooltips / candle lookups
    // still work after a refresh.
    pred::PredictionMarket merged = market;
    if (has_selection_ && selected_market_.key.market_id == market.key.market_id &&
        merged.extras.value(QStringLiteral("series_ticker")).toString().isEmpty()) {
        merged.extras.insert(QStringLiteral("series_ticker"),
                             selected_market_.extras.value(QStringLiteral("series_ticker")));
    }
    if (browse_panel_)
        browse_panel_->update_market_row(merged);
    if (has_selection_ && selected_market_.key.market_id == merged.key.market_id) {
        selected_market_ = merged;
        if (detail_panel_)
            detail_panel_->set_market(merged);
    }
}

void PolymarketScreen::on_open_orders_ready(const QVector<pred::OpenOrder>& orders) {
    if (order_blotter_)
        order_blotter_->set_orders(orders);
}

void PolymarketScreen::on_order_refresh_requested(const QString& order_id) {
    // Only Kalshi supports the single-order fetch today. Polymarket has no
    // REST equivalent — the blotter's refresh button is wired for everyone
    // but the cast below makes the no-op explicit on other adapters.
    auto* a = active_adapter();
    if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
        ks->fetch_order(order_id);
    } else if (a) {
        a->fetch_open_orders(); // fall back to refetching the whole list
    }
}

void PolymarketScreen::on_order_amend_requested(const QString& order_id, const QString& side, double price) {
    auto* a = active_adapter();
    auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a);
    if (!ks) {
        LOG_WARN("PredictionMarkets", "Amend not supported on this adapter");
        return;
    }
    // Kalshi accepts integer cents 1-99. The amend must carry exactly the price the
    // user entered: refuse an off-cent or out-of-range value instead of clamping /
    // rounding it to a different one.
    const double cents_exact = price * 100.0;
    const double cents_rounded = std::round(cents_exact);
    if (std::abs(cents_exact - cents_rounded) > 1e-6 || cents_rounded < 1.0 || cents_rounded > 99.0) {
        if (status_bar_)
            status_bar_->set_selected(
                tr("Amend refused: %1 is not a whole-cent price between 0.01 and 0.99").arg(price, 0, 'f', 4));
        return;
    }
    ks->amend_order(order_id, side, int(cents_rounded));
}

void PolymarketScreen::on_order_cancel_requested(const QString& order_id) {
    // No confirmation on purpose (a fast cancel matters). The adapter audit-logs the
    // request and the exchange's answer ("Order cancel requested" / accepted / rejected /
    // outcome unknown, account masked); the row says "cancelling…" until that answer.
    auto* a = active_adapter();
    if (!a)
        return;
    if (order_blotter_)
        order_blotter_->set_cancel_pending(order_id);
    a->cancel_order(order_id);
}

void PolymarketScreen::on_orders_cancel_all_requested(const QStringList& order_ids) {
    auto* a = active_adapter();
    if (!a)
        return;
    // Prefer the batched endpoint when the adapter supports it (Kalshi);
    // otherwise fall back to N individual cancels so Polymarket users still
    // get the Cancel All action.
    if (auto* ks = dynamic_cast<pred::kalshi_ns::KalshiAdapter*>(a)) {
        ks->cancel_orders_batch(order_ids);
    } else {
        for (const auto& oid : order_ids)
            a->cancel_order(oid);
    }
}

void PolymarketScreen::on_kalshi_single_order(const pred::OpenOrder& order) {
    if (order_blotter_)
        order_blotter_->update_order(order);
}

void PolymarketScreen::on_account_history_requested(const QString& kind, const QString& cursor) {
    // The blotter only offers the tab on Kalshi (install_presentation); the cast
    // covers a request that races an exchange switch. A missing key is reported by
    // the adapter itself (error_occurred → on_adapter_error → the list).
    using KA = pred::kalshi_ns::KalshiAdapter;
    auto* ks = dynamic_cast<KA*>(active_adapter());
    if (!ks) {
        if (order_blotter_)
            order_blotter_->set_history_error(kind, tr("Account history is available for Kalshi only"));
        return;
    }
    if (kind == KA::history_settlements())
        ks->fetch_settlements(cursor);
    else if (kind == KA::history_fills())
        ks->fetch_historical_fills(cursor);
    else if (kind == KA::history_orders())
        ks->fetch_historical_orders(cursor);
    else if (order_blotter_)
        order_blotter_->set_history_error(kind, tr("Unknown history list: %1").arg(kind));
}

void PolymarketScreen::on_kalshi_series_detail(const QString& series_ticker, const QJsonObject& series) {
    if (!detail_panel_ || !has_selection_)
        return;
    // Only apply if the currently-selected market is in this series.
    const QString selected_series = selected_market_.extras.value(QStringLiteral("series_ticker")).toString();
    if (series_ticker != selected_series)
        return;

    const QString title = series.value(QStringLiteral("title")).toString();
    const QString frequency = series.value(QStringLiteral("frequency")).toString();
    const QString fee_type = series.value(QStringLiteral("fee_type")).toString();
    const double fee_mult = series.value(QStringLiteral("fee_multiplier")).toDouble();
    const QString contract_url = series.value(QStringLiteral("contract_url")).toString();

    QStringList lines;
    if (!title.isEmpty())
        lines << QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped());
    if (!series_ticker.isEmpty())
        lines << tr("Series: %1").arg(series_ticker);
    if (!frequency.isEmpty())
        lines << tr("Frequency: %1").arg(frequency);
    if (!fee_type.isEmpty()) {
        QString fee_line = tr("Fees: %1").arg(fee_type);
        if (fee_mult > 0.0)
            fee_line += QStringLiteral(" (×%1)").arg(fee_mult);
        lines << fee_line;
    }
    if (!contract_url.isEmpty())
        lines << QStringLiteral("<i>%1</i>").arg(contract_url.toHtmlEscaped());

    detail_panel_->set_series_tooltip(lines.join(QStringLiteral("<br>")));
}

// ── IStatefulScreen ─────────────────────────────────────────────────────────

QVariantMap PolymarketScreen::save_state() const {
    QVariantMap state{
        {"category", active_category_},
        {"view", active_view_},
        {"sort", active_sort_},
    };
    if (command_bar_)
        state["search"] = command_bar_->search_text();
    // The market on screen opens again next time (if it is still in the list).
    if (has_selection_ && !selected_market_.key.market_id.isEmpty()) {
        state["market_id"] = selected_market_.key.market_id;
        state["market_exchange"] = wired_adapter_id_;
    }
    return state;
}

void PolymarketScreen::restore_state(const QVariantMap& state) {
    const QString cat = state.value("category", "ALL").toString();
    const QString view = state.value("view", "MARKETS").toString();
    const QString sort = state.value("sort", "volume").toString();

    restored_market_id_ = state.value("market_id").toString();
    restored_market_exchange_ = state.value("market_exchange").toString();
    active_sort_ = sort;
    active_view_ = view;
    on_category_changed(cat);
    if (command_bar_ && state.contains("search"))
        command_bar_->set_search_text(state.value("search").toString());
}

bool PolymarketScreen::open_section(const QString& section, const QString& focus) {
    Q_UNUSED(focus); // a market search would query the exchange: not done from a link
    QString key = section.trimmed();
    if (key.isEmpty())
        return true;
    QString rest;
    if (command_rows::split_kind(key, "view", &rest))
        key = rest;
    key = key.toUpper();
    // The views of the exchange on screen (the pills the command bar shows).
    const QStringList views = polymarket::ExchangePresentation::for_adapter(active_adapter()).view_names;
    if (!views.contains(key)) {
        if (key == QLatin1String("RESOLVED") && views.contains(QLatin1String("SETTLED")))
            key = QStringLiteral("SETTLED");
        else if (key == QLatin1String("SETTLED") && views.contains(QLatin1String("RESOLVED")))
            key = QStringLiteral("RESOLVED");
        else
            return false;
    }
    const bool searching = command_bar_ && !command_bar_->search_text().trimmed().isEmpty();
    if (key == active_view_ && !searching)
        return true; // already listed: no reload
    if (first_show_) {
        // The first show loads the view (or a restored search, which a view link replaces).
        active_view_ = key;
        if (command_bar_)
            command_bar_->set_search_text(QString());
        return true;
    }
    on_view_changed(key); // the view pill's click path
    return true;
}

// ── Search box rows (core/command/CommandRegistry.h; screens/common/CommandRows.h) ──
namespace {

QList<command::CommandItem> poly_command_rows() {
    namespace rows = command_rows;
    const QString screen = QStringLiteral("polymarket");
    const QString where = PolymarketScreen::tr("Prediction Markets");
    auto row = [&](const char* id, const QString& title, const QStringList& keywords) {
        QStringList words = keywords;
        words << QStringLiteral("polymarket") << QStringLiteral("prediction markets") << QStringLiteral("betting odds");
        return rows::section(screen, QString::fromLatin1(id), title, words, where);
    };
    return {
        row("trending", PolymarketScreen::tr("Trending prediction markets"),
            {QStringLiteral("trending"), QStringLiteral("hot markets"), QStringLiteral("24h volume"),
             QStringLiteral("popular bets")}),
        row("markets", PolymarketScreen::tr("Prediction markets list"),
            {QStringLiteral("markets"), QStringLiteral("all markets"), QStringLiteral("odds"),
             QStringLiteral("probabilities"), QStringLiteral("kalshi")}),
        row("events", PolymarketScreen::tr("Prediction events"),
            {QStringLiteral("events"), QStringLiteral("elections"), QStringLiteral("politics"),
             QStringLiteral("event markets"), QStringLiteral("kalshi")}),
        row("sports", PolymarketScreen::tr("Sports prediction markets"),
            {QStringLiteral("sports"), QStringLiteral("sports betting"), QStringLiteral("nfl"),
             QStringLiteral("nba"), QStringLiteral("soccer"), QStringLiteral("games")}),
        row("resolved", PolymarketScreen::tr("Resolved prediction markets"),
            {QStringLiteral("resolved"), QStringLiteral("settled"), QStringLiteral("closed markets"),
             QStringLiteral("outcomes"), QStringLiteral("results")}),
    };
}

void poly_install_commands() {
    command_rows::install(QStringLiteral("polymarket"), &poly_command_rows);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(poly_install_commands)

} // namespace fincept::screens
