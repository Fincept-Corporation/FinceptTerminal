// src/storage/repositories/PortfolioRepository.h
#pragma once
#include "screens/portfolio/PortfolioTypes.h"
#include "storage/repositories/BaseRepository.h"

#include <functional>
#include <optional>

namespace fincept {

class PortfolioRepository : public BaseRepository<portfolio::Portfolio> {
  public:
    static PortfolioRepository& instance();

    /// Runs `work` in one database transaction: all of its writes are stored, or none when it
    /// returns an error. A ledger row and the position it changes belong together. Not nestable.
    Result<void> atomically(const std::function<Result<void>()>& work);

    // ── Portfolios CRUD ──────────────────────────────────────────────────────
    Result<QVector<portfolio::Portfolio>> list_portfolios();
    Result<portfolio::Portfolio> get_portfolio(const QString& id);
    /// `broker_account_id` ties this portfolio to a broker account so live
    /// quotes can be sourced from the broker instead of yfinance. Empty for
    /// manually-created / JSON-imported portfolios. See migration v022. `id`: empty = a new one.
    Result<QString> create_portfolio(const QString& name, const QString& owner, const QString& currency,
                                     const QString& description = {}, const QString& broker_account_id = {},
                                     const QString& id = {});
    Result<void> update_portfolio(const QString& id, const QString& name, const QString& owner, const QString& currency,
                                  const QString& description = {});
    /// Analytics settings (v055): benchmark spec ('' = default), risk-free override
    /// (nullopt = automatic), cash tracking, lot method, long-term threshold.
    Result<void> update_portfolio_settings(const QString& id, const QString& benchmark,
                                           std::optional<double> risk_free_override, bool track_cash,
                                           const QString& lot_method, int long_term_days);
    Result<void> delete_portfolio(const QString& id);

    // ── Assets CRUD ──────────────────────────────────────────────────────────
    Result<QVector<portfolio::PortfolioAsset>> get_assets(const QString& portfolio_id);
    /// `broker_symbol` + `exchange` are the broker-native pair (e.g.
    /// "RELIANCE" + "NSE"); both empty for manual / JSON imports. The
    /// canonical `symbol` arg stays in yfinance-format ("RELIANCE.NS")
    /// regardless — every downstream consumer treats it as such.
    Result<qint64> add_asset(const QString& portfolio_id, const QString& symbol, double qty, double price,
                             const QString& date = {}, const QString& sector = {}, const QString& broker_symbol = {},
                             const QString& exchange = {});
    Result<void> update_asset(const QString& portfolio_id, const QString& symbol, double qty, double avg_price);
    Result<void> set_asset_sector(const QString& portfolio_id, const QString& symbol, const QString& sector);
    /// The broker's own ticker and exchange of a holding (see add_asset).
    Result<void> set_asset_broker(const QString& portfolio_id, const QString& symbol, const QString& broker_symbol,
                                  const QString& exchange);
    Result<void> remove_asset(const QString& portfolio_id, const QString& symbol);

    // ── Transactions ─────────────────────────────────────────────────────────
    /// Newest first: by trade date, then by entry.
    Result<QVector<portfolio::Transaction>> get_transactions(const QString& portfolio_id, int limit = 50);
    Result<QVector<portfolio::Transaction>> get_symbol_transactions(const QString& portfolio_id, const QString& symbol);
    /// Whether the ledger of any portfolio has a row with this id.
    Result<bool> has_transaction(const QString& id);
    Result<QString> add_transaction(const QString& portfolio_id, const QString& symbol, const QString& type, double qty,
                                    double price, const QString& date, const QString& notes = {});
    /// Full row (v055 fields included). `id`, `total_value` and `created_at` are
    /// assigned here; symbol / type are upper-cased.
    Result<QString> add_transaction(const portfolio::Transaction& t);
    /// Rows that bring their own `id` and `created_at` (imports: see PortfolioLedgerRules.h).
    /// Stops at the first failure: call it inside atomically().
    Result<void> insert_transactions(const QVector<portfolio::Transaction>& rows);
    Result<void> update_transaction(const QString& id, double qty, double price, const QString& date,
                                    const QString& notes = {});
    /// v055 cost fields of an existing row.
    Result<void> update_transaction_costs(const QString& id, double fees, double taxes, const QString& currency,
                                          double fx_rate, const QString& lot_id = {});
    Result<void> delete_transaction(const QString& id);

    // ── Snapshots ────────────────────────────────────────────────────────────
    /// Refuses (error) non-finite values: an unknown NAV is never stored.
    Result<void> save_snapshot(const QString& portfolio_id, double value, double cost_basis, double pnl, double pnl_pct,
                               const QString& date);
    /// Writes `rows` (one per day, replacing that day's row) and deletes the days in
    /// `remove_dates`, in ONE transaction: either all of it is stored or nothing changes.
    /// Same rule for non-finite values as save_snapshot().
    Result<void> replace_snapshots(const QString& portfolio_id, const QVector<portfolio::PortfolioSnapshot>& rows,
                                   const QStringList& remove_dates);
    /// `days` <= 0: the whole history.
    Result<QVector<portfolio::PortfolioSnapshot>> get_snapshots(const QString& portfolio_id, int days = 365);

  private:
    PortfolioRepository() = default;

    static portfolio::Portfolio map_portfolio(QSqlQuery& q);
    static portfolio::PortfolioAsset map_asset(QSqlQuery& q);
    static portfolio::Transaction map_transaction(QSqlQuery& q);
    static portfolio::PortfolioSnapshot map_snapshot(QSqlQuery& q);
};

} // namespace fincept
