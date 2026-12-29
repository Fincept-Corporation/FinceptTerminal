// src/services/portfolio/PortfolioService_Summary.cpp
//
// Summary loading: load_summary, refresh_summary, build_summary,
// try_broker_quotes, finalize_summary. These produce the PortfolioSummary
// object the UI binds to — valued in the portfolio's base currency
// (PortfolioValuation.h), with an explicit incomplete state.
//
// Part of the partial-class split of PortfolioService.cpp.

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketSessions.h"
#include "services/markets/FxRateService.h"
#include "services/portfolio/PortfolioBrokerQuotes.h"
#include "services/portfolio/PortfolioIndexLevel.h"
#include "services/portfolio/PortfolioService.h"
#include "services/portfolio/PortfolioValuation.h"
#include "services/sectors/SectorResolver.h"
#include "storage/repositories/CustomIndexRepository.h"
#include "storage/repositories/PortfolioRepository.h"
#include "trading/AccountManager.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <memory>

namespace fincept::services {

namespace portfolio_summary_detail {

/// The session a price without a date of its own belongs to: today's of `venue` once it has begun,
/// else the one before. Never a weekend or a holiday.
QDate latest_session(const core::market::Venue* venue, const QDateTime& now) {
    if (!venue)
        return {};
    QDate d = core::market::trading_date(*venue, now);
    for (int i = 0; i < 20 && d.isValid(); ++i, d = d.addDays(-1)) {
        const QDateTime open = core::market::session_open_utc(*venue, d);
        if (open.isValid() && open <= now)
            return d;
    }
    return {};
}

/// Pause before rates that could not be loaded are asked for again.
constexpr int kFxHistoryRetrySecs = 10 * 60;

} // namespace portfolio_summary_detail

void PortfolioService::load_summary(const QString& portfolio_id) {
    // Check cache first (P11)
    {
        QMutexLocker lock(&cache_mutex_);
        const auto it = summary_cache_.constFind(portfolio_id);
        if (it != summary_cache_.constEnd() && QDateTime::currentSecsSinceEpoch() - it->timestamp < kCacheTtlSec) {
            const auto summary = it->summary;
            lock.unlock(); // a listener may ask for another portfolio
            emit summary_loaded(summary);
            return;
        }
    }

    auto portfolio_r = PortfolioRepository::instance().get_portfolio(portfolio_id);
    // The raw driver message goes to the log; listeners get the translated text.
    if (portfolio_r.is_err()) {
        const QString raw = QString::fromStdString(portfolio_r.error());
        LOG_ERROR("PortfolioSvc", logf("Portfolio summary failed: the portfolio could not be read",
                                       {{"portfolio", portfolio_id}, {"error", raw.left(300)}}));
        emit summary_error(portfolio_id, storage_failure_text(tr("This portfolio could not be read."), raw));
        return;
    }

    auto assets_r = PortfolioRepository::instance().get_assets(portfolio_id);
    if (assets_r.is_err()) {
        const QString raw = QString::fromStdString(assets_r.error());
        LOG_ERROR("PortfolioSvc", logf("Portfolio summary failed: the holdings could not be read",
                                       {{"portfolio", portfolio_id}, {"error", raw.left(300)}}));
        emit summary_error(portfolio_id, storage_failure_text(tr("The holdings of this portfolio could not be read."), raw));
        return;
    }

    // Routing decision: broker-first when the portfolio is linked to a connected broker
    // account (broker_account_id non-empty + creds present + broker exposes get_quotes).
    // The market-data service prices everything else. No positions: still value the cash /
    // ledger totals (a cash-only book is a book).
    const SummaryJob job{portfolio_id, assets_r.value(), portfolio_r.value(), ledger_revision_.value(portfolio_id), {}};
    if (job.assets.isEmpty() || !try_broker_quotes(job))
        complete_quotes(job);
}

void PortfolioService::refresh_summary(const QString& portfolio_id) {
    invalidate_cache(portfolio_id);
    load_summary(portfolio_id);
}

bool PortfolioService::restart_if_outdated(const SummaryJob& job) {
    if (ledger_revision_.value(job.portfolio_id) == job.revision)
        return false;
    load_summary(job.portfolio_id);
    return true;
}

void PortfolioService::complete_quotes(const SummaryJob& job) {
    QStringList unpriced;
    for (const auto& a : job.assets)
        if (!(job.quotes.value(a.symbol).price > 0) && !unpriced.contains(a.symbol))
            unpriced.append(a.symbol);
    if (unpriced.isEmpty()) {
        finalize_summary(job);
        return;
    }
    QPointer<PortfolioService> self = this;
    MarketDataService::instance().fetch_quotes(unpriced, [self, job](bool ok, QVector<QuoteData> quotes) {
        if (!self)
            return;
        SummaryJob priced = job;
        if (ok)
            for (const auto& q : quotes)
                priced.quotes.insert(q.symbol, q);
        self->finalize_summary(priced);
    });
}

bool PortfolioService::try_broker_quotes(const SummaryJob& job) {
    const portfolio::Portfolio& portfolio = job.portfolio;
    const QString& portfolio_id = job.portfolio_id;
    if (portfolio.broker_account_id.isEmpty())
        return false; // unlinked portfolio — yfinance owns it.

    // Resolve broker + creds. Any of these missing → fall back silently.
    auto& acct_mgr = trading::AccountManager::instance();
    const auto account = acct_mgr.get_account(portfolio.broker_account_id);
    if (account.account_id.isEmpty() || account.broker_id.isEmpty()) {
        LOG_WARN("PortfolioSvc", QString("broker_account_id %1 not found — falling back to yfinance for %2")
                                     .arg(portfolio.broker_account_id, portfolio_id));
        return false;
    }

    auto* broker = trading::BrokerRegistry::instance().get(account.broker_id);
    if (!broker) {
        LOG_WARN("PortfolioSvc", QString("broker '%1' not registered — falling back to yfinance for %2")
                                     .arg(account.broker_id, portfolio_id));
        return false;
    }

    const auto creds = acct_mgr.load_credentials(portfolio.broker_account_id);
    if (creds.access_token.isEmpty()) {
        LOG_WARN("PortfolioSvc", QString("broker account %1 has no access_token — falling back to yfinance for %2")
                                     .arg(portfolio.broker_account_id, portfolio_id));
        return false;
    }

    // Build the broker-native key list. Each asset stores broker_symbol +
    // exchange (populated at import time). Assets without a broker pair — those
    // slipped in before the v022 link or are non-broker rows mixed into a
    // broker-linked portfolio — are priced by the market-data service.
    QVector<QString> broker_keys;
    broker_keys.reserve(job.assets.size());
    for (const auto& a : job.assets)
        if (!a.broker_symbol.isEmpty() && !a.exchange.isEmpty())
            broker_keys.append(a.exchange + ":" + a.broker_symbol);
    if (broker_keys.isEmpty()) {
        // Linked portfolio but no asset has a broker pair — nothing to fetch
        // via broker. Fall back to yfinance so the portfolio still renders.
        LOG_WARN("PortfolioSvc",
                 QString("broker-linked portfolio %1 has no broker_symbol/exchange on any asset — yfinance fallback")
                     .arg(portfolio_id));
        return false;
    }

    // BrokerHttp::execute blocks on QEventLoop (memory: project_broker_http_blocking).
    // Wrap the broker call in QtConcurrent::run so the UI thread stays responsive.
    // P8: capture a QPointer; result is posted back via QMetaObject::invokeMethod.
    // The QFuture return value is intentionally discarded — we don't need to
    // wait or cancel; lifetime is governed by the captured QPointer guards.
    QPointer<PortfolioService> self = this;
    (void)QtConcurrent::run([self, job, broker, creds, broker_keys]() {
        const auto resp = broker->get_quotes(creds, broker_keys);

        // Hop back to the UI thread (the one that owns *self) before touching
        // any shared state — finalize_summary writes to the cache mutex and
        // emits a signal that drives UI updates.
        QMetaObject::invokeMethod(
            self,
            [self, job, resp, asked = broker_keys.size()]() {
                if (!self)
                    return;
                SummaryJob priced = job;
                if (resp.success && resp.data.has_value()) {
                    for (const auto& bq : resp.data.value()) {
                        if (!(bq.ltp > 0))
                            continue;
                        for (const QString& symbol : portfolio::quoted_holdings(job.assets, bq.symbol, bq.exchange))
                            priced.quotes.insert(symbol, portfolio::broker_quote_data(bq, symbol));
                    }
                    LOG_DEBUG("PortfolioSvc", QString("Broker quotes: %1 of %2 for portfolio %3")
                                                  .arg(priced.quotes.size())
                                                  .arg(asked)
                                                  .arg(job.portfolio_id));
                } else {
                    // The portfolio stays linked; the next refresh asks the broker again.
                    LOG_WARN("PortfolioSvc", QString("broker get_quotes failed for %1: %2 — falling back to yfinance")
                                                 .arg(job.portfolio_id, resp.error.left(200)));
                }
                // Whatever the broker did not price, the market-data service does.
                self->complete_quotes(priced);
            },
            Qt::QueuedConnection);
    });

    return true; // broker path was taken
}

// ── FX history for trade-date cost in the base currency ───────────────────────

std::optional<double> PortfolioService::historical_fx(const QString& ccy, const QString& base, const QDate& date) const {
    const QString c = core::market::major_currency(ccy);
    const QString b = core::market::major_currency(base);
    if (c == b)
        return 1.0;
    const auto it = fx_history_.constFind(c + QLatin1Char('>') + b);
    return it == fx_history_.constEnd() ? std::nullopt : portfolio::fx_rate_on(*it, date);
}

void PortfolioService::request_fx_history(const QHash<QString, portfolio::FxSpan>& needs, const QString& base) {
    const QDate today = QDate::currentDate();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = needs.constBegin(); it != needs.constEnd(); ++it) {
        const QString key = it.key() + QLatin1Char('>') + base;
        const portfolio::FxHistorySeries have = fx_history_.value(key);
        if (fx_history_requested_.contains(key) || portfolio::fx_series_covers(have, *it, today) ||
            (have.retry_at.isValid() && now < have.retry_at))
            continue;
        fx_history_requested_.insert(key);
        const QDate from = have.from.isValid() ? std::min(have.from, it->from) : it->from;
        QPointer<PortfolioService> self = this;
        FxRateService::instance().historical_rates(
            it.key(), base, from.addDays(-7), today,
            [self, key, from, today](bool ok, const QMap<QDate, double>& rates, const QString& error) {
                if (!self)
                    return;
                self->fx_history_requested_.remove(key);
                if (ok && !rates.isEmpty()) {
                    self->fx_history_.insert(key, {rates, from, today, {}});
                } else {
                    // Rates loaded before stay in use; the trade-date FX of the other rows stays
                    // unknown (fx_pnl absent), never invented, until a later summary asks again.
                    self->fx_history_[key].retry_at =
                        QDateTime::currentDateTimeUtc().addSecs(portfolio_summary_detail::kFxHistoryRetrySecs);
                    LOG_WARN("PortfolioSvc", QString("FX history %1 unavailable: %2").arg(key, error.left(200)));
                }
                QTimer::singleShot(200, self, [self]() {
                    if (!self)
                        return;
                    self->revalue_pending(/*history_arrived=*/true);
                    emit self->fx_history_loaded();
                });
            });
    }
}

