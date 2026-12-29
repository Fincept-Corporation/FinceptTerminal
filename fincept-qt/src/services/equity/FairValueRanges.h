#pragma once
// FairValueRanges — what a share is worth by every estimate the data allows, each as a range on one
// price axis.
//
// Pure (Qt Core only), unit-tested by tests/tst_fair_value_ranges.cpp. Units:
//   * prices and results are per QUOTED share in the quote's own unit (pence stay pence);
//   * the model's values are per quoted share in the currency of the ACCOUNTS. They are carried over
//     by their distance to the price in that currency, so no exchange rate is needed here;
//   * multiples are plain ratios, gaps are FRACTIONS of the price (0.1 = 10 % above it);
//   * NaN or a value <= 0 = not known. An estimate without its inputs is left out, never guessed or put
//     at zero, and the reason is given: a company with a loss has no estimate from earnings.

#include "services/equity/EquityResearchModels.h"
#include "services/equity/MultipleHistory.h"

#include <QVector>

#include <limits>

namespace fincept::services::equity {

/// Fewer peers with a multiple are no group, fewer weeks of its own multiples no habit.
inline constexpr int kFairValueMinPeers = 3;
inline constexpr int kFairValueMinWeeks = 50;

struct FairValueInputs {
    /// Price, market value, 52-week range, analysts' targets and multiples, all at one price.
    StockInfo info{};
    /// The peer group; the company itself may be among them.
    QVector<PeerData> peers{};

    // The model on the page: its cautious, base and hopeful case, and the price in the same currency.
    double model_low = std::numeric_limits<double>::quiet_NaN();
    double model_base = std::numeric_limits<double>::quiet_NaN();
    double model_high = std::numeric_limits<double>::quiet_NaN();
    double price_in_accounts = std::numeric_limits<double>::quiet_NaN();

    /// The company's own multiples, one a week, oldest first; the last is that of the last close.
    QVector<multiples::Multiples> history{};
    double last_close = std::numeric_limits<double>::quiet_NaN(); ///< as quoted
    int year_days = 0;                                            ///< trading days of the last 52 weeks on file
};

struct FairValueRow {
    enum class Kind {
        Model,
        PeerEarnings, ///< price ÷ earnings of the last twelve months
        PeerForward,  ///< price ÷ expected earnings
        PeerEbitda,   ///< enterprise value ÷ EBITDA, after today's net debt
        PeerBook,     ///< price ÷ book value
        OwnEarnings,
        OwnEbitda,
        OwnBook,
        Targets,   ///< of the analysts
        YearRange, ///< where the share traded in 52 weeks: not an estimate
    };
    Kind kind = Kind::Model;
    double low = std::numeric_limits<double>::quiet_NaN(); ///< lowest and highest
    double high = std::numeric_limits<double>::quiet_NaN();
    double box_low = std::numeric_limits<double>::quiet_NaN(); ///< middle half, from four values on
    double box_high = std::numeric_limits<double>::quiet_NaN();
    double mid = std::numeric_limits<double>::quiet_NaN(); ///< base case, median, mean target; NaN for YearRange
    double gap = std::numeric_limits<double>::quiet_NaN(); ///< mid ÷ price − 1
    int n = 0; ///< cases, peers, weeks, analysts or days behind it; 0 = not said
    double multiple = std::numeric_limits<double>::quiet_NaN(); ///< the median multiple behind `mid`
    double own = std::numeric_limits<double>::quiet_NaN();      ///< the company's multiple now
    bool is_estimate() const { return kind != Kind::YearRange; }
};

/// A source that is not among the rows, and why.
struct FairValueGap {
    enum class Reason {
        NotOnFile,    ///< the figure is not in the source
        NoValue,      ///< the model's base case is zero or less
        NoRate,       ///< no exchange rate between the accounts and the price yet
        Loss,         ///< no earnings in the last twelve months
        LossExpected, ///< none expected
        NoEbitda,     ///< EBITDA is zero or less
        NoBook,       ///< book value is zero or less
        NoPeers,      ///< no peer group
        FewPeers,     ///< n peers have the figure: fewer than kFairValueMinPeers
        NoPast,       ///< no history of its multiples
        ShortPast,    ///< n weeks of it: fewer than kFairValueMinWeeks
        OldClose,     ///< the last close is far from the price, as before a share split
        AllDebt       ///< at that multiple the debt takes all, nothing is left for the shares
    };
    FairValueRow::Kind kind = FairValueRow::Kind::Model;
    Reason reason = Reason::NotOnFile;
    int n = 0;
};

struct FairValueRanges {
    double price = std::numeric_limits<double>::quiet_NaN(); ///< as quoted; NaN = no rows
    QVector<FairValueRow> rows;                              ///< in the order of Kind
    /// Ends of the axis. A few far values run off it rather than press all others together.
    double axis_low = 0;
    double axis_high = 0;
    QVector<FairValueGap> left_out; ///< every other source, in the order of Kind; empty without a price
};
FairValueRanges fair_value_ranges(const FairValueInputs& in);

/// Trading days in the 365 days up to the last bar, each once (a late print can repeat the last one).
int days_in_last_year(const QVector<Candle>& daily);

/// One finding, ready to be put into words; `weight` orders them, highest first. One per figure.
struct FairValueFact {
    enum class Kind {
        Middle, ///< a = the middle of all estimates, b = its gap to the price, n = estimates
        Inside, ///< the price is in the range of n of the m estimates; over / under: ranges wholly above / below it
        Apart,  ///< the estimates' middles run from a (row n) to b (row m), far from each other
        Close,  ///< same, close together
        Swing,  ///< the model's cautious and hopeful case against its base: a and b
    };
    Kind kind = Kind::Middle;
    double weight = 0;
    double a = std::numeric_limits<double>::quiet_NaN();
    double b = std::numeric_limits<double>::quiet_NaN();
    int n = 0;
    int m = 0;
    int over = 0;
    int under = 0;
};
/// Nothing about the whole below three estimates.
QVector<FairValueFact> fair_value_facts(const FairValueRanges& r);

} // namespace fincept::services::equity
