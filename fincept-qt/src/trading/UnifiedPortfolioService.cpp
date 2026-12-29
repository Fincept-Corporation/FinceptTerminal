// UnifiedPortfolioService — merge layer between per-account AccountDataStreams
// and the Portfolio Monitor screen. See header for the contract.

#include "trading/UnifiedPortfolioService.h"

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "services/markets/FxRateService.h"
#include "trading/AccountDataStream.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/DataStreamManager.h"
#include "trading/OrderMatcher.h"
#include "trading/OrderThreadPool.h"
#include "trading/PaperMarkService.h"
#include "trading/PaperTrading.h"
#include "trading/UnifiedTrading.h"
#include "trading/instruments/ContractWorth.h"
#include "ui/formatting/FormatSettings.h"

#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>

namespace fincept::trading {

namespace {
constexpr const char* kMonitorConsumer = "portfolio:monitor";

QString pt_find_currency(const QString& portfolio_id) {
    try {
        return pt_get_portfolio(portfolio_id).currency;
    } catch (const std::exception&) { // no such book
        return {};
    }
}

// The name a row's price is asked for and arrives under: RELIANCE on BSE is not RELIANCE on NSE.
QString row_quote_name(const AggRow& row) {
    return row.exchange.isEmpty() ? row.symbol : row.exchange + QLatin1Char(':') + row.symbol;
}
} // namespace

UnifiedPortfolioService& UnifiedPortfolioService::instance() {
    static UnifiedPortfolioService inst;
    return inst;
}

UnifiedPortfolioService::UnifiedPortfolioService(QObject* parent) : QObject(parent) {
    summary_debounce_ = new QTimer(this);
    summary_debounce_->setSingleShot(true);
    summary_debounce_->setInterval(500);
    connect(summary_debounce_, &QTimer::timeout, this, [this]() {
        recompute_summary();
        emit summary_changed();
    });

    connect(&PaperMarkService::instance(), &PaperMarkService::prices_marked, this,
            &UnifiedPortfolioService::on_paper_book);
    connect(&PaperMarkService::instance(), &PaperMarkService::portfolio_changed, this,
            &UnifiedPortfolioService::on_paper_book);
    connect(&services::FxRateService::instance(), &services::FxRateService::rates_changed, this, [this]() {
        if (shown_)
            schedule_summary();
    });

    connect(&AccountManager::instance(), &AccountManager::connection_state_changed, this,
            [this](const QString& account_id, ConnectionState state) {
                auto it = accts_.find(account_id);
                if (it == accts_.end())
                    return;
                const bool live = state == ConnectionState::Connected || state == ConnectionState::Connecting;
                if (it->live != live) {
                    it->live = live;
                    schedule_summary();
                    emit accounts_changed();
                }
            });

    // A token refresh swaps the account's stream for a new object; re-wire so a
    // visible monitor keeps receiving updates. Only accounts that are currently
    // wired (i.e. between activate() and deactivate()) are touched.
    connect(&DataStreamManager::instance(), &DataStreamManager::stream_restarted, this,
            [this](const QString& account_id) {
                auto it = accts_.find(account_id);
                if (it == accts_.end() || !it->wired)
                    return;
                connect_stream(account_id);
                if (auto* stream = DataStreamManager::instance().stream_for(account_id)) {
                    it->positions = stream->cached_positions();
                    it->holdings = stream->cached_holdings();
                }
                if (mode_ == Mode::Live) // paper rows come from the local engine, not the broker
                    DataStreamManager::instance().refresh_portfolio(account_id);
            });
}

// ── Account enumeration & wiring ─────────────────────────────────────────────

void UnifiedPortfolioService::activate() {
    auto& mgr = AccountManager::instance();
    auto& dsm = DataStreamManager::instance();
    bool set_changed = false;
    shown_ = true;
    QSet<QString> seen; // account_ids kept this pass — anything else is pruned below

    for (const auto& acct : mgr.active_accounts()) {
        auto* broker = BrokerRegistry::instance().get(acct.broker_id);
        if (!broker)
            continue;
        const auto profile = broker->profile();
        Acct& a = accts_[acct.account_id];
        seen.insert(acct.account_id);
        if (a.label.isEmpty()) {
            a.label = QString("%1 — %2").arg(profile.display_name, acct.display_name);
            a.broker_id = acct.broker_id;
            a.default_exchange = profile.default_exchange;
            a.currency = profile.currency;
            set_changed = true;
        }
        a.paper_portfolio_id = acct.paper_portfolio_id; // may be set after account creation
        a.trades_live = acct.trading_mode == QLatin1String("live");
        a.live = acct.state == ConnectionState::Connected || acct.state == ConnectionState::Connecting;

        dsm.start_stream(acct.account_id);
        connect_stream(acct.account_id);

        // Seed from the stream's cache so the monitor isn't blank until the next
        // signal; the refresh below brings it current.
        if (auto* stream = dsm.stream_for(acct.account_id)) {
            a.positions = stream->cached_positions();
            a.holdings = stream->cached_holdings();
        }
    }

    // The built-in paper account has no broker and no stream; PaperMarkService prices it.
    if (const BrokerAccount own = mgr.get_account(QString::fromLatin1(kBuiltinPaperAccountId));
        !own.paper_portfolio_id.isEmpty()) {
        seen.insert(own.account_id);
        Acct& a = accts_[own.account_id];
        set_changed = set_changed || a.label.isEmpty();
        a.label = own.display_name;
        a.paper_portfolio_id = own.paper_portfolio_id;
        a.currency = pt_find_currency(own.paper_portfolio_id);
        a.live = true;
    }

    // Prune accounts that were removed/deactivated or fell out of scope — else
    // their cached positions/holdings linger in accts_ and keep polluting the
    // merged INVESTED/CURRENT/P&L totals (and EXIT on the phantom row fails with
    // "Account not found") until app restart. Disconnect this service from the
    // stale stream first so a late tick can't re-insert the entry.
    for (auto it = accts_.begin(); it != accts_.end();) {
        if (!seen.contains(it.key())) {
            if (auto* stream = dsm.stream_for(it.key())) {
                QObject::disconnect(stream, nullptr, this, nullptr);
                stream->unsubscribe_consumer(QString::fromLatin1(kMonitorConsumer));
            }
            it = accts_.erase(it);
            set_changed = true;
        } else {
            ++it;
        }
    }

    rebuild_all();
    schedule_summary();
    if (set_changed)
        emit accounts_changed();
    refresh_all();
}

void UnifiedPortfolioService::set_mode(Mode mode) {
    if (mode_ == mode)
        return;
    mode_ = mode;
    rebuild_all();
    schedule_summary();
    emit_all_changed();
}

void UnifiedPortfolioService::rebuild_all() {
    if (mode_ == Mode::Paper) {
        rebuild_paper();
        return;
    }
    rebuild_positions();
    rebuild_holdings();
}

void UnifiedPortfolioService::on_paper_book(const QString& portfolio_id) {
    if (!shown_ || mode_ != Mode::Paper || std::none_of(accts_.cbegin(), accts_.cend(), [&](const Acct& a) {
            return a.paper_portfolio_id == portfolio_id;
        }))
        return;
    const QVector<AggRow> positions = positions_, holdings = holdings_;
    rebuild_paper();
    schedule_summary();
    // New prices only: the screen writes them into its rows; else it builds them again.
    const auto same_lines = [](const QVector<AggRow>& a, const QVector<AggRow>& b) {
        return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(), [](const AggRow& x, const AggRow& y) {
            return x.symbol == y.symbol && x.exchange == y.exchange &&
                   std::equal(x.children.cbegin(), x.children.cend(), y.children.cbegin(), y.children.cend(),
                              [](const AggChild& c, const AggChild& d) {
                                  return c.account_id == d.account_id && c.product == d.product && c.qty == d.qty &&
                                         c.avg_price == d.avg_price;
                              });
        });
    };
    if (!same_lines(positions, positions_) || !same_lines(holdings, holdings_)) {
        emit_all_changed();
        return;
    }
    for (const AggRow& row : positions)
        emit position_patched(row.symbol);
    for (const AggRow& row : holdings)
        emit holding_patched(row.symbol);
}

