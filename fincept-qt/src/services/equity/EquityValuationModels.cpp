// src/services/equity/EquityValuationModels.cpp
#include "services/equity/EquityValuationModels.h"

#include <QCoreApplication>
#include <QHash>

#include <algorithm>
#include <cmath>

namespace fincept::services::equity::valuation {

namespace valuation_detail {

QString vtr(const char* text) {
    return QCoreApplication::translate("EquityValuationModels", text);
}

bool has(double v) {
    return std::isfinite(v);
}

} // namespace valuation_detail

using namespace valuation_detail;

DcfResult dcf(const DcfInputs& in) {
    DcfResult r;
    if (!(in.discount > in.terminal_growth)) {
        r.error = vtr("The discount rate must exceed terminal growth.");
        return r;
    }
    if (in.years < 1 || in.years > 50) {
        r.error = vtr("Projection years must be between 1 and 50.");
        return r;
    }
    if (!(in.shares > 0.0) || !has(in.shares)) {
        r.error = vtr("Shares outstanding are missing.");
        return r;
    }
    if (in.unlevered && !has(in.net_debt)) {
        r.error = vtr("Net debt is unknown: there is no balance sheet on file. Without it the value of the firm "
                      "cannot be turned into a value per share. The FCFE model does not need it.");
        return r;
    }
    if (!has(in.fcf) || in.fcf <= 0.0) {
        r.error = vtr("A DCF needs a positive base cash flow — this base is zero or negative. Pick a normalised "
                      "base (a multi-year average) or the unlevered (FCFF) path.");
        return r;
    }
    double fcf_t = in.fcf;
    double pv = 0.0;
    for (int t = 1; t <= in.years; ++t) {
        // Linear fade: year 1 grows at `growth`, year n at `terminal_growth`.
        const double g = (in.fade && in.years > 1)
                             ? in.growth + (in.terminal_growth - in.growth) * static_cast<double>(t - 1) /
                                               static_cast<double>(in.years - 1)
                             : in.growth;
        fcf_t *= 1.0 + g;
        const double df = 1.0 / std::pow(1.0 + in.discount, t);
        pv += fcf_t * df;
        r.growth.append(g);
        r.cash_flow.append(fcf_t);
        r.discount_factor.append(df);
        r.present_value.append(fcf_t * df);
    }
    const double terminal = fcf_t * (1.0 + in.terminal_growth) / (in.discount - in.terminal_growth);
    const double pv_terminal = terminal / std::pow(1.0 + in.discount, in.years);
    r.terminal_value = terminal;
    r.pv_fcf = pv;
    r.pv_terminal = pv_terminal;
    const double total = pv + pv_terminal;
    if (in.unlevered) {
        r.enterprise_value = total;
        r.equity_value = total - in.net_debt - (has(in.minority) ? in.minority : 0.0);
    } else {
        r.enterprise_value = total;
        r.equity_value = total;
    }
    r.per_share = r.equity_value / in.shares;
    r.terminal_fraction = total != 0.0 ? pv_terminal / total : 0.0;
    r.ok = has(r.per_share);
    if (!r.ok)
        r.error = vtr("The DCF did not produce a finite value.");
    return r;
}

DdmResult ddm(const DdmInputs& in) {
    DdmResult r;
    if (!(in.dps > 0.0) || !has(in.dps)) {
        r.error = vtr("No dividend on file — a dividend discount model needs one.");
        return r;
    }
    if (!(in.cost_of_equity > in.terminal_growth)) {
        r.error = vtr("The cost of equity must exceed terminal growth.");
        return r;
    }
    double d = in.dps, pv = 0.0;
    const int n = std::clamp(in.years, 1, 30);
    for (int t = 1; t <= n; ++t) {
        d *= 1.0 + in.growth;
        pv += d / std::pow(1.0 + in.cost_of_equity, t);
    }
    const double tv = d * (1.0 + in.terminal_growth) / (in.cost_of_equity - in.terminal_growth);
    const double pv_tv = tv / std::pow(1.0 + in.cost_of_equity, n);
    r.per_share = pv + pv_tv;
    r.terminal_fraction = r.per_share != 0.0 ? pv_tv / r.per_share : 0.0;
    r.ok = has(r.per_share);
    return r;
}

ResidualIncomeResult residual_income(const ResidualIncomeInputs& in) {
    ResidualIncomeResult r;
    if (!(in.book_value_ps > 0.0) || !has(in.book_value_ps)) {
        r.error = vtr("Book value per share is missing or negative.");
        return r;
    }
    if (!has(in.roe) || !(in.cost_of_equity > 0.0)) {
        r.error = vtr("Return on equity or the cost of equity is missing.");
        return r;
    }
    const int n = std::clamp(in.years, 1, 30);
    const double payout = std::clamp(has(in.payout) ? in.payout : 0.0, 0.0, 1.0);
    double bv = in.book_value_ps, pv = 0.0;
    for (int t = 1; t <= n; ++t) {
        const double roe = n > 1 ? in.roe + (in.long_run_roe - in.roe) * static_cast<double>(t - 1) / (n - 1) : in.roe;
        const double earnings = roe * bv;
        pv += (roe - in.cost_of_equity) * bv / std::pow(1.0 + in.cost_of_equity, t);
        bv += earnings * (1.0 - payout);
    }
    r.pv_residual = pv;
    r.per_share = in.book_value_ps + pv;
    r.ok = has(r.per_share);
    return r;
}

double implied_growth(const DcfInputs& in, double price) {
    if (!(price > 0.0) || !std::isfinite(price))
        return std::nan("");
    // Per-share value rises monotonically with growth (positive FCF), so bisect.
    auto value_at = [&in](double g) {
        DcfInputs probe = in;
        probe.growth = g;
        const DcfResult r = dcf(probe);
        return r.ok ? r.per_share : std::nan("");
    };
    double lo = -0.5, hi = 1.0;
    const double v_lo = value_at(lo);
    const double v_hi = value_at(hi);
    if (!std::isfinite(v_lo) || !std::isfinite(v_hi) || price < v_lo || price > v_hi)
        return std::nan("");
    for (int i = 0; i < 80 && hi - lo > 1e-7; ++i) {
        const double mid = 0.5 * (lo + hi);
        const double v = value_at(mid);
        if (!std::isfinite(v))
            return std::nan("");
        if (v < price)
            lo = mid;
        else
            hi = mid;
    }
    return 0.5 * (lo + hi);
}

double price_at_ev_multiple(double price, double market_cap, double enterprise_value, double own, double target) {
    for (double v : {price, market_cap, enterprise_value, own, target})
        if (!has(v) || v <= 0.0)
            return std::nan("");
    const double cap = market_cap + enterprise_value * (target / own - 1.0);
    return std::max(0.0, price * cap / market_cap);
}

double country_risk_premium_pct(const QString& country) {
    static const QHash<QString, double> kCrp = {
        {"United States", 0.0}, {"Canada", 0.0},      {"Germany", 0.0},        {"Netherlands", 0.0},
        {"Switzerland", 0.0},   {"Sweden", 0.0},      {"Norway", 0.0},         {"Denmark", 0.0},
        {"Australia", 0.0},     {"Singapore", 0.0},   {"Luxembourg", 0.0},     {"New Zealand", 0.0},
        {"Finland", 0.4},       {"Austria", 0.4},     {"United Kingdom", 0.5}, {"Ireland", 0.6},
        {"France", 0.6},        {"Belgium", 0.6},     {"Hong Kong", 0.6},      {"South Korea", 0.5},
        {"Taiwan", 0.6},        {"Japan", 0.8},       {"China", 0.9},          {"United Arab Emirates", 0.6},
        {"Saudi Arabia", 0.9},  {"Israel", 1.0},      {"Chile", 1.0},          {"Spain", 1.2},
        {"Poland", 1.2},        {"Malaysia", 1.3},    {"Portugal", 1.5},       {"Thailand", 1.7},
        {"Italy", 2.0},         {"Philippines", 2.0}, {"India", 2.2},          {"Indonesia", 2.2},
        {"Mexico", 2.4},        {"Greece", 2.4},      {"Colombia", 3.0},       {"Brazil", 3.0},
        {"South Africa", 3.3},  {"Turkey", 5.5},      {"Egypt", 6.5},          {"Nigeria", 6.0},
        {"Argentina", 9.0},     {"Pakistan", 9.0},
    };
    return kCrp.value(country.trimmed(), std::nan(""));
}

double country_premium_over_rate_pct(const QString& country, const QString& rate_currency) {
    // Whose bond the 10-year yield of a currency is (equity_research_data.py risk_free): the
    // euro's is the Bund.
    static const QHash<QString, QString> kIssuer = {
        {"USD", "United States"}, {"EUR", "Germany"},        {"GBP", "United Kingdom"}, {"JPY", "Japan"},
        {"INR", "India"},         {"CAD", "Canada"},         {"AUD", "Australia"},      {"CHF", "Switzerland"},
        {"SEK", "Sweden"},        {"NOK", "Norway"},         {"DKK", "Denmark"},        {"NZD", "New Zealand"},
        {"KRW", "South Korea"},   {"ZAR", "South Africa"},   {"MXN", "Mexico"},         {"ILS", "Israel"},
        {"PLN", "Poland"},        {"CZK", "Czech Republic"}, {"HUF", "Hungary"},        {"CLP", "Chile"},
        {"COP", "Colombia"},      {"CNY", "China"},          {"HKD", "Hong Kong"},      {"SGD", "Singapore"},
        {"TWD", "Taiwan"},        {"BRL", "Brazil"},         {"IDR", "Indonesia"},      {"MYR", "Malaysia"},
        {"THB", "Thailand"},      {"PHP", "Philippines"},    {"SAR", "Saudi Arabia"},   {"AED", "United Arab Emirates"},
        {"TRY", "Turkey"},
    };
    const QString issuer = kIssuer.value(rate_currency.trimmed().toUpper());
    if (!issuer.isEmpty() && issuer == country.trimmed())
        return 0.0;
    const double own = country_risk_premium_pct(country);
    const double held = country_risk_premium_pct(issuer);
    return has(own) && has(held) ? std::max(0.0, own - held) : own;
}

} // namespace fincept::services::equity::valuation