void PortfolioService::finalize_summary(const SummaryJob& job) {
    if (restart_if_outdated(job))
        return;
    // Quote currencies tell the ledger which currency its legacy (currency-less) rows were in.
    QHash<QString, QString> quote_ccy;
    for (auto it = job.quotes.constBegin(); it != job.quotes.constEnd(); ++it)
        if (!it->currency.isEmpty())
            quote_ccy.insert(it.key().toUpper(), it->currency);
    // Thread-safe snapshot (the FX-history lookup copies the cache).
    const portfolio::LedgerOptions opt = ledger_options(job.portfolio, quote_ccy);

    // Reading the whole ledger and replaying it ran on the GUI thread on every
    // refresh (each quote tick, FX leg, demo / import burst), stalling the UI for
    // large books: read + replay on a worker, value and emit back on this thread.
    // A newer request for the same portfolio supersedes one still running.
    const quint64 seq = ++summary_seq_[job.portfolio_id];
    QPointer<PortfolioService> self = this;
    (void)QtConcurrent::run([self, job, opt, seq]() {
        auto txns = std::make_shared<QVector<portfolio::Transaction>>();
        if (auto r = PortfolioRepository::instance().get_transactions(job.portfolio_id, /*limit=*/1000000); r.is_ok())
            *txns = r.value();
        auto ledger = std::make_shared<portfolio::LedgerResult>(portfolio::replay_ledger(*txns, opt));
        QMetaObject::invokeMethod(
            self,
            [self, job, opt, seq, txns, ledger]() {
                if (!self || self->summary_seq_.value(job.portfolio_id) != seq)
                    return; // superseded by a newer refresh
                if (!self->restart_if_outdated(job)) // the ledger may be newer than the holdings
                    self->finish_summary(job, opt, *txns, *ledger);
            },
            Qt::QueuedConnection);
    });
}

