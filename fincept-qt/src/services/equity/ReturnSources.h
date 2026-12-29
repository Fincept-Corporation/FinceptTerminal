#pragma once
// ReturnSources — what a holder of the share earned over 1, 3, 5 and 10 years: with the price alone and
// with dividends, and what the change of the price came from.
//
// Pure (Qt Core only), unit-tested by tests/tst_return_sources.cpp. Units:
//   * returns and their parts are FRACTIONS over the whole period (0.45 = +45 %), ..._year per year;
//   * prices as traded (adjusted for splits only); the return with dividends comes from the close that is
//     adjusted for dividends as well, which reinvests each on its ex-date, before tax;
//   * earnings per quoted share of the last twelve months, as analysts count them, known on the day.
//
//   price ratio = earnings ratio × multiple ratio. The growth of the price is split in proportion to
//   their logarithms (GrowthSplit.h), so the two parts add up to it exactly.

#include "services/equity/EquityResearchModels.h"

#include <QDate>
#include <QVector>

#include <limits>

namespace fincept::services::equity {

struct ReturnInputs {
    QVector<Candle> daily{};          ///< oldest first, stamped at UTC midnight of the trading day
    QVector<EarningsEvent> reports{}; ///< any order
    QVector<DividendEvent> dividends{};
    QVector<SplitEvent> splits{};
    double unit = 1.0;                ///< of the quote in its major currency (0.01 for pence)
    bool earnings_in_currency = true; ///< the earnings are in that major currency
};

struct ReturnWindow {
    /// Why the price is not split into earnings and multiple.
    enum class Split {
        Ok,
        NotOnFile, ///< the earnings do not reach back that far, or have a gap
        LossNow,
        LossThen,
        NearZero,   ///< the earnings were or are next to nothing beside the other end
        Currency,   ///< earnings in another currency: the exchange rate would look like the multiple
        BeforeSplit ///< earnings from before and after a share split do not fit together
    };
    int years = 0;
    qint64 from = 0; ///< the close it counts from: epoch seconds
    qint64 to = 0;
    double close_then = std::numeric_limits<double>::quiet_NaN(); ///< as quoted
    double close_now = std::numeric_limits<double>::quiet_NaN();
    double price = std::numeric_limits<double>::quiet_NaN();
    double price_year = std::numeric_limits<double>::quiet_NaN();
    double total = std::numeric_limits<double>::quiet_NaN(); ///< NaN: not known
    double total_year = std::numeric_limits<double>::quiet_NaN();
    double dividends = std::numeric_limits<double>::quiet_NaN(); ///< total − price

    Split split = Split::NotOnFile;
    double eps_then = std::numeric_limits<double>::quiet_NaN();
    double eps_now = std::numeric_limits<double>::quiet_NaN();
    double pe_then = std::numeric_limits<double>::quiet_NaN();
    double pe_now = std::numeric_limits<double>::quiet_NaN();
    double from_earnings = std::numeric_limits<double>::quiet_NaN(); ///< these two add up to `price`
    double from_multiple = std::numeric_limits<double>::quiet_NaN();
};

/// The windows the price history covers, shortest first.
QVector<ReturnWindow> return_windows(const ReturnInputs& in);

/// Earnings of the twelve months known on `day`: the last four quarterly, two half-yearly or one yearly
/// report. NaN when one of them is missing or the last is too old.
double trailing_earnings(const QVector<EarningsEvent>& reports, const QDate& day);

/// One finding, ready to be put into words; `weight` orders them, highest first. One per figure.
struct ReturnFact {
    enum class Kind {
        Dividends,  ///< a = a year with them, b = a year without
        BothUp,     ///< a = part of the earnings, b = part of the multiple, in all that follow
        EarningsUp, ///< they carried the price up against a lower multiple
        MultipleUp, ///< the price rose although earnings fell
        BothDown,
        EarningsDown, ///< they pulled the price down against a higher multiple
        MultipleDown, ///< the price fell although earnings grew
    };
    Kind kind = Kind::Dividends;
    double weight = 0;
    int window = 0; ///< index into the windows
    double a = std::numeric_limits<double>::quiet_NaN();
    double b = std::numeric_limits<double>::quiet_NaN();
};
QVector<ReturnFact> return_facts(const QVector<ReturnWindow>& windows);

} // namespace fincept::services::equity
