// Stand-in for src/services/portfolio/PortfolioService.h in tst_portfolio_cloud: what a sync uses of
// it, by the same rules (PortfolioLedgerRules.h, PortfolioHistory.h), without quotes and settings.
#pragma once

#include "core/result/Result.h"
#include "services/portfolio/PortfolioHistory.h"
#include "services/portfolio/PortfolioLedgerRules.h"
#include "storage/repositories/PortfolioRepository.h"

#include <QDateTime>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

class PortfolioService {
  public:
    static PortfolioService& instance() {
        static PortfolioService s;
        return s;
    }

    struct AssetHint {
        QString broker_symbol;
        QString exchange;
        QString sector;
    };
    struct SyncedRows {
        QVector<portfolio::Transaction> added;
        QVector<QPair<portfolio::Transaction, portfolio::Transaction>> changed;
        QVector<portfolio::Transaction> removed;
        QStringList in_kind;
        bool fields_changed = false;
    };

    Result<void> positions_from_ledger(const QString& portfolio_id, const QStringList& symbols,
                                       const QVector<portfolio::Transaction>& before,
                                       const QHash<QString, AssetHint>& hints) {
        auto& repo = PortfolioRepository::instance();
        const auto after = repo.get_transactions(portfolio_id, 1000000);
        const auto assets = repo.get_assets(portfolio_id);
        if (after.is_err() || assets.is_err())
            return Result<void>::err("unreadable");
        const auto old_ledger = portfolio::replay_ledger(before, {}), ledger = portfolio::replay_ledger(after.value(), {});
        for (const QString& symbol : symbols) {
            portfolio::StoredPosition held;
            bool have = false;
            for (const auto& a : assets.value())
                if (a.symbol == symbol) {
                    held = {a.quantity, a.avg_buy_price};
                    have = true;
                }
            const auto now = portfolio::position_after(
                held, old_ledger.positions.value(symbol), ledger.positions.value(symbol),
                portfolio::split_product(after.value(), symbol) / portfolio::split_product(before, symbol));
            auto r = Result<void>::ok();
            const AssetHint hint = hints.value(symbol);
            if (now.quantity <= 1e-9) {
                r = have ? repo.remove_asset(portfolio_id, symbol) : r;
            } else if (have) {
                r = repo.update_asset(portfolio_id, symbol, now.quantity, now.average);
            } else {
                const auto added = repo.add_asset(portfolio_id, symbol, now.quantity, now.average, {}, hint.sector,
                                                  hint.broker_symbol, hint.exchange);
                r = added.is_err() ? Result<void>::err(added.error()) : r;
            }
            if (r.is_err())
                return r;
        }
        return Result<void>::ok();
    }

    void ledger_synced(const QString& portfolio_id, const SyncedRows& rows) {
        ++synced;
        auto note = [&](const portfolio::Transaction& t) {
            if (portfolio::row_moves_nav(t.transaction_type, false))
                portfolio::note_ledger_edit(history[portfolio_id], portfolio::ledger_row_date(t),
                                            portfolio::history_stamp(QDateTime::currentDateTimeUtc()));
        };
        for (const auto& t : rows.added + rows.removed)
            note(t);
        for (const auto& c : rows.changed) {
            note(c.first);
            note(c.second);
        }
        history[portfolio_id].in_kind += rows.in_kind;
    }
    QVector<portfolio::PortfolioSnapshot> daily_values(const QString& portfolio_id, int days = 0) {
        const auto r = PortfolioRepository::instance().get_snapshots(portfolio_id, days);
        return r.is_ok() ? portfolio::current_snapshots(r.value(), history.value(portfolio_id))
                         : QVector<portfolio::PortfolioSnapshot>{};
    }
    Result<void> add_daily_values(const QString& portfolio_id, const QVector<portfolio::PortfolioSnapshot>& rows) {
        return PortfolioRepository::instance().replace_snapshots(portfolio_id, rows, {});
    }
    QSet<QString> undated_purchases(const QString& portfolio_id) const {
        const QStringList ids = history.value(portfolio_id).in_kind;
        return {ids.begin(), ids.end()};
    }
    void delete_portfolio(const QString& id) { PortfolioRepository::instance().delete_portfolio(id); }

    QHash<QString, portfolio::HistoryState> history; ///< by portfolio
    int synced = 0;                                  ///< calls of ledger_synced()
};

} // namespace fincept::services