void PortfolioService::finish_summary(const SummaryJob& job, const portfolio::LedgerOptions& opt,
                                      const QVector<portfolio::Transaction>& txns,
                                      const portfolio::LedgerResult& ledger) {
    auto& repo = PortfolioRepository::instance();
    const portfolio::Portfolio& portfolio = job.portfolio;
    const QString& portfolio_id = job.portfolio_id;
    const QString base = portfolio::base_currency_of(portfolio);

    // Rows in a foreign currency without their own trade FX need the daily history.
    const auto fx_needs = portfolio::fx_history_needs(txns, opt);
    request_fx_history(fx_needs, base);

    portfolio::ValuationInputs in;
    in.portfolio = portfolio;
    in.assets = job.assets;
    in.quotes = job.quotes;
    in.ledger = &ledger;
    in.cost_fx_basis = cost_fx_basis();
    auto& fx = FxRateService::instance();
    // The quotes behind each conversion are kept: a rate older than the user's "FX stale
    // after" setting is still used (never dropped or replaced by 1.0) but named in the
    // summary, so the views can mark the converted totals approximate and date the rate.
    QHash<QString, FxQuote> used_fx;
    in.spot_fx = [&fx, &used_fx, base](const QString& ccy) -> std::optional<double> {
        const auto q = fx.quote(ccy, base);
        if (!q)
            return std::nullopt;
        used_fx.insert(ccy, *q);
        return q->rate;
    };
    in.sector_for = [](const QString& s) { return SectorResolver::instance().sector_for(s); };
    portfolio::PortfolioSummary summary = portfolio::value_portfolio(in);
    in.spot_fx = nullptr; // captured locals end here
    for (auto it = used_fx.constBegin(); it != used_fx.constEnd(); ++it) {
        if (!it->stale)
            continue;
        summary.fx_stale.append(it.key());
        if (it->as_of.isValid() && (!summary.fx_stale_as_of.isValid() || it->as_of < summary.fx_stale_as_of))
            summary.fx_stale_as_of = it->as_of;
    }
    summary.fx_stale.sort();

    // Subscribe every leg this book needs (kept fresh by the hub from then on).
    const QStringList ccys = portfolio::valuation_currencies(in);
    if (!ccys.isEmpty())
        fx.ensure_currencies(ccys, base);
    bool history_pending = false;
    for (auto it = fx_needs.constBegin(); it != fx_needs.constEnd(); ++it)
        history_pending = history_pending || fx_history_requested_.contains(it.key() + QLatin1Char('>') + base);
    QStringList waiting_spot;
    for (const QString& c : ccys)
        if (!fx.rate(c, base).has_value())
            waiting_spot.append(c);
    if (!waiting_spot.isEmpty() || history_pending)
        fx_pending_.insert(portfolio_id, {job, waiting_spot, history_pending});
    else
        fx_pending_.remove(portfolio_id);

    {
        const RiskFree rf = risk_free_for(portfolio);
        rf_rate_ = rf.rate;
        rf_source_ = rf.source;
    }

    // An incomplete book (a holding without a quote or an FX rate) is shown, but it
    // is neither cached nor snapshotted: its total is not the book's NAV, and
    // save_snapshot() is INSERT OR REPLACE keyed by day — a partial total would
    // overwrite the real NAV and put a fake jump into every return statistic.
    if (!summary.complete) {
        LOG_WARN("PortfolioSvc", QString("Summary for %1 incomplete (%2 of %3 valued; unpriced: %4; no FX: %5) — "
                                         "not cached or snapshotted")
                                     .arg(portfolio_id)
                                     .arg(summary.valued_positions)
                                     .arg(summary.total_positions)
                                     .arg(summary.unpriced.join(QLatin1Char(',')).left(200),
                                          summary.fx_missing.join(QLatin1Char(',')).left(200)));
        emit summary_loaded(summary);
        ensure_history(portfolio_id); // rebuilt from daily closes, not from these quotes
        return;
    }

    {
        QMutexLocker lock(&cache_mutex_);
        summary_cache_[portfolio_id] = {summary, QDateTime::currentSecsSinceEpoch()};
    }

    if (!job.assets.isEmpty() || (portfolio.track_cash && !summary.cash_balances.isEmpty())) {
        // Snapshot under the session date the prices belong to (the quotes' own
        // market date) — the NAV replay writes exchange dates too, so a late-evening
        // refresh no longer files today's prices under tomorrow's local date. Broker
        // quotes carry none: theirs is the session of the portfolio's calendar.
        QDate day = QDate::fromString(summary.as_of, Qt::ISODate);
        if (!day.isValid()) {
            const auto legs = parse_benchmark(benchmark_for(portfolio));
            day = portfolio_summary_detail::latest_session(
                core::market::venue_for_symbol(legs.isEmpty() ? QStringLiteral("SPY") : legs.first().first),
                QDateTime::currentDateTimeUtc());
        }
        const QString snap_date = day.toString(Qt::ISODate);
        note_history_basis(portfolio);
        // Saved quotes (the source could not be asked) may be from the middle of a session that is over:
        // the row of that day is better than they are.
        const bool saved_quotes =
            std::any_of(job.quotes.cbegin(), job.quotes.cend(), [](const QuoteData& q) { return q.stale; });
        if (day.isValid() && !saved_quotes && portfolio::nav_storable(txns, day, history_state(portfolio_id))) {
            const double cost = summary.recorded_cost_basis + (summary.cash_in_nav ? summary.cash_value : 0.0);
            const double pnl = summary.total_market_value - cost;
            const double pnl_pct = cost > 0 ? pnl / cost * 100.0 : 0.0;
            if (repo.save_snapshot(portfolio_id, summary.total_market_value, cost, pnl, pnl_pct, snap_date).is_ok())
                summary.snapshot_date = snap_date;
        }
        if (day.isValid() && !saved_quotes)
            record_custom_index_values(summary, txns, snap_date);
    }

    emit summary_loaded(summary);
    ensure_history(portfolio_id);
}

