#pragma once
// ArenaAccounting.h — what an arena account is worth. Pure (Qt Core): used by PaperExchange,
// tested in tests/tst_arena_accounting.cpp.

#include "services/alpha_arena/ArenaTypes.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace fincept::arena {

struct AccountView {
    double balance = 0; // free collateral
    double equity = 0;  // balance + Σ(position margin + uPnL − funding)
    double margin_used = 0;
    QVector<PositionRow> positions;
    QHash<QString, double> upnl; // per coin (net of funding)
    /// Coins valued without a current price (arena_account_view): equity and their uPnL are then
    /// as of an earlier moment, not to be stored or ranked on as today's.
    QStringList not_current;
};

/// Unrealised PnL of `p` at `price`, net of the funding it has accrued.
inline double arena_position_upnl(const PositionRow& p, double price) {
    const double dir = p.side == QLatin1String("long") ? 1.0 : -1.0;
    return (price - p.entry_price) * p.qty * dir - p.funding_accrued;
}

/// The account at the current prices in `marks`. After a restart or offline there may be none yet
/// for a coin. That is an unknown price, not a price of zero, which would write off a long in full:
/// the position keeps the last price a round saw (`last_known`), else its entry price, and the coin
/// is listed in not_current.
inline AccountView arena_account_view(double balance, const QVector<PositionRow>& positions,
                                      const QHash<QString, double>& marks, const QHash<QString, double>& last_known) {
    AccountView v;
    v.balance = balance;
    v.equity = balance;
    v.positions = positions;
    for (const auto& p : positions) {
        double price = marks.value(p.coin, 0.0);
        if (price <= 0) {
            v.not_current.append(p.coin);
            price = last_known.value(p.coin, 0.0);
            if (price <= 0)
                price = p.entry_price;
        }
        const double margin = p.qty * p.entry_price / p.leverage;
        const double up = arena_position_upnl(p, price);
        v.margin_used += margin;
        v.upnl[p.coin] = up;
        v.equity += margin + up;
    }
    return v;
}

/// Mid price per coin of a stored round snapshot ({"BTC":{"mid":94126.0,…},…}); empty when there is none.
inline QHash<QString, double> arena_mids_from_snapshot(const QString& snapshot_json) {
    QHash<QString, double> mids;
    const QJsonObject coins = QJsonDocument::fromJson(snapshot_json.toUtf8()).object();
    for (auto it = coins.begin(); it != coins.end(); ++it) {
        const double mid = it.value().toObject().value(QStringLiteral("mid")).toDouble();
        if (mid > 0)
            mids.insert(it.key(), mid);
    }
    return mids;
}

/// Unrealised PnL of an account whose competition is not running, so that nothing marks its
/// positions: 0 without a position, else what the last settled round stored; nullopt when no round
/// has settled.
inline std::optional<double> arena_past_upnl(int open_positions, std::optional<double> last_round) {
    return open_positions == 0 ? std::optional<double>(0.0) : last_round;
}

/// What closing (part of) a position does to the account.
struct CloseSettlement {
    double credit = 0;   ///< paid back to the free balance
    double realized = 0; ///< recorded result, before fees: credit = margin + realized − fee
};

/// `result`: price difference less funding, before fees. A liquidated position loses its margin and
/// nothing beyond: when the price has run through it, the rest of the loss is neither taken from the
/// balance nor part of the result.
inline CloseSettlement arena_settle_close(double margin_back, double result, double fee, bool liquidated) {
    const double credit = margin_back + result - fee;
    if (!liquidated || credit >= 0)
        return {credit, result};
    return {0.0, fee - margin_back};
}

/// Equity an ended competition is ranked on. A flat book is all cash, the fees and slippage of its
/// close included; one left open has only its last stored equity (`last_snapshot`), without one its
/// starting capital.
inline double arena_final_equity(bool flat, double balance, const double* last_snapshot, double capital) {
    if (flat)
        return balance;
    return last_snapshot ? *last_snapshot : capital;
}

} // namespace fincept::arena
