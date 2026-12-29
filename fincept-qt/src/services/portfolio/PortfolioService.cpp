// src/services/portfolio/PortfolioService.cpp
//
// Core: singleton, portfolio CRUD (load/create/delete/settings), ledger writes
// (every transaction type, with fees / taxes / currency / trade FX), position
// reconciliation, dividends, ledger replay, allocation, invalidate_cache.
// Split concerns:
//   - PortfolioService_Summary.cpp      — load/build/finalize summary (FX valuation)
//   - PortfolioService_Metrics.cpp      — market analytics, metrics, NAV history replay
//   - PortfolioService_ImportExport.cpp — CSV/JSON round-trip
// Pure logic lives in PortfolioLots / PortfolioValuation / PortfolioPerformance /
// PortfolioAllocation (unit-testable, no service state).
#include "services/portfolio/PortfolioService.h"

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketProfile.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "services/markets/FxRateService.h"
#include "services/portfolio/PortfolioValuation.h"
#include "services/sectors/SectorResolver.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/repositories/SettingsRepository.h"

#include <QDate>
#include <QDateTime>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services {

namespace portfolio_service_detail {

constexpr const char* kCostFxBasisKey = "portfolio.cost_fx_basis"; // one choice for every portfolio

/// Trade dates arrive as "YYYY-MM-DD" (dialogs, imports) or as a full ISO
/// date-time (legacy rows). Empty means "now".
QString normalise_trade_date(const QString& date) {
    const QString d = date.trimmed();
    if (d.isEmpty())
        return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    return d;
}

bool positive_finite(double v) {
    return std::isfinite(v) && v > 0.0;
}

/// Quantity tolerance relative to the position size — an absolute 1e-4 used to
/// close a 0.00005 BTC position on any partial sell.
double qty_epsilon(double held) {
    return std::max(1e-9, std::abs(held) * 1e-9);
}

/// Quoted currency of an instrument when nothing better is known.
QString psd_instrument_ccy(const QString& symbol, const QString& base) {
    const QString c = core::market::currency_for_symbol(symbol);
    return c.isEmpty() ? base : c;
}

/// What the open lots cost, in quoted units of `symbol`. Lots paid for in another currency count at
/// today's rate; NaN while that rate is not known.
double psd_quoted_cost(const portfolio::LedgerPosition& p, const QString& symbol) {
    const QString instr = core::market::currency_for_symbol(symbol);
    if (instr.isEmpty())
        return p.cost_local; // the symbol does not tell what it is quoted in: taken as traded
    const QString to = core::market::major_currency(instr);
    double cost = 0;
    for (const auto& lot : p.lots)
        cost += lot.currency == to
                    ? lot.cost_local
                    : lot.cost_local * FxRateService::instance().rate(lot.currency, to).value_or(portfolio::kAbsent);
    return cost * core::market::minor_unit_divisor(instr);
}

} // namespace portfolio_service_detail

namespace psd = portfolio_service_detail;

PortfolioService& PortfolioService::instance() {
    static PortfolioService s;
    return s;
}

PortfolioService::PortfolioService() : QObject(nullptr) {
    // When the SectorResolver lands a fresh sector for a symbol, persist it
    // onto whichever portfolios hold it and invalidate their summary caches
    // so the Sectors tab refreshes on next refresh.
    connect(&SectorResolver::instance(), &SectorResolver::sector_resolved, this,
            [this](QString symbol, QString sector) {
                if (symbol.isEmpty() || sector.isEmpty())
                    return;
                auto& repo = PortfolioRepository::instance();
                auto ports = repo.list_portfolios();
                if (ports.is_err())
                    return;
                for (const auto& p : ports.value()) {
                    auto assets = repo.get_assets(p.id);
                    if (assets.is_err())
                        continue;
                    bool touched = false;
                    for (const auto& a : assets.value()) {
                        if (a.symbol == symbol && a.sector != sector) {
                            repo.set_asset_sector(p.id, symbol, sector);
                            touched = true;
                        }
                    }
                    if (touched) {
                        invalidate_cache(p.id);
                        const bool first = sector_refresh_pending_.isEmpty();
                        sector_refresh_pending_.insert(p.id);
                        if (first) {
                            QTimer::singleShot(400, this, [this]() {
                                const QSet<QString> pending = std::exchange(sector_refresh_pending_, QSet<QString>{});
                                for (const QString& pid : pending)
                                    load_summary(pid);
                            });
                        }
                    }
                }
            });

    // Spot FX legs arrive asynchronously: a summary left incomplete for want of a
    // rate is re-valued from its stored quotes (no new quote fetch) when they land.
    connect(&FxRateService::instance(), &FxRateService::rates_changed, this, [this]() {
        if (fx_pending_.isEmpty() || fx_refresh_scheduled_)
            return;
        fx_refresh_scheduled_ = true;
        QTimer::singleShot(300, this, [this]() {
            fx_refresh_scheduled_ = false;
            revalue_pending(/*history_arrived=*/false);
        });
    });
}