void UnifiedPortfolioService::emit_all_changed() {
    emit positions_changed();
    emit holdings_changed();
}

void UnifiedPortfolioService::deactivate() {
    summary_debounce_->stop();
    shown_ = false;
    auto& dsm = DataStreamManager::instance();
    for (auto it = accts_.begin(); it != accts_.end(); ++it) {
        if (!it->wired)
            continue;
        if (auto* stream = dsm.stream_for(it.key())) {
            QObject::disconnect(stream, nullptr, this, nullptr);
            stream->unsubscribe_consumer(QString::fromLatin1(kMonitorConsumer));
        }
        it->wired = false;
        it->wired_stream.clear();
    }
}

void UnifiedPortfolioService::connect_stream(const QString& account_id) {
    Acct& a = accts_[account_id];
    auto* stream = DataStreamManager::instance().stream_for(account_id);
    if (!stream)
        return;
    // Already wired to THIS stream object? A restarted stream (token refresh) is a
    // different object — its predecessor's connections died with it, so fall through
    // and wire the new one. (test_register_account() marks wired with no stream at
    // all, which the !stream early-out above already covers.)
    if (a.wired && a.wired_stream == stream)
        return;
    a.wired = true;
    a.wired_stream = stream;

    connect(stream, &AccountDataStream::positions_updated, this, &UnifiedPortfolioService::ingest_positions);
    connect(stream, &AccountDataStream::holdings_updated, this, &UnifiedPortfolioService::ingest_holdings);
    connect(stream, &AccountDataStream::quote_updated, this, &UnifiedPortfolioService::ingest_quote);
}

