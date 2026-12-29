// src/services/equity/SavedValuation.h
//
// One valuation with everything it was made of: enough to load it into the Valuation tab again,
// to compute its value without the tab, to set it beside another one and to write it to Excel.
// Pure (Qt Core); see tests/tst_saved_valuation.cpp.
#pragma once

#include "services/equity/EquityResearchModels.h"

#include <QCoreApplication>
#include <QDate>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::equity::valuation {

enum class Model { Fcfe, Fcff, Ddm, ResidualIncome };

QString model_key(Model m); ///< fcfe | fcff | ddm | ri
Model model_of(const QString& key);
QString model_name(Model m); ///< for the user

/// Rates and growth are fractions, amounts absolute, everything per share per QUOTED share.
/// NaN = not known.
struct Assumptions {
    static constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

    Model model = Model::Fcfe;
    QString currency;           ///< of every amount and per-share value (the statements')
    QString base_source;        ///< ttm | fy | avg3 | avg5 | custom
    double base_fcf = kUnknown; ///< to shareholders (FCFE) or to the firm (FCFF)
    double growth = 0.0;        ///< of the first years
    double terminal_growth = 0.0;
    int years = 10;
    bool fade = false; ///< growth runs down to the terminal rate instead of staying flat
    double shares = kUnknown;
    double discount = 0.0;       ///< the rate used
    bool discount_typed = false; ///< not built from the ones below
    double risk_free = kUnknown;
    QString risk_free_source;
    double beta = kUnknown;
    double equity_premium = kUnknown;
    double country_premium = kUnknown;
    double cost_of_debt = kUnknown; ///< before tax (FCFF)
    double tax_rate = kUnknown;     ///< (FCFF)
    double market_cap = kUnknown;   ///< weights of the WACC (FCFF)
    double gross_debt = kUnknown;
    double net_debt = kUnknown;      ///< firm value to equity value (FCFF)
    double minority = 0.0;           ///< and preferred stock
    double dividend_ps = kUnknown;   ///< (DDM)
    double book_value_ps = kUnknown; ///< (residual income, like the next two)
    double roe = kUnknown;
    double payout = kUnknown;
    double price = kUnknown; ///< of the share when it was saved, in `currency`
    QString statements;      ///< which ones: "to 2026-09-26, fetched 2026-10-30"
};

QJsonObject to_json(const Assumptions& a);
Assumptions assumptions_from(const QJsonObject& o);

/// The cost of equity the rates above give: risk-free + max(beta, 0.3) × premium + country premium.
double cost_of_equity(const Assumptions& a);
/// The discount rate they give: the cost of equity, or the WACC for FCFF.
double built_discount(const Assumptions& a);

/// Value per quoted share. NaN when the model cannot give one; `error` then says why.
double value_per_share(const Assumptions& a, QString* error = nullptr);

// ── After a share split ──────────────────────────────────────────────────────

/// What one share of the day `saved` (as the user's calendar has it) has become through the splits
/// since: 4 after a 4-for-1 split, 1 without any. NaN when one fell on about that day: the price
/// that was saved may then be from either side of it.
double shares_per_old_share(const QVector<SplitEvent>& splits, const QDate& saved);

/// The same valuation in today's shares: `factor` times as many, each worth that much less.
Assumptions per_todays_share(Assumptions a, double factor);

// ── Two of them side by side ─────────────────────────────────────────────────

enum class Unit { Money, PerShare, Percent, Number, Years, YesNo, Shares };

struct Difference {
    QString label;
    Unit unit = Unit::Number;
    double first = Assumptions::kUnknown;
    double second = Assumptions::kUnknown;
    /// What the first value would move by if only this assumption were the second one's. NaN when
    /// it does not enter the value by itself (a part of the discount rate) or cannot be computed.
    double effect = Assumptions::kUnknown;
};

/// Every assumption the two models use, the ones that differ or not. Effects are given only when both use
/// the same model and currency.
QVector<Difference> differences(const Assumptions& first, const Assumptions& second);

} // namespace fincept::services::equity::valuation