// ── Custom indices ───────────────────────────────────────────────────────────

void PortfolioService::record_custom_index_values(const portfolio::PortfolioSummary& summary,
                                                  const QVector<portfolio::Transaction>& ledger, const QString& day) {
    if (summary.holdings.isEmpty() || !summary.complete)
        return;
    auto& repo = CustomIndexRepository::instance();
    const auto indices = repo.list_all();
    if (indices.is_err())
        return;
    // Prices in `summary` describe THIS portfolio only — an index built on a
    // different one would be scored against the wrong prices.
    QVector<fincept::CustomIndex> own = indices.value();
    own.removeIf([&summary](const fincept::CustomIndex& idx) { return idx.portfolio_id != summary.portfolio.id; });
    if (own.isEmpty())
        return;
    const auto splits = portfolio::all_splits(history_state(summary.portfolio.id).market_splits, ledger);
    if (history_unreadable_.contains(summary.portfolio.id))
        return; // which splits there were is not known this session

    QHash<QString, double> prices;
    for (const auto& h : summary.holdings)
        if (h.priced && std::isfinite(h.current_price) && h.current_price > 0)
            prices.insert(h.symbol, h.current_price);

    for (auto& idx : own) {
        const QDate created = QDate::fromString(idx.created_at.left(10), Qt::ISODate);
        QDate wrong_from;
        bool changed = false;
        for (auto& c : idx.constituents) {
            const QStringList now = portfolio::splits_since(splits, c.symbol, created);
            const QDate from = portfolio::levels_wrong_from(c.splits, now);
            if (from.isValid() && (!wrong_from.isValid() || from < wrong_from))
                wrong_from = from;
            changed = changed || c.splits != now;
            c.splits = now;
        }
        if (wrong_from.isValid() && repo.remove_values(idx.id, wrong_from.toString(Qt::ISODate)).is_err())
            continue; // the next refresh tries again
        if (changed && repo.update_constituents(idx.id, idx.constituents).is_err())
            continue;
        const double level = portfolio::custom_index_level(idx, prices);
        if (std::isfinite(level) && level > 0.0)
            repo.save_value(idx.id, day, level);
    }
}

} // namespace fincept::services
