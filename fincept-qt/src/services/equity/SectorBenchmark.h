// src/services/equity/SectorBenchmark.h
//
// The sector series a share is measured against: the sector index or fund the terminal uses for the
// share's market (core/market/MarketProfile), when that series is in the currency the share trades
// in, because a comparison across currencies also measures the exchange rate. Where the market has no
// series for the company's kind of business there is none, and the screen says so.
// tests/tst_equity_strength.cpp.
#pragma once

#include <QString>

namespace fincept::services::equity {

struct SectorBenchmark {
    QString symbol; ///< empty = none
    QString label;  ///< English, as in the market's sector set: "Technology"
    QString set;    ///< English: "S&P 500 sectors (SPDR ETFs)"

    /// "Technology (XLK)" in the user's language.
    QString name() const;
    QString set_name() const;
};

/// `sector` and `industry` as Yahoo names them ("Financial Services", "Banks - Regional").
SectorBenchmark sector_benchmark(const QString& symbol, const QString& currency, const QString& sector,
                                 const QString& industry);

} // namespace fincept::services::equity
