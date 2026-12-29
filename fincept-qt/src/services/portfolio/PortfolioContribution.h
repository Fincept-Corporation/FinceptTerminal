#pragma once
// PortfolioContribution — what each holding added to the book over a period: the gains and the
// income booked in it, and an estimate of the change that is not realised. Pure: the ledger, its
// replay and the price moves come from the caller (tests/tst_portfolio_contribution.cpp).
//
// Everything counts once:
//   * The fees and taxes of a purchase are part of its lot's cost, those of a sale lower its
//     proceeds (PortfolioLots.h), those of a dividend lower the income. They are inside the figures
//     already; only FEE and TAX rows of their own are charged on top.
//   * A price move is without dividends, which are income.

#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QHash>
#include <QString>
#include <QVector>

#include <cmath>
#include <functional>

namespace fincept::portfolio {

struct ContributionLine {
    QString symbol;          ///< empty: rows without an instrument (cash, account)
    double realised = 0;     ///< gains of the lots sold, against their cost
    double income = 0;       ///< dividends and interest, net of what was withheld
    double charges = 0;      ///< FEE and TAX rows
    double trade_costs = 0;  ///< fees and taxes of purchases and sales: inside the gains, for information
    bool unknown_fx = false; ///< a sale without an FX rate is left out

    double booked() const { return realised + income - charges; }
};

struct PeriodContribution {
    QHash<QString, ContributionLine> lines; ///< by symbol, upper case
    double realised = 0;
    double income = 0;
    double fees = 0;  ///< every fee paid in the period, wherever it is booked
    double taxes = 0; ///< every tax, withholding included
    int unknown_fx_rows = 0;
};

/// The rows dated after `start` and not after `end`. `to_base`: an amount of a row, in the row's
/// currency, in base currency (NaN when its rate is unknown: the row is left out and counted).
inline PeriodContribution period_contribution(const QVector<Transaction>& ledger, const LedgerResult& replay,
                                              const QDate& start, const QDate& end,
                                              const std::function<double(double, const Transaction&)>& to_base) {
    PeriodContribution out;
    const auto line = [&out](const QString& symbol) -> ContributionLine& {
        ContributionLine& l = out.lines[symbol];
        l.symbol = symbol;
        return l;
    };
    for (const RealizedLot& r : replay.realized) {
        if (!(r.close_date > start && r.close_date <= end))
            continue;
        ContributionLine& l = line(r.symbol);
        if (std::isfinite(r.gain_base)) {
            l.realised += r.gain_base;
            out.realised += r.gain_base;
        } else {
            l.unknown_fx = true;
            ++out.unknown_fx_rows;
        }
    }
    for (const Transaction& t : ledger) {
        const QDate d = ledger_row_date(t);
        if (!(d > start && d <= end) || !std::isfinite(t.quantity) || !std::isfinite(t.price))
            continue;
        const QString type = t.transaction_type.trimmed().toUpper();
        // A cash row's amount is quantity x price, the price 1 by convention.
        const double cash_amount = std::fabs(t.quantity * (t.price > 0 ? t.price : 1.0));
        const double row_fees = t.fees > 0 ? t.fees : 0.0, row_taxes = t.taxes > 0 ? t.taxes : 0.0;
        double fees = 0, taxes = 0, income = 0;
        bool own_row = false;
        if (type == txn::kBuy || type == txn::kSell) {
            fees = row_fees;
            taxes = row_taxes;
        } else if (type == txn::kDividend) {
            fees = row_fees;
            taxes = row_taxes;
            income = t.quantity * t.price - fees - taxes;
        } else if (type == txn::kInterest) {
            taxes = row_taxes;
            income = cash_amount - taxes;
        } else if (type == txn::kFee) {
            fees = cash_amount;
            own_row = true;
        } else if (type == txn::kTax) {
            taxes = cash_amount;
            own_row = true;
        } else {
            continue;
        }
        if (fees == 0.0 && taxes == 0.0 && income == 0.0)
            continue;
        const double one = to_base(1.0, t);
        if (!std::isfinite(one)) {
            ++out.unknown_fx_rows;
            continue;
        }
        out.fees += fees * one;
        out.taxes += taxes * one;
        out.income += income * one;
        ContributionLine& l = line(t.symbol.trimmed().toUpper());
        l.income += income * one;
        if (own_row)
            l.charges += (fees + taxes) * one;
        else if (income == 0.0 && (type == txn::kBuy || type == txn::kSell))
            l.trade_costs += (fees + taxes) * one;
    }
    return out;
}

/// The change of a holding's unrealised gain since `start`, from its price move since then (a fraction,
/// base currency, without dividends). Units held at the start moved by it; lots bought since count from
/// their cost. `lots`: null when the ledger does not explain the holding, which then counts as held
/// all along. NaN when a lot of the period has no cost in base currency, or stands for a position
/// taken over without the date of its purchase: its gain may be years old.
inline double period_unrealised(double market_value, double quantity, const QVector<TaxLot>* lots, const QDate& start,
                                double price_move) {
    if (!std::isfinite(market_value) || !std::isfinite(price_move) || !(quantity > 0) || !(price_move > -1.0))
        return kAbsent;
    double held_before = lots ? 0.0 : quantity;
    double since_purchase = 0;
    if (lots) {
        const double unit = market_value / quantity;
        for (const TaxLot& lot : *lots) {
            if (lot.open_date <= start)
                held_before += lot.quantity;
            else if (lot.term_known && std::isfinite(lot.cost_base))
                since_purchase += lot.quantity * unit - lot.cost_base;
            else
                return kAbsent;
        }
    }
    const double value_now = market_value * held_before / quantity;
    return value_now * price_move / (1.0 + price_move) + since_purchase;
}

} // namespace fincept::portfolio