bool UnifiedPortfolioService::in_view(const Acct& account) const {
    return mode_ == Mode::Paper ? !account.paper_portfolio_id.isEmpty() : account.trades_live;
}

void UnifiedPortfolioService::subscribe_rows() {
    QHash<QString, QStringList> wanted; // account → its rows
    for (const QVector<AggRow>* rows : {&positions_, &holdings_}) {
        for (const AggRow& row : *rows) {
            for (const AggChild& c : row.children)
                wanted[c.account_id].append(row_quote_name(row));
        }
    }
    for (auto it = accts_.cbegin(); it != accts_.cend(); ++it) {
        auto* stream = it->wired ? DataStreamManager::instance().stream_for(it.key()) : nullptr;
        if (!stream)
            continue;
        QStringList names = wanted.value(it.key());
        names.removeDuplicates();
        stream->subscribe_symbols(QString::fromLatin1(kMonitorConsumer), names);
    }
}

void UnifiedPortfolioService::refresh_all() {
    if (mode_ == Mode::Paper) {
        // Paper state lives in the local pt_* engine — re-read and repaint now.
        // Streams keep running regardless (they mark paper prices via quotes).
        rebuild_paper();
        schedule_summary();
        emit_all_changed();
        return;
    }
    auto& dsm = DataStreamManager::instance();
    for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
        if (in_view(*it))
            dsm.refresh_portfolio(it.key());
    }
}

QVector<UnifiedPortfolioService::AccountInfo> UnifiedPortfolioService::accounts() const {
    QVector<AccountInfo> out;
    out.reserve(accts_.size());
    for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
        if (in_view(*it))
            out.append({it.key(), it->label, it->broker_id, it->default_exchange, it->currency, it->paper_portfolio_id,
                        it->live});
    }
    std::sort(out.begin(), out.end(), [](const AccountInfo& x, const AccountInfo& y) { return x.label < y.label; });
    return out;
}

// ── Ingestion ────────────────────────────────────────────────────────────────

