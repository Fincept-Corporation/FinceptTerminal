// src/services/portfolio/BookFundamentals.h
//
// What a book owns, seen through its holdings to the companies behind them: what 100 invested buys
// of sales, earnings, dividends and book value, how the money is spread over growth, margins and
// debt, how far away the analysts' targets are and how long it takes to sell.
//
// Made from the `market:info` fundamentals the positions table loads anyway (services::InfoData) and
// the value of the holdings. Every figure is a ratio, so holdings in different currencies add up.
// Pure (Qt Core only), unit-tested by tests/tst_book_fundamentals.cpp. Weights, yields, margins,
// growth and coverages are fractions; NaN = not reported.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataTypes.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::portfolio {

inline constexpr double kNotReported = std::numeric_limits<double>::quiet_NaN();
/// Share of a day's usual volume somebody can sell without moving the price much: a rule of thumb.
inline constexpr double kSellableShare = 0.2;

/// One holding and what is behind it. Yields are per unit of money invested in it.
struct OwnedHolding {
    enum class Kind {
        Company,
        Fund,    ///< ETF or mutual fund; has an earnings yield when a P/E is reported for it
        Other,   ///< a coin, a currency, a future, an index: no company behind it
        Unknown, ///< nothing reported yet
    };
    QString symbol{};
    QString name{};
    Kind kind = Kind::Unknown;
    double weight = 0;                   ///< of the valued holdings
    double earnings = kNotReported;      ///< the last twelve months' earnings / price; negative = a loss
    double next_earnings = kNotReported; ///< analysts' estimate for the next year / price
    double sales = kNotReported;         ///< sales / price
    double book = kNotReported;          ///< book value / price
    double dividends = kNotReported;     ///< dividend yield; 0 = a company that pays none
    double margin = kNotReported;        ///< net profit / sales
    double sales_growth = kNotReported;  ///< latest quarter against the same one a year earlier
    double earnings_growth = kNotReported;
    double debt_to_equity = kNotReported; ///< times (1.5 = debt of one and a half times the equity)
    double target_gap = kNotReported;     ///< analysts' mean target / price − 1
    double days_to_sell = kNotReported;   ///< at kSellableShare of the usual volume
};

/// A figure of the whole book and the share of the money it rests on.
struct BookFigure {
    double value = kNotReported;
    double coverage = 0;
    int holdings = 0;
};

/// How the money is spread over a measure: half of it is in holdings above `median`, the middle half
/// between q1 and q3, four fifths between low and high.
struct MoneySpread {
    double low = kNotReported;
    double q1 = kNotReported;
    double median = kNotReported;
    double q3 = kNotReported;
    double high = kNotReported;
    double coverage = 0;
    int holdings = 0;
};

struct BookFundamentals {
    QVector<OwnedHolding> holdings; ///< the valued ones, largest first
    double companies = 0;           ///< shares of the book
    double funds = 0;
    double other = 0;
    double unknown = 0;

    // Per unit invested: the holdings' yields, weighted by the money in them (so a P/E is the
    // harmonic one, and a loss counts against the profits of the others).
    BookFigure earnings;
    BookFigure next_earnings;
    BookFigure sales;
    BookFigure book;
    BookFigure dividends;
    // Quotients of two of them, over the holdings that report both.
    BookFigure margin;          ///< earnings / sales
    BookFigure payout;          ///< dividends / earnings; NaN when there are no earnings
    BookFigure expected_growth; ///< next earnings / earnings − 1; NaN when there are no earnings
    BookFigure target_gap;      ///< what the holdings would gain if every target were met

    MoneySpread earnings_spread;
    MoneySpread margin_spread;
    MoneySpread sales_growth;
    MoneySpread earnings_growth;
    MoneySpread debt;
    MoneySpread target_spread;

    double sold_in_a_day = kNotReported; ///< share of the money that can be out within a day
    QString slowest{};                   ///< the holding that takes longest to sell
    double slowest_days = kNotReported;

    double price_to_earnings() const { return earnings.value > 0 ? 1 / earnings.value : kNotReported; }
    double next_price_to_earnings() const { return next_earnings.value > 0 ? 1 / next_earnings.value : kNotReported; }
};
/// Holdings without a value are left out. A P/E below 1 and a target more than ten times the price are
/// taken for a mistake in the data, not for a figure.
BookFundamentals book_fundamentals(const QVector<HoldingWithQuote>& holdings,
                                   const QHash<QString, services::InfoData>& info);

/// Where the book's earnings come from: each holding's part of them, largest first.
struct EarningsPart {
    QString symbol{};
    double share = 0;  ///< of the earnings of all holdings that report them; negative = a loss
    double weight = 0; ///< of the money in those holdings
};
/// Empty when the holdings together earn nothing.
QVector<EarningsPart> earnings_parts(const BookFundamentals& book);

/// A fact about what the book owns, ready to be put into words. `weight` orders them, highest first.
struct FundamentalFact {
    enum class Kind {
        Price,        ///< a = price / earnings, b = earnings of 100 invested, c = coverage
        TogetherLose, ///< b = loss of 100 invested (positive), c = coverage
        NextYear,     ///< a = expected growth of the earnings, b = price / next year's, c = coverage
        LossMakers,   ///< a = share of the book, n holdings, name = up to three
        FewEarners,   ///< n holdings (name) make half of the earnings; a = their share of the money
        SalesGrow,    ///< a = median growth, b = share of the money where sales shrink, c = coverage
        SalesShrink,  ///< same, when that share is at least a third
        Indebted,     ///< a = share of the money that owes more than twice the equity, name, c = coverage
        Payout,       ///< a = dividends / earnings, above 1
        Targets,      ///< a = gap to the analysts' targets, c = coverage
        SlowToSell,   ///< name takes a days; b = share of the money that is out within a day
        QuickToSell,  ///< everything within a day
        LittleKnown,  ///< a = share of the book without company figures, b of it funds
    };
    Kind kind = Kind::Price;
    double weight = 0;
    double a = kNotReported;
    double b = kNotReported;
    double c = kNotReported;
    int n = 0;
    QString name{};
};
/// Nothing is said about a measure that covers less than a third of the money.
QVector<FundamentalFact> fundamental_facts(const BookFundamentals& book);

} // namespace fincept::portfolio
