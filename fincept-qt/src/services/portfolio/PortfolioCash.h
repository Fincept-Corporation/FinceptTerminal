// src/services/portfolio/PortfolioCash.h
//
// Money a ledger spends without showing where it came from. Once cash counts in the value of a
// book, that money stands in it as a debt: it is taken off the value, and returns are measured on
// the little that is left. Pure logic (Qt Core only), tested by tests/tst_portfolio_cash.cpp.
#pragma once

#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QMap>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

/// Balances of less than half a cent are what rounding leaves.
inline constexpr double kCashEps = 0.005;

struct CashReview {
    QMap<QString, double> balances; ///< today's, by currency (ISO major)
    /// The deposits that keep every balance at zero or above: for each day and currency that runs
    /// short what is missing then, in whole cents, at the FX rate of that day's payments (0 when they
    /// name none, or different ones).
    QVector<CashMove> missing;
    QMap<QString, double> funded; ///< today's balances with them
    /// Another currency had money left on one of those days: some of it may have been exchanged.
    bool exchange_possible = false;
};

/// `moves`: LedgerResult::cash_moves. What comes in and what goes out on one day settle together.
inline CashReview review_cash(const QVector<CashMove>& moves) {
    CashReview out;
    for (qsizetype i = 0; i < moves.size();) {
        const QDate day = moves[i].date;
        QMap<QString, double> paid_at;
        for (; i < moves.size() && moves[i].date == day; ++i) {
            const CashMove& m = moves[i];
            out.balances[m.currency] += m.amount;
            out.funded[m.currency] += m.amount;
            if (m.amount < 0)
                paid_at[m.currency] = paid_at.value(m.currency, m.fx_rate) == m.fx_rate ? m.fx_rate : 0.0;
        }
        const bool money_left =
            std::any_of(out.funded.cbegin(), out.funded.cend(), [](double balance) { return balance >= kCashEps; });
        for (auto it = out.funded.begin(); it != out.funded.end(); ++it) {
            if (it.value() > -kCashEps)
                continue;
            const double amount = std::ceil(-it.value() * 100.0 - 1e-3) / 100.0;
            out.missing.append({day, it.key(), amount, paid_at.value(it.key())});
            it.value() += amount;
            out.exchange_possible = out.exchange_possible || money_left;
        }
    }
    return out;
}

/// `missing` as ledger rows. Their id, portfolio, note and entry time are the caller's.
inline QVector<Transaction> deposit_rows(const QVector<CashMove>& missing, const QString& base_currency) {
    QVector<Transaction> out;
    out.reserve(missing.size());
    for (const auto& m : missing) {
        Transaction t;
        t.transaction_type = txn::kDeposit;
        t.quantity = m.amount;
        t.price = 1.0;
        t.total_value = m.amount;
        t.currency = m.currency;
        t.fx_rate = m.currency == base_currency ? 1.0 : m.fx_rate;
        t.transaction_date = m.date.toString(Qt::ISODate);
        out.append(t);
    }
    return out;
}

} // namespace fincept::portfolio