void UnifiedPortfolioService::ingest_positions(const QString& account_id, const QVector<BrokerPosition>& positions) {
    auto it = accts_.find(account_id);
    if (it == accts_.end())
        return; // not a tracked account
    it->positions = positions;
    if (mode_ != Mode::Live)
        return; // cache for later; paper view must never blend live rows
    rebuild_positions();
    schedule_summary();
    emit positions_changed();
}

void UnifiedPortfolioService::ingest_holdings(const QString& account_id, const QVector<BrokerHolding>& holdings) {
    auto it = accts_.find(account_id);
    if (it == accts_.end())
        return;
    it->holdings = holdings;
    if (mode_ != Mode::Live)
        return; // cache for later; paper view must never blend live rows
    rebuild_holdings();
    schedule_summary();
    emit holdings_changed();
}

// Per-tick patch: O(children of one symbol). Keep this lean — quote ticks are
// unthrottled on the GUI thread (project hot-path constraint).
void UnifiedPortfolioService::ingest_quote(const QString& account_id, const QString& symbol, const BrokerQuote& quote) {
    if (!accts_.contains(account_id) || quote.ltp <= 0.0)
        return;

    if (quote.close > 0.0)
        prev_close_.insert(symbol, quote.close);

    // A paper row is marked by the simulator (on_paper_book()), from the same prices.
    if (mode_ == Mode::Paper)
        return;

    QString patched; // the row's own symbol
    const auto patch = [&](QVector<AggRow>& rows) {
        for (AggRow& row : rows) {
            if (row_quote_name(row) != symbol)
                continue;
            bool touched = false;
            for (AggChild& c : row.children) {
                if (c.account_id == account_id) {
                    merge::mark(c, quote.ltp, quote.close);
                    touched = true;
                }
            }
            if (touched) {
                patched = row.symbol;
                merge::settle(row);
                row.ltp = quote.ltp; // the newest one, also where another account's line is behind
                return true;
            }
        }
        return false;
    };

    if (patch(positions_)) {
        schedule_summary();
        emit position_patched(patched);
    }
    if (patch(holdings_)) {
        schedule_summary();
        emit holding_patched(patched);
    }
}

// ── Merge ────────────────────────────────────────────────────────────────────

void UnifiedPortfolioService::rebuild_positions() {
    PortfolioRows rows;
    for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
        if (!in_view(*it))
            continue;
        for (const BrokerPosition& p : it->positions) {
            if (p.quantity == 0.0)
                continue;
            AggRow named;
            named.symbol = p.symbol;
            named.exchange = p.exchange;
            AggChild line = merge::line_of(p, prev_close_.value(row_quote_name(named)));
            line.account_id = it.key();
            line.broker_label = it->label;
            rows.add(p.symbol, p.exchange, it->currency, line);
        }
    }
    positions_ = rows.rows();
    subscribe_rows();
}

void UnifiedPortfolioService::rebuild_holdings() {
    PortfolioRows rows;
    for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
        if (!in_view(*it))
            continue;
        for (BrokerHolding h : it->holdings) {
            if (h.quantity == 0.0)
                continue;
            if (const double left = holding_left(h, it->positions); left < h.quantity) { // the rest was sold today
                if (!(left > 0.0))
                    continue;
                const double share = left / h.quantity;
                h.quantity = left;
                h.invested_value *= share;
                h.current_value *= share;
                h.pnl *= share;
            }
            AggChild line = merge::line_of(h);
            line.account_id = it.key();
            line.broker_label = it->label;
            rows.add(h.symbol, h.exchange, it->currency, line);
        }
    }
    holdings_ = rows.rows();
    subscribe_rows();
}

