#pragma once
// DealInsights — where the gain of a leveraged buyout comes from, and what was paid for companies.
//
// Pure (Qt Core only), unit-tested by tests/tst_deal_insights.cpp. It reads the JSON the M&A tab has
// loaded: the result of the LBO Model analysis and the rows of the deal database.

#include <QDate>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::ma {

inline constexpr double kNoFigure = std::numeric_limits<double>::quiet_NaN();

// ── Leveraged buyout ─────────────────────────────────────────────────────────

/// The equity's gain between purchase and exit, in parts that add up to it exactly:
///   growth    change of EBITDA at the multiple paid
///   multiple  change of the multiple on the EBITDA sold
///   debt      net debt at the purchase minus net debt at the exit
///   lenders   what the sale leaves unpaid of the debt; 0 unless the equity is wiped out
/// Amounts are in the model's currency, rates in percent.
struct LboBridge {
    bool ok = false; ///< the result has these figures and they add up
    double equity_in = kNoFigure;
    double equity_out = kNoFigure;
    double growth = kNoFigure;
    double multiple = kNoFigure;
    double debt = kNoFigure;
    double lenders = 0;
    double entry_ebitda = kNoFigure;
    double exit_ebitda = kNoFigure;
    double entry_multiple = kNoFigure;
    double exit_multiple = kNoFigure;
    double exit_net_debt = kNoFigure;
    int years = 0;
    double moic = kNoFigure; ///< equity out / equity in
    double irr = kNoFigure;  ///< as the model states it; NaN = none
    // Sold at the multiple that was paid. The debt does not depend on the exit multiple.
    double flat_moic = kNoFigure;
    double flat_irr = kNoFigure;
    double break_even_multiple = kNoFigure; ///< the exit multiple that just returns the equity
    double target_irr = kNoFigure;          ///< the return the model was asked to reach
    double target_multiple = kNoFigure;     ///< the exit multiple that reaches it
    double gain() const { return equity_out - equity_in; }
};
/// `model`: the result of `lbo_model.py build`, without its envelope.
LboBridge lbo_bridge(const QJsonObject& model);

// ── Prices paid ──────────────────────────────────────────────────────────────

/// The middle half of fewer deals than this is no information.
inline constexpr int kMinMiddleHalf = 4;

struct PaidDeal {
    bool verified = false;
    bool called_off = false; ///< terminated or withdrawn: nobody paid that price
    int year = 0;            ///< of the announcement; 0 = not given
    QString industry{};
    double premium = kNoFigure;   ///< percent over the price one day before; NaN = not given
    double ev_ebitda = kNoFigure; ///< NaN = not given
};
/// One row of the deal database. A blank field is NaN, never 0.
PaidDeal paid_deal(const QJsonObject& row);

struct PaidSpread {
    int deals = 0; ///< with this figure
    double median = kNoFigure;
    double q1 = kNoFigure; ///< the middle half; NaN below kMinMiddleHalf deals
    double q3 = kNoFigure;
    double low = kNoFigure;
    double high = kNoFigure;
};
struct PaidGroup {
    QString name{}; ///< industry or year
    int deals = 0;
    PaidSpread premium;
    PaidSpread ev_ebitda;
};
/// Only deals the user verified and that were not called off count.
struct PricesPaid {
    int listed = 0;
    int unverified = 0;
    int called_off = 0; ///< verified, but terminated or withdrawn
    int no_premium = 0;
    int no_multiple = 0;
    int no_earnings = 0; ///< multiple of zero or less: the target earned nothing, the figure says nothing
    int no_industry = 0;
    int no_year = 0;
    PaidGroup all;                  ///< deals = how many count
    QVector<PaidGroup> by_industry; ///< most deals first
    QVector<PaidGroup> by_year;     ///< newest first
};
PricesPaid prices_paid(const QVector<PaidDeal>& deals);

} // namespace fincept::services::ma
