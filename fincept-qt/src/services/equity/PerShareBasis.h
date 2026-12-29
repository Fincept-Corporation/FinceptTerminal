// src/services/equity/PerShareBasis.h
//
// Statement totals per QUOTED share.
//
// A company's accounts count ordinary shares; the quote may be for something else: one HSBC
// receipt in New York is five ordinary shares, one Berkshire B share is 1/1500 of the A shares
// its balance sheet counts. Equity over ordinary shares set against such a price is wrong by
// that factor.
//
// The factor is measured, never looked up: the company in quoted shares (market cap / price,
// StockInfo::shares_outstanding) over the ordinary shares of its latest balance sheet. Without
// both there is no factor (NaN), and then no per-share figure either.
#pragma once

#include <cmath>
#include <limits>

namespace fincept::services::equity {

/// Quoted shares per ordinary share: 1 for an ordinary listing, 0.2 for a receipt of five
/// shares, 1500 for a B share of 1/1500. Between 0.8 and 1.25 both counts mean the same share:
/// buybacks and new shares since the balance sheet date explain the gap.
inline double quoted_per_ordinary_share(double quoted_shares, double ordinary_shares) {
    if (!std::isfinite(quoted_shares) || !std::isfinite(ordinary_shares) || quoted_shares <= 0.0 ||
        ordinary_shares <= 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    const double factor = quoted_shares / ordinary_shares;
    return factor >= 0.8 && factor <= 1.25 ? 1.0 : factor;
}

/// `total` (equity, net income, dividends) per quoted share, from the ordinary shares of the
/// same date and the factor above. NaN when either is unknown.
inline double per_quoted_share(double total, double ordinary_shares, double factor) {
    const double shares = ordinary_shares * factor;
    return std::isfinite(total) && std::isfinite(shares) && shares > 0.0 ? total / shares
                                                                         : std::numeric_limits<double>::quiet_NaN();
}

} // namespace fincept::services::equity