// Paper model: every account's pt_* portfolio, delivery rows → holdings (all paper exposure lives in
// pt_positions tagged by product), the others → positions. Reads fresh from the engine each time.
// Money is in the currency of the price, pence as pounds.
void UnifiedPortfolioService::rebuild_paper() {
    namespace mk = fincept::core::market;
    PortfolioRows positions, holdings;
    for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
        if (it->paper_portfolio_id.isEmpty())
            continue;
        for (const PtPosition& p : pt_get_positions(it->paper_portfolio_id)) {
            if (p.quantity == 0.0)
                continue;
            const mk::Venue* venue = mk::venue_by_code(p.exchange);
            const QString quoted = venue && !venue->currency.isEmpty() ? venue->currency : it->currency;
            const double scale = 1.0 / mk::minor_unit_divisor(quoted);
            BrokerPosition row;
            row.symbol = p.symbol;
            row.exchange = p.exchange;
            row.product_type = p.product;
            row.side = p.side.toUpper();
            row.quantity = p.quantity;
            row.avg_price = p.entry_price;
            row.ltp = p.current_price;
            row.multiplier = p.worth * scale;
            row.pnl = p.unrealized_pnl * scale;
            AggRow named;
            named.symbol = p.symbol;
            named.exchange = p.exchange;
            AggChild line = merge::line_of(row, prev_close_.value(row_quote_name(named)));
            line.account_id = it.key();
            line.broker_label = it->label + QStringLiteral(" (paper)");
            (product_is_delivery(p.product) ? holdings : positions)
                .add(p.symbol, p.exchange, mk::major_currency(quoted), line);
        }
    }
    positions_ = positions.rows();
    holdings_ = holdings.rows();
    subscribe_rows();
}

void UnifiedPortfolioService::schedule_summary() {
    // Throttle, NOT debounce: restarting the timer on every tick starves the
    // summary under a continuous quote stream (it would never fire), leaving the
    // header frozen at stale totals while the rows keep moving.
    if (!summary_debounce_->isActive())
        summary_debounce_->start();
}

void UnifiedPortfolioService::recompute_summary() {
    auto& fx = services::FxRateService::instance();
    QString home; // the accounts' currency, when it is one
    for (const Acct& account : std::as_const(accts_)) {
        if (in_view(account) && !account.currency.isEmpty())
            home = home.isEmpty() || home == account.currency
                       ? account.currency
                       : ui::formatting::FormatSettings::instance().display_currency();
    }
    if (home.isEmpty())
        home = ui::formatting::FormatSettings::instance().display_currency();
    PortfolioSummary s;
    s.currency = summary_currency(positions_, holdings_, home);
    const auto convert = [&](double amount, const QString& currency) -> std::optional<double> {
        if (currency.isEmpty() || currency == s.currency)
            return amount;
        const auto converted = fx.convert(amount, currency, s.currency);
        if (!converted)
            fx.ensure({{currency, s.currency}}); // rates_changed() follows
        return converted;
    };
    for (const AggRow& r : positions_)
        add_to_summary(s, r, false, convert);
    for (const AggRow& r : holdings_)
        add_to_summary(s, r, true, convert);
    for (const Acct& account : std::as_const(accts_)) {
        if (!in_view(account))
            continue;
        ++s.accounts_total;
        s.accounts_live += account.live ? 1 : 0;
        // Closed today: no row any more, but part of the day.
        double closed = 0, closed_day = 0;
        if (mode_ == Mode::Paper) {
            closed = closed_day = pt_get_stats(account.paper_portfolio_id).today_pnl;
        } else {
            for (const BrokerPosition& p : account.positions) {
                if (p.quantity == 0.0) {
                    closed += p.pnl;
                    closed_day += position_day_result(p, 0.0).value_or(0.0);
                }
            }
        }
        const double rate = convert(1.0, account.currency).value_or(0.0);
        s.unconverted += rate == 0.0 && closed != 0.0 ? 1 : 0;
        s.positions_pnl += closed * rate;
        s.positions_day_pnl += closed_day * rate;
    }
    summary_ = s;
}

// ── Actions ──────────────────────────────────────────────────────────────────
// LIVE actions run on a worker thread (broker REST is blocking) and report back
// through action_finished on the main thread. PAPER actions hit the local pt_*
// engine synchronously (SQLite — the same main-thread path the equity tab uses).