void PortfolioService::revalue_pending(bool history_arrived) {
    // Only books whose missing rate is now known are re-valued: a currency Yahoo never
    // answers must not make every unrelated FX tick rebuild (and re-emit) the summary.
    auto& fx = FxRateService::instance();
    QHash<QString, PendingValuation> ready;
    for (auto it = fx_pending_.begin(); it != fx_pending_.end();) {
        const QString base = portfolio::base_currency_of(it->job.portfolio);
        bool go = history_arrived && it->waiting_history;
        for (const QString& c : it->waiting_spot)
            go = go || fx.rate(c, base).has_value();
        if (go) {
            ready.insert(it.key(), *it);
            it = fx_pending_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& p : std::as_const(ready))
        finalize_summary(p.job);
}

// ── Storage failures ─────────────────────────────────────────────────────────

bool PortfolioService::is_schema_failure(const QString& raw_error) {
    const QString e = raw_error.toLower();
    return e.contains(QLatin1String("no such table")) || e.contains(QLatin1String("no such column")) ||
           e.contains(QLatin1String("has no column named")) || e.contains(QLatin1String("not a database")) ||
           e.contains(QLatin1String("malformed")) || e.contains(QLatin1String("unable to open database")) ||
           e.contains(QLatin1String("database not open")) || e.contains(QLatin1String("driver not loaded"));
}

QString PortfolioService::storage_failure_text(const QString& action, const QString& raw_error) {
    QString why;
    if (is_schema_failure(raw_error))
        why = tr("This profile's database cannot be read by this build of Fincept Terminal: its portfolio tables "
                 "are missing or were created by a different (newer) version. Your data has not been changed. "
                 "Open the profile with the build that created it, or use another profile.");
    else
        why = tr("The local database refused the change, so nothing was saved. If this keeps happening, "
                 "restart the terminal; the technical reason is in the details.");
    return action.isEmpty() ? why : action + QStringLiteral("\n\n") + why;
}

void PortfolioService::fail(const QString& portfolio_id, const QString& message, const QString& details) {
    last_failure_details_ = details;
    emit operation_failed(portfolio_id, message);
    last_failure_details_.clear();
}

void PortfolioService::fail_storage(const QString& portfolio_id, const QString& action, const std::string& raw) {
    const QString details = QString::fromStdString(raw);
    LOG_ERROR("PortfolioSvc", logf("Portfolio storage operation failed",
                                   {{"portfolio", portfolio_id}, {"action", action}, {"error", details.left(300)}}));
    fail(portfolio_id, storage_failure_text(action, details), details);
}

// ── Portfolio CRUD ───────────────────────────────────────────────────────────

void PortfolioService::load_portfolios() {
    auto r = PortfolioRepository::instance().list_portfolios();
    if (r.is_ok()) {
        load_failure_message_.clear();
        load_failure_details_.clear();
        emit portfolios_loaded(r.value());
    } else {
        // Used to be log-only: the screen then offered CREATE / DEMO / IMPORT on a
        // database that cannot hold portfolios, and each failed with a raw SQL string.
        load_failure_details_ = QString::fromStdString(r.error());
        load_failure_message_ = storage_failure_text(tr("Your portfolios could not be loaded."), load_failure_details_);
        LOG_ERROR("PortfolioSvc", "Failed to load portfolios: " + load_failure_details_);
        emit portfolios_load_failed(load_failure_message_, load_failure_details_);
    }
}

void PortfolioService::create_portfolio(const QString& name, const QString& owner, const QString& currency,
                                        const QString& description, const QString& broker_account_id) {
    auto r = PortfolioRepository::instance().create_portfolio(name, owner, currency.trimmed().toUpper(), description,
                                                             broker_account_id);
    if (r.is_ok()) {
        auto p = PortfolioRepository::instance().get_portfolio(r.value());
        if (p.is_ok())
            emit portfolio_created(p.value());
        load_portfolios();
    } else {
        fail_storage({}, tr("Could not create the portfolio \"%1\".").arg(name), r.error());
    }
}

void PortfolioService::delete_portfolio(const QString& id) {
    invalidate_cache(id);
    analytics_cache_.remove(id);
    fx_pending_.remove(id);
    auto r = PortfolioRepository::instance().delete_portfolio(id);
    if (r.is_ok()) {
        // The answer of a history rebuild that is still running finds nothing to write to.
        ++ledger_revision_[id];
        history_running_.remove(id);
        replay_pending_.remove(id);
        history_retry_at_.remove(id);
        history_unreadable_.remove(id);
        history_state_.remove(id);
        tax_rules_.remove(id);
        SettingsRepository::instance().remove(portfolio::history_settings_key(id));
        SettingsRepository::instance().remove(portfolio::tax_rules_key(id));
        emit portfolio_deleted(id);
        load_portfolios();
    } else {
        fail_storage(id, tr("Could not delete the portfolio."), r.error());
    }
}

bool PortfolioService::update_portfolio_settings(const QString& id, const QString& benchmark,
                                                 std::optional<double> risk_free_override, bool track_cash,
                                                 const QString& lot_method, const portfolio::HoldingRule& long_term) {
    const QString spec = benchmark.trimmed();
    if (!spec.isEmpty() && parse_benchmark(spec).isEmpty()) {
        emit operation_failed(id, core::market::with_home_symbols(
                                      tr("Benchmark must be a symbol (SPY) or a blend such as SPY:60,AGG:40.")));
        return false;
    }
    if (risk_free_override && (!std::isfinite(*risk_free_override) || *risk_free_override <= -0.05 ||
                               *risk_free_override >= 1.0)) {
        emit operation_failed(id, tr("Risk-free rate must be an annual fraction between -0.05 and 1 (0.035 = 3.5 %)."));
        return false;
    }
    const QString method = portfolio::lot_method_key(portfolio::lot_method_from_key(lot_method));
    if (!long_term.valid()) {
        emit operation_failed(id, tr("The long-term holding period must be at least 1 day or month."));
        return false;
    }
    // The column keeps the rule in days for earlier versions of the terminal, as near as days can.
    constexpr int kNever = 36500;
    const int in_days = long_term.unit == portfolio::HoldingRule::Unit::Months
                            ? std::min(kNever, long_term.count * 365 / 12)
                        : long_term.unit == portfolio::HoldingRule::Unit::Days ? long_term.count
                                                                               : kNever;
    portfolio::TaxRules rules = tax_rules(id);
    rules.long_term = long_term;
    rules.long_term_chosen = true;
    if (!save_tax_rules(id, rules))
        return false;
    auto r = PortfolioRepository::instance().update_portfolio_settings(id, spec, risk_free_override, track_cash, method,
                                                                       in_days);
    if (r.is_err()) {
        fail_storage(id, tr("Could not save the settings."), r.error());
        return false;
    }
    invalidate_cache(id);
    analytics_cache_.remove(id);
    ++ledger_revision_[id]; // a summary still waiting for its quotes was started under the old settings
    // Cash tracking changes which rows are flows and what a stored NAV means: replay history.
    if (auto p = PortfolioRepository::instance().get_portfolio(id); p.is_ok())
        note_history_basis(p.value());
    schedule_history_replay(id);
    emit portfolio_settings_changed(id);
    load_portfolios();
    return true;
}

portfolio::CostFxBasis PortfolioService::cost_fx_basis() {
    const auto r = SettingsRepository::instance().get(psd::kCostFxBasisKey);
    return r.is_ok() ? portfolio::cost_fx_basis_from_string(r.value()) : portfolio::CostFxBasis::PurchaseDate;
}

bool PortfolioService::set_cost_fx_basis(const QString& portfolio_id, portfolio::CostFxBasis basis) {
    auto r = SettingsRepository::instance().set(psd::kCostFxBasisKey, portfolio::cost_fx_basis_to_string(basis),
                                                "portfolio");
    if (r.is_err()) {
        fail_storage(portfolio_id, tr("Could not save the settings."), r.error());
        return false;
    }
    {
        QMutexLocker lock(&cache_mutex_);
        summary_cache_.clear();
    }
    if (auto all = PortfolioRepository::instance().list_portfolios(); all.is_ok())
        for (const auto& p : all.value())
            emit portfolio_settings_changed(p.id);
    return true;
}

// ── Ledger writes ────────────────────────────────────────────────────────────

bool PortfolioService::add_asset(const QString& portfolio_id, const QString& symbol, double qty, double price,
                                 const QString& date, const QString& broker_symbol, const QString& exchange) {
    portfolio::Transaction t;
    t.portfolio_id = portfolio_id;
    t.symbol = symbol;
    t.transaction_type = portfolio::txn::kBuy;
    t.quantity = qty;
    t.price = price;
    t.transaction_date = date;
    return record_transaction(t, broker_symbol, exchange);
}

bool PortfolioService::sell_asset(const QString& portfolio_id, const QString& symbol, double qty, double price,
                                  const QString& date) {
    portfolio::Transaction t;
    t.portfolio_id = portfolio_id;
    t.symbol = symbol;
    t.transaction_type = portfolio::txn::kSell;
    t.quantity = qty;
    t.price = price;
    t.transaction_date = date;
    return record_transaction(t);
}

bool PortfolioService::record_split(const QString& portfolio_id, const QString& symbol, double factor,
                                    const QString& date, const QString& notes) {
    portfolio::Transaction t;
    t.portfolio_id = portfolio_id;
    t.symbol = symbol;
    t.transaction_type = portfolio::txn::kSplit;
    t.quantity = factor;
    t.price = 0;
    t.transaction_date = date;
    t.notes = notes;
    return record_transaction(t);
}

bool PortfolioService::record_transaction(const portfolio::Transaction& in, const QString& broker_symbol,
                                          const QString& exchange) {
    namespace tx = portfolio::txn;
    portfolio::Transaction t = in;
    const QString pid = t.portfolio_id;
    const QString type = t.transaction_type.trimmed().toUpper();
    t.transaction_type = type;
    t.symbol = t.symbol.trimmed().toUpper();
    t.currency = t.currency.trimmed();
    t.transaction_date = psd::normalise_trade_date(t.transaction_date);
    const QString type_label = type.isEmpty() ? tr("Transaction") : type;

    auto reject = [this, &pid](const QString& why) {
        fail(pid, why);
        return false;
    };
    auto storage_reject = [this, &pid](const QString& action, const std::string& raw) {
        fail_storage(pid, action, raw);
        return false;
    };
    if (pid.isEmpty())
        return reject(tr("No portfolio selected."));
    if (!tx::is_valid_type(type))
        return reject(tr("Unknown transaction type '%1'.").arg(t.transaction_type));
    if (!std::isfinite(t.fees) || t.fees < 0 || !std::isfinite(t.taxes) || t.taxes < 0)
        return reject(tr("%1 rejected: fees and taxes must be 0 or more.").arg(type_label));
    if (!std::isfinite(t.fx_rate) || t.fx_rate < 0)
        return reject(tr("%1 rejected: the FX rate must be greater than 0 (or 0 = not recorded).").arg(type_label));
    if (!t.currency.isEmpty() &&
        (core::market::major_currency(t.currency).size() != 3 ||
         !std::all_of(t.currency.begin(), t.currency.end(), [](QChar c) { return c.isLetter(); })))
        return reject(tr("%1 rejected: '%2' is not a currency code.").arg(type_label, t.currency));
    const QDate d = portfolio::ledger_row_date(t);
    if (!d.isValid())
        return reject(tr("%1 rejected: the date must be YYYY-MM-DD.").arg(type_label));
    if (d > QDate::currentDate().addDays(1))
        return reject(tr("%1 rejected: the date is in the future.").arg(type_label));

    const bool position_row = type == tx::kBuy || type == tx::kSell || type == tx::kSplit;
    if (tx::is_cash_only(type)) {
        if (!psd::positive_finite(t.quantity))
            return reject(tr("%1 rejected: the amount must be greater than 0.").arg(type_label));
        if (!(std::isfinite(t.price) && t.price > 0))
            t.price = 1.0;
    } else if (t.symbol.isEmpty()) {
        return reject(tr("%1 rejected: a symbol is required.").arg(type_label));
    } else if (type == tx::kBuy || type == tx::kSell) {
        if (!psd::positive_finite(t.quantity) || !psd::positive_finite(t.price))
            return reject(tr("%1 rejected: a quantity > 0 and a price > 0 are required.").arg(type_label));
    } else if (type == tx::kSplit) {
        if (!psd::positive_finite(t.quantity) || std::abs(t.quantity - 1.0) < 1e-12)
            return reject(tr("SPLIT rejected: the factor (new units per old unit) must be > 0 and not 1."));
        t.price = 0;
    } else if (type == tx::kDividend) {
        if (!psd::positive_finite(t.price))
            return reject(tr("Dividend rejected: the amount per share must be greater than 0."));
    }

    auto& repo = PortfolioRepository::instance();
    auto before_r = repo.get_transactions(pid, /*limit=*/1000000);
    if (before_r.is_err())
        return storage_reject(tr("Could not read the ledger to record the %1.").arg(type_label), before_r.error());
    const QVector<portfolio::Transaction> before = before_r.value();

    // DIVIDEND without a quantity: the units held at the start of the ex-date.
    if (type == tx::kDividend && !(t.quantity > 0)) {
        const double q = portfolio::quantity_held_before(before, t.symbol, d);
        if (!(q > 0))
            return reject(tr("Dividend rejected: the ledger shows no %1 held before %2 — enter the quantity.")
                              .arg(t.symbol, d.toString(Qt::ISODate)));
        t.quantity = q;
    }

    // SELL: refuse an over-sell against the stored position.
    double held = 0;
    bool have_asset = false;
    if (position_row) {
        auto assets_r = repo.get_assets(pid);
        if (assets_r.is_err())
            return storage_reject(tr("Could not read the portfolio to record the %1.").arg(type_label),
                                  assets_r.error());
        for (const auto& a : assets_r.value()) {
            if (a.symbol == t.symbol) {
                held = a.quantity;
                have_asset = true;
                break;
            }
        }
        if (type == tx::kSell) {
            if (!have_asset)
                return reject(tr("SELL rejected: %1 is not held in this portfolio.").arg(t.symbol));
            if (t.quantity > held + psd::qty_epsilon(held))
                return reject(tr("SELL rejected: cannot sell %1 %2 — only %3 held.")
                                  .arg(QString::number(t.quantity, 'g', 12), t.symbol, QString::number(held, 'g', 12)));
            t.quantity = std::min(t.quantity, held);
        }
        if (type == tx::kSplit && !have_asset)
            return reject(tr("SPLIT rejected: %1 is not held in this portfolio.").arg(t.symbol));
        // Enough units today does not mean that they were there on the date of the row, or that
        // a later sale can spare them.
        portfolio::Transaction entered = t;
        entered.id = QStringLiteral("new");
        entered.created_at = QStringLiteral("9999"); // after everything entered so far
        const QString why =
            uncovered_sale_text(t.symbol, held, before, before + QVector<portfolio::Transaction>{entered});
        if (!why.isEmpty())
            return reject(tr("%1 rejected: %2").arg(type_label, why));
    }

    // The row and the position it changes are stored together or not at all.
    const auto stored = repo.atomically([&]() -> Result<void> {
        auto ins = repo.add_transaction(t);
        if (ins.is_err())
            return Result<void>::err(ins.error());
        t.id = ins.value();
        if (!position_row)
            return Result<void>::ok();
        QHash<QString, AssetHint> hints;
        hints.insert(t.symbol, AssetHint{broker_symbol, exchange, {}});
        return reconcile_positions(pid, {t.symbol}, before, hints);
    });
    if (stored.is_err())
        return storage_reject(t.symbol.isEmpty() ? tr("Could not record the %1.").arg(type_label)
                                                 : tr("Could not record the %1 of %2.").arg(type_label, t.symbol),
                              stored.error());

    invalidate_cache(pid);
    note_ledger_change(pid, nullptr, &t);
    if (type == tx::kBuy)
        emit asset_added(pid);
    else if (type == tx::kSell)
        emit asset_sold(pid);
    else
        load_transactions(pid, 50);
    emit ledger_changed(pid);
    return true;
}

void PortfolioService::schedule_history_replay(const QString& portfolio_id) {
    if (portfolio_id.isEmpty())
        return;
    const bool first = replay_pending_.isEmpty();
    replay_pending_.insert(portfolio_id);
    if (!first)
        return;
    QTimer::singleShot(500, this, [this]() {
        const QSet<QString> pending = std::exchange(replay_pending_, QSet<QString>{});
        for (const QString& pid : pending)
            ensure_history(pid);
    });
}

QStringList PortfolioService::held_symbols() {
    QStringList out;
    auto& repo = PortfolioRepository::instance();
    auto ports = repo.list_portfolios();
    if (ports.is_err())
        return out;
    for (const auto& p : ports.value()) {
        auto assets = repo.get_assets(p.id);
        if (assets.is_err())
            continue;
        for (const auto& a : assets.value()) {
            if (!a.symbol.isEmpty() && a.quantity > 0 && !out.contains(a.symbol))
                out.append(a.symbol);
        }
    }
    return out;
}

// ── Transactions ─────────────────────────────────────────────────────────────

void PortfolioService::load_transactions(const QString& portfolio_id, int limit) {
    auto r = PortfolioRepository::instance().get_transactions(portfolio_id, limit);
    if (r.is_ok()) {
        emit transactions_loaded(r.value());
    } else {
        LOG_ERROR("PortfolioSvc", "Failed to load transactions: " + QString::fromStdString(r.error()));
    }
}

QVector<portfolio::Transaction> PortfolioService::ledger(const QString& portfolio_id) const {
    auto r = PortfolioRepository::instance().get_transactions(portfolio_id, /*limit=*/1000000);
    return r.is_ok() ? r.value() : QVector<portfolio::Transaction>{};
}

portfolio::TaxRules PortfolioService::tax_rules_of(const portfolio::Portfolio& p) {
    auto it = tax_rules_.constFind(p.id);
    if (it == tax_rules_.constEnd()) {
        auto stored = SettingsRepository::instance().get(portfolio::tax_rules_key(p.id));
        if (stored.is_err())
            return with_home_tax_rules(portfolio::tax_rules_from_json({}, p.long_term_days));
        it = tax_rules_.insert(p.id, portfolio::tax_rules_from_json(stored.value(), p.long_term_days));
    }
    return with_home_tax_rules(*it);
}

portfolio::TaxRules PortfolioService::with_home_tax_rules(portfolio::TaxRules rules) {
    const auto& home = core::market::MarketProfileStore::instance().current();
    // The US rules are the built-in ones; India keeps them too until its user picks another year.
    if (home.country.isEmpty() || home.country == QLatin1String("US") || home.country == QLatin1String("IN"))
        return rules;
    if (!rules.year_chosen) {
        rules.start_month = home.tax_year_month;
        rules.start_day = home.tax_year_day;
    }
    if (!rules.long_term_chosen)
        rules.long_term = home.long_term_months > 0
                              ? portfolio::HoldingRule{portfolio::HoldingRule::Unit::Months, home.long_term_months}
                              : portfolio::HoldingRule{portfolio::HoldingRule::Unit::None, 0};
    return rules;
}

portfolio::TaxRules PortfolioService::tax_rules(const QString& portfolio_id) {
    auto p = PortfolioRepository::instance().get_portfolio(portfolio_id);
    return p.is_ok() ? tax_rules_of(p.value()) : portfolio::TaxRules{};
}

bool PortfolioService::save_tax_rules(const QString& portfolio_id, const portfolio::TaxRules& rules) {
    auto r = SettingsRepository::instance().set(portfolio::tax_rules_key(portfolio_id),
                                                portfolio::tax_rules_to_json(rules), "portfolio");
    if (r.is_err()) {
        fail_storage(portfolio_id, tr("Could not save the tax rules."), r.error());
        return false;
    }
    tax_rules_.insert(portfolio_id, rules);
    return true;
}

void PortfolioService::set_tax_year_start(const QString& portfolio_id, int month, int day) {
    if (!QDate(2001, month, day).isValid())
        return;
    portfolio::TaxRules rules = tax_rules(portfolio_id);
    rules.start_month = month;
    rules.start_day = day;
    rules.year_chosen = true;
    save_tax_rules(portfolio_id, rules);
}

QSet<QString> PortfolioService::undated_purchases(const QString& portfolio_id) {
    const QStringList ids = history_state(portfolio_id).in_kind;
    return QSet<QString>(ids.begin(), ids.end());
}

portfolio::LedgerOptions PortfolioService::ledger_options(const portfolio::Portfolio& p,
                                                          const QHash<QString, QString>& quote_ccy) {
    portfolio::LedgerOptions opt;
    opt.method = portfolio::lot_method_from_key(p.lot_method);
    opt.long_term = tax_rules_of(p).long_term;
    opt.undated_lots = undated_purchases(p.id);
    opt.base_currency = portfolio::base_currency_of(p);
    opt.track_cash = p.track_cash;
    const QString base = opt.base_currency;
    opt.instrument_currency = [quote_ccy, base](const QString& symbol) {
        const QString q = quote_ccy.value(symbol.trimmed().toUpper());
        return q.isEmpty() ? psd::psd_instrument_ccy(symbol, base) : q;
    };
    // Snapshot of the cached daily FX history: the lambda may run on a worker thread.
    QHash<QString, portfolio::FxHistorySeries> hist;
    for (auto it = fx_history_.constBegin(); it != fx_history_.constEnd(); ++it)
        if (it.key().endsWith(QLatin1Char('>') + base))
            hist.insert(it.key().section(QLatin1Char('>'), 0, 0), it.value());
    opt.historical_fx = [hist](const QString& ccy, const QDate& date) -> std::optional<double> {
        const auto it = hist.constFind(ccy);
        return it == hist.constEnd() ? std::nullopt : portfolio::fx_rate_on(*it, date);
    };
    return opt;
}

portfolio::LedgerResult PortfolioService::replay_ledger(const QString& portfolio_id,
                                                        std::optional<portfolio::LotMethod> method,
                                                        std::optional<portfolio::HoldingRule> long_term) {
    auto& repo = PortfolioRepository::instance();
    auto p = repo.get_portfolio(portfolio_id);
    if (p.is_err())
        return {};
    portfolio::LedgerOptions opt = ledger_options(p.value());
    if (method)
        opt.method = *method;
    if (long_term)
        opt.long_term = *long_term;
    auto txns = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (txns.is_err())
        return {};
    return portfolio::replay_ledger(txns.value(), opt);
}

portfolio::CashReview PortfolioService::cash_review(const QString& portfolio_id) {
    return portfolio::review_cash(replay_ledger(portfolio_id).cash_moves);
}

QString PortfolioService::cash_shortfall_note(const QString& portfolio_id) {
    const auto p = PortfolioRepository::instance().get_portfolio(portfolio_id);
    if (p.is_err() || !p.value().track_cash || cash_review(portfolio_id).missing.isEmpty())
        return {};
    return tr(
        "This portfolio tracks cash, and more was spent than its ledger shows coming in. What is missing counts as "
        "borrowed money until it is recorded: Portfolio Settings can add the deposits.");
}

bool PortfolioService::record_missing_deposits(const QString& portfolio_id) {
    auto& repo = PortfolioRepository::instance();
    const auto port = repo.get_portfolio(portfolio_id);
    const auto ledger = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (port.is_err() || ledger.is_err()) {
        fail_storage(portfolio_id, tr("Could not read the ledger to add the deposits."),
                     port.is_err() ? port.error() : ledger.error());
        return false;
    }
    const portfolio::LedgerOptions opt = ledger_options(port.value());
    const auto cash = portfolio::review_cash(portfolio::replay_ledger(ledger.value(), opt).cash_moves);
    if (cash.missing.isEmpty())
        return true;
    LedgerBatch batch;
    batch.rows = portfolio::deposit_rows(cash.missing, opt.base_currency);
    for (auto& t : batch.rows) {
        t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        t.portfolio_id = portfolio_id;
        t.notes = tr("Money for the payments of this day, added in Portfolio Settings");
    }
    portfolio::stamp_entry_order(batch.rows, portfolio::history_stamp(QDateTime::currentDateTimeUtc()));
    const auto stored =
        repo.atomically([&]() -> Result<void> { return store_rows(portfolio_id, batch, ledger.value()); });
    if (stored.is_err()) {
        fail_storage(portfolio_id, tr("Could not add the deposits."), stored.error());
        return false;
    }
    LOG_INFO("PortfolioSvc", QString("%1 missing deposit(s) added to %2").arg(batch.rows.size()).arg(portfolio_id));
    rows_stored(portfolio_id, batch);
    load_transactions(portfolio_id, 50);
    emit ledger_changed(portfolio_id);
    return true;
}

QString PortfolioService::uncovered_sale_text(const QString& symbol, double held,
                                              const QVector<portfolio::Transaction>& before,
                                              const QVector<portfolio::Transaction>& after) {
    // Units held before the ledger's first row are not in it: then it cannot tell what was there.
    const double explained = portfolio::replay_ledger(before, {}).positions.value(symbol).quantity;
    if (std::abs(explained - held) > psd::qty_epsilon(std::max(explained, held)) * 1e3)
        return {};
    const auto sales = portfolio::newly_uncovered_sales(before, after, symbol);
    if (sales.isEmpty())
        return {};
    const auto& s = sales.first();
    return tr("%1 %2 sold on %3 would exceed the %4 held on that date.")
        .arg(QString::number(s.quantity, 'g', 12), s.symbol, s.date.toString(Qt::ISODate),
             QString::number(s.held, 'g', 12));
}

Result<void> PortfolioService::reconcile_positions(const QString& portfolio_id, const QStringList& symbols,
                                                   const QVector<portfolio::Transaction>& before,
                                                   const QHash<QString, AssetHint>& hints) {
    auto& repo = PortfolioRepository::instance();
    auto after_r = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (after_r.is_err())
        return Result<void>::err(after_r.error());
    auto port_r = repo.get_portfolio(portfolio_id);
    if (port_r.is_err())
        return Result<void>::err(port_r.error());
    auto assets_r = repo.get_assets(portfolio_id);
    if (assets_r.is_err())
        return Result<void>::err(assets_r.error());
    const portfolio::Portfolio port = port_r.value();
    const portfolio::LedgerOptions opt = ledger_options(port);
    const auto b_res = portfolio::replay_ledger(before, opt);
    const auto a_res = portfolio::replay_ledger(after_r.value(), opt);

    for (const QString& symbol : symbols) {
        auto b = b_res.positions.value(symbol);
        auto a = a_res.positions.value(symbol);
        const auto asset = std::find_if(assets_r.value().cbegin(), assets_r.value().cend(),
                                        [&symbol](const portfolio::PortfolioAsset& x) { return x.symbol == symbol; });
        const bool have_asset = asset != assets_r.value().cend();
        const double cur_qty = have_asset ? asset->quantity : 0.0, cur_avg = have_asset ? asset->avg_buy_price : 0.0;

        const double paid = a.cost_local;
        b.cost_local = psd::psd_quoted_cost(b, symbol);
        a.cost_local = psd::psd_quoted_cost(a, symbol);
        const auto now = portfolio::position_after({cur_qty, cur_avg}, b, a,
                                                   portfolio::split_product(after_r.value(), symbol) /
                                                       portfolio::split_product(before, symbol));
        const double new_qty = now.quantity;
        double new_avg = now.average;
        if (!(new_avg > 0) && a.quantity > 0 && std::isfinite(paid))
            new_avg = paid / a.quantity; // no rate to the instrument's currency yet: the average as paid
        if (std::abs(new_qty - a.quantity) > psd::qty_epsilon(std::max(new_qty, a.quantity)) * 1e3)
            LOG_WARN("PortfolioSvc", QString("%1: %2 of %3 units held are not in the ledger")
                                         .arg(symbol)
                                         .arg(new_qty - a.quantity)
                                         .arg(new_qty));

        const AssetHint hint = hints.value(symbol);
        auto r = Result<void>::ok();
        if (new_qty <= psd::qty_epsilon(std::max(cur_qty, a.quantity))) {
            if (have_asset)
                r = repo.remove_asset(portfolio_id, symbol);
        } else if (have_asset) {
            r = repo.update_asset(portfolio_id, symbol, new_qty, new_avg);
            if (r.is_ok() && !hint.broker_symbol.isEmpty() &&
                (asset->broker_symbol != hint.broker_symbol || asset->exchange != hint.exchange))
                r = repo.set_asset_broker(portfolio_id, symbol, hint.broker_symbol, hint.exchange);
            if (r.is_ok() && asset->sector.isEmpty() && !hint.sector.isEmpty())
                r = repo.set_asset_sector(portfolio_id, symbol, hint.sector);
        } else {
            auto added = repo.add_asset(portfolio_id, symbol, new_qty, new_avg,
                                        a.first_date.isValid() ? a.first_date.toString(Qt::ISODate) : QString(),
                                        hint.sector, hint.broker_symbol, hint.exchange);
            if (added.is_err())
                r = Result<void>::err(added.error());
        }
        if (r.is_err())
            return r;
    }
    return Result<void>::ok();
}

Result<void> PortfolioService::store_rows(const QString& portfolio_id, const LedgerBatch& batch,
                                          const QVector<portfolio::Transaction>& before) {
    auto r = PortfolioRepository::instance().insert_transactions(batch.rows);
    if (r.is_err())
        return r;
    QStringList symbols;
    for (const auto& t : batch.rows)
        if (!t.symbol.isEmpty() && !symbols.contains(t.symbol) &&
            portfolio::row_moves_nav(t.transaction_type, /*track_cash=*/false))
            symbols.append(t.symbol);
    return reconcile_positions(portfolio_id, symbols, before, batch.hints);
}

void PortfolioService::rows_stored(const QString& portfolio_id, const LedgerBatch& batch) {
    note_rows_added(portfolio_id, batch.rows, batch.in_kind);
    invalidate_cache(portfolio_id);
    analytics_cache_.remove(portfolio_id);
    // The sectors that came with the rows are authoritative; the others are looked up.
    for (auto it = batch.hints.constBegin(); it != batch.hints.constEnd(); ++it)
        if (!it->sector.isEmpty())
            SectorResolver::instance().remember(it.key(), it->sector);
    QStringList unresolved;
    if (auto assets = PortfolioRepository::instance().get_assets(portfolio_id); assets.is_ok())
        for (const auto& a : assets.value())
            if (a.sector.isEmpty())
                unresolved << a.symbol;
    if (!unresolved.isEmpty())
        SectorResolver::instance().prefetch(unresolved);
}

void PortfolioService::ledger_synced(const QString& portfolio_id, const SyncedRows& rows) {
    if (auto p = PortfolioRepository::instance().get_portfolio(portfolio_id); p.is_ok())
        note_history_basis(p.value()); // the base currency may have been changed on the other device
    for (const auto& c : rows.changed)
        note_ledger_change(portfolio_id, &c.first, &c.second);
    for (const auto& t : rows.removed)
        note_ledger_change(portfolio_id, &t, nullptr);
    LedgerBatch batch;
    batch.rows = rows.added;
    batch.in_kind = rows.in_kind;
    rows_stored(portfolio_id, batch);
    emit ledger_changed(portfolio_id);
    if (rows.fields_changed)
        load_portfolios();
}

double PortfolioService::stored_quantity(const QString& portfolio_id, const QString& symbol) {
    double quantity = 0;
    if (auto assets = PortfolioRepository::instance().get_assets(portfolio_id); assets.is_ok())
        for (const auto& a : assets.value())
            if (a.symbol == symbol)
                quantity += a.quantity;
    return quantity;
}

bool PortfolioService::update_transaction(const QString& portfolio_id, const QString& id, double qty, double price,
                                          const QString& date, const QString& notes) {
    if (!psd::positive_finite(qty) || !std::isfinite(price) || price < 0) {
        emit operation_failed(portfolio_id, tr("Edit rejected: quantity must be > 0 and price ≥ 0."));
        return false;
    }
    const QDate new_date = QDate::fromString(date.trimmed().left(10), Qt::ISODate);
    if (!new_date.isValid() || new_date > QDate::currentDate().addDays(1)) {
        emit operation_failed(portfolio_id, tr("Edit rejected: the date must be YYYY-MM-DD and not in the future."));
        return false;
    }
    auto& repo = PortfolioRepository::instance();
    auto before_r = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (before_r.is_err()) {
        fail_storage(portfolio_id, tr("Could not read the ledger to apply the edit."), before_r.error());
        return false;
    }
    const auto before = before_r.value();
    const auto it = std::find_if(before.begin(), before.end(), [&id](const auto& t) { return t.id == id; });
    if (it == before.end()) {
        emit operation_failed(portfolio_id, tr("Edit rejected: the transaction no longer exists."));
        return false;
    }
    const portfolio::Transaction was = *it;
    portfolio::Transaction is = was;
    is.quantity = qty;
    is.price = price;
    is.transaction_date = date.trimmed();
    is.notes = notes;
    const bool position_row = portfolio::row_moves_nav(was.transaction_type, /*track_cash=*/false);
    if (position_row) {
        auto after = before;
        after[std::distance(before.begin(), it)] = is;
        const QString why = uncovered_sale_text(was.symbol, stored_quantity(portfolio_id, was.symbol), before, after);
        if (!why.isEmpty()) {
            fail(portfolio_id, tr("Edit rejected: %1 Correct or delete that sale first.").arg(why));
            return false;
        }
    }

    const auto r = repo.atomically([&]() -> Result<void> {
        auto saved = repo.update_transaction(id, is.quantity, is.price, is.transaction_date, is.notes);
        return saved.is_ok() && position_row ? reconcile_positions(portfolio_id, {was.symbol}, before) : saved;
    });
    if (r.is_err()) {
        fail_storage(portfolio_id, tr("Could not save the edit."), r.error());
        return false;
    }

    invalidate_cache(portfolio_id);
    note_ledger_change(portfolio_id, &was, &is); // stored NAVs were replayed from the old ledger
    emit ledger_changed(portfolio_id);
    return true;
}

bool PortfolioService::update_transaction_costs(const QString& portfolio_id, const QString& id, double fees,
                                                double taxes, const QString& currency, double fx_rate,
                                                const QString& lot_id) {
    if (!std::isfinite(fees) || fees < 0 || !std::isfinite(taxes) || taxes < 0 || !std::isfinite(fx_rate) ||
        fx_rate < 0) {
        emit operation_failed(portfolio_id, tr("Edit rejected: fees, taxes and FX rate must be 0 or more."));
        return false;
    }
    auto& repo = PortfolioRepository::instance();
    auto before_r = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (before_r.is_err()) {
        fail_storage(portfolio_id, tr("Could not read the ledger to apply the edit."), before_r.error());
        return false;
    }
    const auto before = before_r.value();
    const auto it = std::find_if(before.begin(), before.end(), [&id](const auto& t) { return t.id == id; });
    if (it == before.end()) {
        emit operation_failed(portfolio_id, tr("Edit rejected: the transaction no longer exists."));
        return false;
    }
    const portfolio::Transaction was = *it;
    portfolio::Transaction is = was;
    is.fees = fees;
    is.taxes = taxes;
    is.currency = currency.trimmed();
    is.fx_rate = fx_rate;
    is.lot_id = lot_id;
    const auto r = repo.atomically([&]() -> Result<void> {
        auto saved = repo.update_transaction_costs(id, is.fees, is.taxes, is.currency, is.fx_rate, is.lot_id);
        return saved.is_ok() && portfolio::row_moves_nav(was.transaction_type, /*track_cash=*/false)
                   ? reconcile_positions(portfolio_id, {was.symbol}, before)
                   : saved;
    });
    if (r.is_err()) {
        fail_storage(portfolio_id, tr("Could not save the edit."), r.error());
        return false;
    }
    invalidate_cache(portfolio_id);
    note_ledger_change(portfolio_id, &was, &is);
    emit ledger_changed(portfolio_id);
    return true;
}

bool PortfolioService::delete_transaction(const QString& id, const QString& portfolio_id) {
    auto& repo = PortfolioRepository::instance();
    auto before_r = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (before_r.is_err()) {
        fail_storage(portfolio_id, tr("Could not delete the transaction."), before_r.error());
        return false;
    }
    const auto before = before_r.value();
    const auto it = std::find_if(before.begin(), before.end(), [&id](const auto& t) { return t.id == id; });
    if (it == before.end()) {
        fail(portfolio_id, tr("Not deleted: the transaction no longer exists."));
        return false;
    }
    const portfolio::Transaction was = *it;
    const bool position_row = portfolio::row_moves_nav(was.transaction_type, /*track_cash=*/false);
    if (position_row) {
        auto after = before;
        after.removeAt(std::distance(before.begin(), it));
        const QString why = uncovered_sale_text(was.symbol, stored_quantity(portfolio_id, was.symbol), before, after);
        if (!why.isEmpty()) {
            fail(portfolio_id, tr("Not deleted: %1 Correct or delete that sale first.").arg(why));
            return false;
        }
    }

    const auto r = repo.atomically([&]() -> Result<void> {
        auto deleted = repo.delete_transaction(id);
        return deleted.is_ok() && position_row ? reconcile_positions(portfolio_id, {was.symbol}, before) : deleted;
    });
    if (r.is_err()) {
        fail_storage(portfolio_id, tr("Could not delete the transaction."), r.error());
        return false;
    }

    invalidate_cache(portfolio_id);
    note_ledger_change(portfolio_id, &was, nullptr);
    emit ledger_changed(portfolio_id);
    return true;
}

// ── Dividend ──────────────────────────────────────────────────────────────────

bool PortfolioService::record_dividend(const QString& portfolio_id, const QString& symbol, double qty,
                                       double amount_per_share, double total, const QString& date,
                                       const QString& notes) {
    Q_UNUSED(total) // the ledger stores qty × amount/share as total_value
    const QString sym = symbol.trimmed().toUpper();
    const QString d_str = psd::normalise_trade_date(date);
    const QDate d = QDate::fromString(d_str.left(10), Qt::ISODate);
    // Entitlement is the quantity held at the ex-date, not today's: ask the ledger
    // first, fall back to the caller's figure only when the ledger cannot tell.
    const auto txns = ledger(portfolio_id);
    const bool ledger_knows = std::any_of(txns.begin(), txns.end(), [&sym](const auto& t) {
        return t.symbol == sym && t.transaction_type.toUpper() == portfolio::txn::kBuy;
    });
    double entitled = qty;
    if (ledger_knows && d.isValid()) {
        const double q = portfolio::quantity_held_before(txns, sym, d);
        if (q > 0)
            entitled = q;
    }
    if (!psd::positive_finite(entitled) || !psd::positive_finite(amount_per_share)) {
        emit operation_failed(portfolio_id, tr("Dividend rejected: the holding quantity and the amount per share "
                                               "must both be greater than 0."));
        return false;
    }
    portfolio::Transaction t;
    t.portfolio_id = portfolio_id;
    t.symbol = sym;
    t.transaction_type = portfolio::txn::kDividend;
    t.quantity = entitled;
    t.price = amount_per_share;
    t.transaction_date = d_str;
    t.notes = notes;
    return record_transaction(t);
}

// ── Allocation ───────────────────────────────────────────────────────────────

portfolio::AllocationReport PortfolioService::allocation(const portfolio::PortfolioSummary& summary) {
    const QString pid = summary.portfolio.id;
    QHash<QString, InfoData> info;
    for (const auto& h : summary.holdings) {
        const auto it = info_cache_.constFind(h.symbol);
        if (it != info_cache_.constEnd()) {
            info.insert(h.symbol, *it);
            continue;
        }
        // Not cached yet: take the hub's value if it has one, else subscribe (the
        // hub's cold-start fetch requests it) and tell the caller when it lands.
        info_waiters_[h.symbol].insert(pid);
        const QString topic = MarketDataService::info_topic(h.symbol);
        const QVariant v = datahub::DataHub::instance().peek(topic);
        if (v.isValid() && v.canConvert<InfoData>()) {
            info_cache_.insert(h.symbol, v.value<InfoData>());
            info.insert(h.symbol, info_cache_.value(h.symbol));
            continue;
        }
        if (info_subscribed_.contains(h.symbol))
            continue;
        info_subscribed_.insert(h.symbol);
        const QString sym = h.symbol;
        datahub::DataHub::instance().subscribe(this, topic, [this, sym](const QVariant& value) {
            if (!value.canConvert<InfoData>())
                return;
            info_cache_.insert(sym, value.value<InfoData>());
            const QSet<QString> waiters = info_waiters_.take(sym);
            for (const QString& w : waiters)
                emit allocation_updated(w);
        });
    }
    auto& fx = FxRateService::instance();
    // USD on purpose: the market-cap buckets (mega >= 200 bn ...) are defined in US dollars.
    return portfolio::compute_allocation(summary, info,
                                         [&fx](const QString& ccy) { return fx.rate(ccy, QStringLiteral("USD")); });
}

// ── Cache control ────────────────────────────────────────────────────────────

void PortfolioService::invalidate_cache(const QString& portfolio_id) {
    QMutexLocker lock(&cache_mutex_);
    summary_cache_.remove(portfolio_id);
}

} // namespace fincept::services
