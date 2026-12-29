// src/services/equity/ProfileReadings.h
//
// What the two cash-flow figures of a company profile (StockInfo) allow to be said, and what a revised
// estimate did. A profile keeps a figure the source did not send as 0, so 0 is "not reported" here,
// never "no cash". Pure (Qt Core); unit-tested in tests/tst_profile_readings.cpp.
#pragma once

#include <QLatin1String>
#include <QString>

#include <cmath>
#include <limits>

namespace fincept::services::equity::readings {

inline bool reported(double v) {
    return std::isfinite(v) && v != 0.0;
}

enum class CashFlow {
    NotReported,   ///< neither figure
    ClientMoney,   ///< a bank, an insurer, a lender: its cash flow is mostly other people's money
    Strong,        ///< free cash flow above zero
    Reinvesting,   ///< operations bring in cash, investment takes more than that
    Burning,       ///< operations use cash
    FreeNegative,  ///< free cash flow below zero; operating cash flow is not reported
    OperatingOnly, ///< operations bring in cash; free cash flow is not reported
};

/// Whether deposits, premiums, client balances or new loans run through the cash flow of a company
/// of this industry (Yahoo's names). Lenders and card networks share "Credit Services": there only a
/// `deficit` is the growth of a loan book.
inline bool handles_client_money(const QString& sector, const QString& industry, bool deficit) {
    const auto is = [&industry](const char* start) {
        return industry.startsWith(QLatin1String(start), Qt::CaseInsensitive);
    };
    if (industry.isEmpty())
        return sector.compare(QLatin1String("Financial Services"), Qt::CaseInsensitive) == 0;
    if (is("Banks") || is("Capital Markets") || is("Mortgage Finance") || is("Financial Conglomerates") ||
        (is("Insurance") && !is("Insurance Brokers")))
        return true;
    return deficit && is("Credit Services");
}

inline CashFlow cash_flow(double free, double operating, const QString& sector, const QString& industry) {
    const bool has_free = reported(free), has_operating = reported(operating);
    if (!has_free && !has_operating)
        return CashFlow::NotReported;
    const bool deficit = (has_free && free < 0.0) || (has_operating && operating < 0.0);
    if (handles_client_money(sector, industry, deficit))
        return CashFlow::ClientMoney;
    if (has_operating && operating < 0.0)
        return CashFlow::Burning;
    if (!has_free)
        return CashFlow::OperatingOnly;
    if (free > 0.0)
        return CashFlow::Strong;
    return has_operating ? CashFlow::Reinvesting : CashFlow::FreeNegative;
}

/// Change of an estimate in percent, up = better: a loss of 1.00 a share now seen at 0.80 is +20 %.
/// NaN from zero or across it, where a percentage says nothing.
inline double revision_pct(double now, double before) {
    if (!std::isfinite(now) || !std::isfinite(before) || before == 0.0 || now * before < 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    return (now - before) / std::fabs(before) * 100.0;
}

} // namespace fincept::services::equity::readings