namespace {
// Why an order of the LIVE view must not go out: UnifiedTrading routes by the account's own
// mode, so for an account switched to PAPER meanwhile it would trade the paper book and report
// success for a position that is still open at the broker. Empty = go ahead. Any thread.
QString live_refusal(const QString& account_id) {
    const BrokerAccount account = AccountManager::instance().get_account(account_id);
    if (account.trading_mode == QLatin1String("live"))
        return {};
    return UnifiedPortfolioService::tr("%1 is set to PAPER, so nothing was sent to the broker.")
        .arg(account.display_name.isEmpty() ? account_id : account.display_name);
}

// Close one paper position: reduce-only opposite market order filled at the
// position's marked price. Returns true on success, fills `err` otherwise.
bool close_paper_position(const QString& portfolio_id, const QString& symbol, const QString& product, QString* err) {
    for (const PtPosition& p : pt_get_positions(portfolio_id)) {
        if (p.symbol != symbol || (!product.isEmpty() && p.product != product) || p.quantity == 0.0)
            continue;
        const double px = p.current_price > 0.0 ? p.current_price : p.entry_price;
        if (px <= 0.0) { // zero-price guard — never book a fill at 0
            if (err)
                *err = QString("%1: no price available for fill").arg(symbol);
            return false;
        }
        const QString side =
            p.side.startsWith(QLatin1Char('s'), Qt::CaseInsensitive) ? QStringLiteral("buy") : QStringLiteral("sell");
        // Realized P&L is booked at the symbol's FX factor: the exit rule, never 1:1
        // (main thread: no wait — a missing rate refuses with the reason).
        if (QString fx_why; !PaperMarkService::prepare_close_fx(portfolio_id, p.symbol, p.exchange, 0, &fx_why)) {
            if (err)
                *err = fx_why;
            return false;
        }
        try {
            auto order = pt_place_order(portfolio_id, p.symbol, side, QStringLiteral("market"), p.quantity, px,
                                        std::nullopt, /*reduce_only=*/true, p.exchange, p.product);
            pt_fill_order(order.id, px);
            return true;
        } catch (const std::exception& e) {
            // An engine refusal is in the audit trail; this line says which exit failed.
            LOG_WARN("UnifiedPortfolioService", logf("Paper position close failed", {{"portfolio", log_mask(portfolio_id)},
                                                                                     {"symbol", p.symbol},
                                                                                     {"qty", p.quantity},
                                                                                     {"error", e.what()}}));
            if (err)
                *err = QString("%1: %2").arg(symbol, QString::fromUtf8(e.what()));
            return false;
        }
    }
    if (err)
        *err = QString("%1: paper position not found").arg(symbol);
    return false;
}
} // namespace

void UnifiedPortfolioService::exit_child(const AggRow& row, const AggChild& line, bool holding) {
    AggRow one = row;
    one.children = {line};
    exit_row(one, holding);
}

void UnifiedPortfolioService::exit_row(const AggRow& row, bool holding) {
    if (row.children.isEmpty())
        return;
    const auto report = [symbol = row.symbol](int done, const QStringList& errors) {
        return errors.isEmpty() ? tr("Closed %1 in %n account(s)", nullptr, done).arg(symbol)
               : done == 0
                   ? tr("%1 was not closed: %2").arg(symbol, errors.join(QStringLiteral("; ")))
                   : tr("%1 closed in %n account(s); %2", nullptr, done).arg(symbol, errors.join(QStringLiteral("; ")));
    };
    if (mode_ == Mode::Paper) {
        int done = 0;
        QStringList errors;
        for (const AggChild& c : row.children) {
            QString err;
            if (close_paper_position(accts_.value(c.account_id).paper_portfolio_id, row.symbol, c.product, &err))
                ++done;
            else
                errors << err;
        }
        emit action_finished(errors.isEmpty(), report(done, errors));
        refresh_all();
        return;
    }

    QPointer<UnifiedPortfolioService> self(this);
    (void)QtConcurrent::run(&order_thread_pool(), [self, row, holding, report]() {
        int done = 0;
        QStringList errors;
        for (const AggChild& c : row.children) {
            QString error = live_refusal(c.account_id);
            if (error.isEmpty()) {
                auto& trading = UnifiedTrading::instance();
                const auto r = holding ? trading.close_holding(c.account_id, row.symbol, row.exchange, c.qty)
                                       : trading.close_position(c.account_id, row.symbol, row.exchange, c.product);
                if (!r.success)
                    error = r.error.isEmpty() ? tr("the broker gave no reason") : r.error;
            }
            if (error.isEmpty())
                ++done;
            else
                errors << c.broker_label + QStringLiteral(": ") + error;
        }
        const QString message = report(done, errors);
        QMetaObject::invokeMethod(
            self,
            [self, ok = errors.isEmpty(), message]() {
                if (!self)
                    return;
                emit self->action_finished(ok, message);
                self->refresh_all();
            },
            Qt::QueuedConnection);
    });
}

