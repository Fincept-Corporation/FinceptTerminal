// src/services/equity/EquityValuationModels.h
//
// Pure, synchronous valuation models for the Equity Research Valuation tab. Inputs are the
// annual statements EquityResearchService already loaded, so nothing here touches the network
// and every figure can be traced to a statement line. The quality scores (Piotroski, Altman,
// Beneish) are computed in one place only: EquityFinancialsAnalytics.h, yearly_scores().
//
// Why local: the tab used to POST the DCF to the QuantLib API with a request body that did not
// match the endpoint's model (it expects an `fcff` array + `wacc`), so it always failed.
#pragma once

#include "services/equity/EquityResearchModels.h"

#include <QString>
#include <QVector>

#include <cmath>

namespace fincept::services::equity::valuation {

// ── DCF ──────────────────────────────────────────────────────────────────────────
struct DcfInputs {
    double fcf = 0.0;             ///< base-year free cash flow (levered), absolute
    double growth = 0.0;          ///< annual growth over the projection, fraction
    double terminal_growth = 0.0; ///< perpetual growth after the projection, fraction
    double discount = 0.0;        ///< discount rate (cost of equity for levered FCF), fraction
    int years = 10;
    double shares = 0.0; ///< shares outstanding, absolute
    /// Fade growth linearly from `growth` (year 1) to `terminal_growth` (year n) instead of
    /// holding it flat then dropping to the terminal rate — the standard two-stage
    /// convergence; flat high growth for a decade overstates value.
    bool fade = false;
    /// Unlevered: `fcf` is free cash flow to the FIRM and `discount` the WACC, so the
    /// present value is the enterprise value; equity = EV − net debt − minority interest.
    bool unlevered = false;
    double net_debt = 0.0; ///< total debt − cash (unlevered only; negative = net cash, NaN = unknown: no result)
    double minority = 0.0; ///< minority interest / non-controlling stakes (unlevered only)
};

struct DcfResult {
    bool ok = false;
    QString error;
    double pv_fcf = 0.0;            ///< present value of the projected cash flows
    double pv_terminal = 0.0;       ///< present value of the Gordon terminal value
    double enterprise_value = 0.0;  ///< unlevered: pv_fcf + pv_terminal; levered: = equity_value
    double equity_value = 0.0;      ///< levered: pv_fcf + pv_terminal; unlevered: EV − net debt − minority
    double per_share = 0.0;         ///< equity_value / shares
    double terminal_fraction = 0.0; ///< pv_terminal / (pv_fcf + pv_terminal)
    QVector<double> growth;         ///< growth applied in each projection year
    QVector<double> cash_flow;      ///< projected cash flow of each year
    QVector<double> discount_factor;
    QVector<double> present_value;
    double terminal_value = 0.0;    ///< undiscounted, at the end of the projection
};

/// Two-stage DCF: CF_t = CF_{t-1}·(1+g_t) for t = 1..n (g_t = g, or faded towards g_T when
/// `fade`), terminal value CF_n·(1+g_T)/(r − g_T), all discounted at r. Levered (FCFE at
/// the cost of equity) gives equity value directly; unlevered (FCFF at the WACC) gives the
/// enterprise value, bridged to equity by net debt and minority interest.
DcfResult dcf(const DcfInputs& in);

// ── Dividend discount / residual income (banks, insurers) ───────────────────────
struct DdmInputs {
    double dps = 0.0;             ///< current annual dividend per share
    double growth = 0.0;          ///< stage-1 dividend growth, fraction
    double terminal_growth = 0.0;
    double cost_of_equity = 0.0;
    int years = 5;
};
struct DdmResult {
    bool ok = false;
    QString error;
    double per_share = 0.0;
    double terminal_fraction = 0.0;
};
/// Two-stage dividend discount model (stage-1 growth, then Gordon growth).
DdmResult ddm(const DdmInputs& in);

struct ResidualIncomeInputs {
    double book_value_ps = 0.0;  ///< current book value per share
    double roe = 0.0;            ///< expected return on equity (fraction), faded to `long_run_roe`
    double long_run_roe = 0.0;   ///< ROE the fade converges to (≈ cost of equity = no excess return)
    double payout = 0.0;         ///< dividend payout ratio (fraction of earnings)
    double cost_of_equity = 0.0;
    int years = 10;
};
struct ResidualIncomeResult {
    bool ok = false;
    QString error;
    double per_share = 0.0;      ///< book value + PV of residual income
    double pv_residual = 0.0;    ///< PV of (ROE − ke) × book value over the horizon
};
/// Residual income: value = BV0 + Σ (ROE_t − ke)·BV_{t−1} / (1+ke)^t, ROE fading linearly
/// to `long_run_roe`, book value growing by retained earnings. No terminal value beyond
/// the horizon (excess returns are competed away).
ResidualIncomeResult residual_income(const ResidualIncomeInputs& in);

/// Reverse DCF: the projection growth rate (fraction) at which the DCF's per-share value
/// equals `price` with every other input unchanged — what the market price assumes.
/// NaN when no growth in [-50%, +100%] reaches the price (or the inputs are invalid).
double implied_growth(const DcfInputs& in, double price);

/// The price at which the company would trade at `target` times EBITDA (or revenue) instead of
/// its own multiple `own`, with debt, cash and minority interest as they are: enterprise value
/// moves with the multiple, and the whole change falls on the market cap. Scaling the price by
/// target / own instead is only right for a company without net debt. `market_cap` and
/// `enterprise_value` in one currency, `price` in any. 0 when the debt would take all of it;
/// NaN when an input is missing or a multiple is not positive.
double price_at_ev_multiple(double price, double market_cap, double enterprise_value, double own, double target);

// ── Country risk premium ────────────────────────────────────────────────────────
/// Approximate country risk premium (percent): the sovereign default spread of the country's
/// rating bucket. A starting point the analyst is expected to check and edit. NaN when the
/// country is not on file.
double country_risk_premium_pct(const QString& country);

/// The part of it that comes on top of a risk-free rate in `rate_currency` (major ISO code).
/// A local 10-year government yield already pays for that government's default risk (an Indian
/// company on the rupee yield: nothing to add); the dollar and Bund yields do not (the same
/// company reporting in dollars, an Italian one on the Bund: all of it). NaN when not on file.
double country_premium_over_rate_pct(const QString& country, const QString& rate_currency);

} // namespace fincept::services::equity::valuation