void UnifiedPortfolioService::square_off_all_positions() {
    if (mode_ == Mode::Paper) {
        int closed = 0;
        QStringList errors;
        for (auto it = accts_.constBegin(); it != accts_.constEnd(); ++it) {
            if (it->paper_portfolio_id.isEmpty())
                continue;
            for (const PtPosition& p : pt_get_positions(it->paper_portfolio_id)) {
                if (p.quantity == 0.0 || product_is_delivery(p.product))
                    continue; // as on the live side: delivery stays
                QString err;
                if (close_paper_position(it->paper_portfolio_id, p.symbol, p.product, &err))
                    ++closed;
                else
                    errors << err;
            }
        }
        const bool all_ok = errors.isEmpty();
        emit action_finished(all_ok, all_ok ? QString("Squared off %1 paper position(s)").arg(closed)
                                            : QString("Closed %1; errors: %2").arg(closed).arg(errors.join("; ")));
        refresh_all();
        return;
    }

    QStringList ids;
    for (auto it = accts_.cbegin(); it != accts_.cend(); ++it) {
        if (in_view(*it))
            ids << it.key();
    }
    QPointer<UnifiedPortfolioService> self(this);
    auto future = QtConcurrent::run(&order_thread_pool(), [self, ids]() {
        int closed = 0;
        QStringList errors;
        for (const QString& id : ids) {
            if (const QString refusal = live_refusal(id); !refusal.isEmpty()) {
                errors << refusal;
                continue;
            }
            auto r = UnifiedTrading::instance().close_all_positions(id, UnifiedTrading::Positions::NotDelivery);
            if (r.success && r.data) {
                closed += r.data->closed_symbols.size();
                for (const auto& f : r.data->failed)
                    errors << QString("%1: %2").arg(f.first, f.second);
            } else if (!r.success && !r.error.isEmpty() && !r.error.contains("No open positions")) {
                errors << r.error;
            }
        }
        const bool all_ok = errors.isEmpty();
        const QString msg = all_ok ? QString("Squared off %1 position(s) across all accounts").arg(closed)
                                   : QString("Closed %1; errors: %2").arg(closed).arg(errors.join("; "));
        QMetaObject::invokeMethod(
            self,
            [self, all_ok, msg]() {
                if (!self)
                    return;
                emit self->action_finished(all_ok, msg);
                self->refresh_all();
            },
            Qt::QueuedConnection);
    });
    Q_UNUSED(future)
}

void UnifiedPortfolioService::place_new_order(const QString& account_id, const UnifiedOrder& order) {
    if (mode_ == Mode::Paper) {
        const QString pid = accts_.value(account_id).paper_portfolio_id;
        if (pid.isEmpty()) {
            LOG_AUDIT("Orders", "Order rejected",
                      {{"venue", "paper"}, {"account", log_mask(account_id)}, {"mode", "paper"}, {"symbol", order.symbol},
                       {"qty", order.quantity}, {"reason", "no paper portfolio for this account"}});
            emit action_finished(false, QString("No paper portfolio for this account"));
            return;
        }
        const QString side = order.side == OrderSide::Buy ? QStringLiteral("buy") : QStringLiteral("sell");
        const bool is_market = order.order_type == OrderType::Market;
        // Market fills need a price: use the live cached quote from this
        // account's stream (zero-price guard — never fill at 0).
        double px = order.price;
        if (is_market) {
            if (auto* stream = DataStreamManager::instance().stream_for(account_id))
                px = stream->cached_quote(order.exchange + QLatin1Char(':') + order.symbol).ltp;
            if (px <= 0.0) {
                LOG_AUDIT("Orders", "Order rejected",
                          {{"venue", "paper"}, {"account", log_mask(account_id)}, {"mode", "paper"},
                           {"symbol", order.symbol}, {"side", side}, {"qty", order.quantity},
                           {"reason", "no live price for a market fill"}});
                emit action_finished(false, QString("No live price for %1 yet — wait for quotes").arg(order.symbol));
                return;
            }
        }
        const QString product = product_to_broker_str(order.product_type);
        // Cash is booked in the paper book's currency at the symbol's FX factor: a
        // symbol priced in another currency needs a real rate first — never 1:1.
        if (QString fx_why; !PaperMarkService::prepare_symbol_fx(pid, order.symbol, order.exchange, &fx_why)) {
            emit action_finished(false, fx_why);
            return;
        }
        if (const auto worth = contract_worth(accts_.value(account_id).broker_id, order.exchange, order.symbol)) {
            pt_set_contract_worth(pid, order.symbol, *worth);
        } else {
            emit action_finished(
                false,
                tr("The contract size of %1 is not known, so its result cannot be simulated.").arg(order.symbol));
            return;
        }
        try {
            auto pt_order =
                pt_place_order(pid, order.symbol, side, is_market ? QStringLiteral("market") : QStringLiteral("limit"),
                               order.quantity, px, std::nullopt, /*reduce_only=*/false, order.exchange, product);
            if (is_market) {
                pt_fill_order(pt_order.id, px);
                emit action_finished(true, QString("Paper order filled: %1 @ %2").arg(order.symbol).arg(px, 0, 'f', 2));
            } else {
                OrderMatcher::instance().add_order(pt_order);
                emit action_finished(true, QString("Paper order queued: %1").arg(order.symbol));
            }
        } catch (const std::exception& e) {
            LOG_WARN("UnifiedPortfolioService", logf("Paper order failed", {{"account", log_mask(account_id)},
                                                                            {"symbol", order.symbol},
                                                                            {"side", side},
                                                                            {"qty", order.quantity},
                                                                            {"error", e.what()}}));
            emit action_finished(false, QString("Paper order failed: %1").arg(QString::fromUtf8(e.what())));
        }
        refresh_all();
        return;
    }

    QPointer<UnifiedPortfolioService> self(this);
    auto future = QtConcurrent::run(&order_thread_pool(), [self, account_id, order]() {
        const QString refusal = live_refusal(account_id);
        const UnifiedOrderResponse r = refusal.isEmpty() ? UnifiedTrading::instance().place_order(account_id, order)
                                                         : UnifiedOrderResponse{false, "", refusal, "live"};
        const QString msg = r.success ? QString("Order placed: %1 (%2)").arg(order.symbol, r.order_id)
                                      : QString("Order failed for %1: %2").arg(order.symbol, r.message);
        QMetaObject::invokeMethod(
            self,
            [self, ok = r.success, msg]() {
                if (!self)
                    return;
                emit self->action_finished(ok, msg);
                self->refresh_all();
            },
            Qt::QueuedConnection);
    });
    Q_UNUSED(future)
}

// ── Test seams ───────────────────────────────────────────────────────────────

void UnifiedPortfolioService::test_register_account(const QString& account_id, const QString& label,
                                                    const QString& currency) {
    Acct& a = accts_[account_id];
    a.label = label;
    a.currency = currency;
    a.trades_live = true;
    a.live = true;
    a.wired = true; // no real stream in tests
}

void UnifiedPortfolioService::test_clear() {
    accts_.clear();
    positions_.clear();
    holdings_.clear();
    summary_ = {};
}

} // namespace fincept::trading
