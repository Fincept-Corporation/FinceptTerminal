#pragma once
// IncomeFlow — one period's income statement as a flow: where every unit of revenue goes, from
// revenue down to net income, and what of it is worth saying.
//
// Pure (Qt Core only), unit-tested by tests/tst_income_flow.cpp. Units:
//   * amounts in the company's REPORTING currency, full units; shares of revenue are FRACTIONS;
//   * NaN = the filing does not have the line. A reported zero stays 0;
//   * costs are positive amounts. A cost line below zero in the source is a correction inside the costs:
//     it is not known here (NaN) and makes the costs without a name smaller.
//
// How the flow is built
//   The statement is a chain of levels (revenue, gross profit, operating income, profit before tax,
//   net income) with costs and other income between them. Each level that is positive is a node; the
//   costs up to the next level are paid from it first, then from the other income of that stage.
//   * A loss never becomes a negative band. When a level is negative, the costs above it are not
//     covered: they are paid by later income and, in the end, by the net loss, which is an inflow
//     beside revenue. So what comes in always equals what goes out.
//   * What the filing's lines do not explain is a node of its own ("other"), never left out. Only a
//     difference below 0.01 % of revenue is taken as rounding in the filing.
//   * Lines too small to be seen are added up in that "other" node.
//   * A level the filing does not have is skipped; its costs belong to the next level it does have.

#include <QJsonObject>
#include <QVector>

#include <limits>

namespace fincept::services::equity {

inline constexpr double kNoAmount = std::numeric_limits<double>::quiet_NaN();

/// Which statement the company files.
enum class IncomeLayout { Company, Bank, Insurer };

/// The lines of one income statement the flow is made of.
struct IncomeLines {
    IncomeLayout layout = IncomeLayout::Company;
    double revenue = kNoAmount; ///< a bank's: after the interest it paid
    double pretax = kNoAmount;
    double tax = kNoAmount;            ///< negative = a credit
    double net_income_all = kNoAmount; ///< including the part of minority holders
    double net_income = kNoAmount;     ///< to ordinary shareholders
    double preferred = kNoAmount;      ///< dividends on preferred stock
    double diluted_shares = kNoAmount; ///< average of the period
    double one_off = kNoAmount;        ///< restructuring, impairments, write-offs: positive = a cost
    // Company
    double cost_of_revenue = kNoAmount;
    double gross_profit = kNoAmount;
    double research = kNoAmount;
    double selling_admin = kNoAmount; ///< selling, general and administrative together
    double selling = kNoAmount;       ///< its two parts, where both are filed
    double admin = kNoAmount;
    double depreciation = kNoAmount; ///< only where it is a line of its own among the operating costs
    double operating_income = kNoAmount;
    double interest_expense = kNoAmount;
    double interest_income = kNoAmount;
    // Bank
    double interest_received = kNoAmount;
    double interest_paid = kNoAmount;
    double net_interest = kNoAmount;
    double credit_losses = kNoAmount; ///< provisions; negative = a release
    double staff = kNoAmount;
    double premises = kNoAmount;
    double outside_services = kNoAmount;
    double marketing = kNoAmount;
    double other_costs = kNoAmount; ///< running costs without a line of their own
    // Insurer
    double premiums = kNoAmount;
    double investment_income = kNoAmount;
    double claims = kNoAmount;
    double claims_handling = kNoAmount;
};

/// Reads the lines from a statement column (yfinance line names).
IncomeLines income_lines(const QJsonObject& column, IncomeLayout layout);

enum class FlowLine {
    // Levels and sources
    Revenue,
    GrossProfit,
    OperatingIncome,
    PretaxIncome,
    NetIncome,
    InterestReceived,
    NetInterest,
    OtherRevenue, ///< a bank's fees and trading; an insurer's revenue beside premiums and investments
    Premiums,
    InvestmentIncome,
    // Costs. The same line can come in as income: a tax credit, provisions released.
    CostOfRevenue,
    OperatingCosts, ///< the sum of the lines below it, or all there is when none is filed
    Research,
    SellingAdmin,
    Selling,
    Admin,
    Depreciation,
    OtherOperating, ///< operating costs without a line of their own
    InterestExpense,
    InterestIncome,
    OneOff,
    NonOperating,      ///< between operating income and profit before tax, the interest among it
    OtherNonOperating, ///< the same without the interest, which has a line of its own then
    Tax,
    TaxAndOther, ///< the filing does not name the tax
    Preferred,
    AfterTax, ///< minority holders, discontinued operations, what is left after tax
    InterestPaid,
    CreditLosses,
    Staff,
    Premises,
    OutsideServices,
    Marketing,
    OtherBankCosts,
    CreditAndOther, ///< what the running costs leave open: the filing does not name the credit losses
    Claims,
    ClaimsHandling,
    OtherInsurerCosts,
    AllCosts, ///< revenue to profit in one step: nothing in between is filed
    NetLoss,
};

struct FlowNode {
    FlowLine line = FlowLine::Revenue;
    /// Money in beside the revenue: other income, a credit, a release, and the loss that pays for the rest.
    bool inflow = false;
    int column = 0;
    double amount = 0;        ///< > 0
    double share = kNoAmount; ///< of revenue
    double prior = kNoAmount; ///< a year earlier, counted the same way: negative when it went the other way
    double prior_share = kNoAmount;
};

struct FlowLink {
    int from = 0;
    int to = 0;
    double amount = 0;
};

struct IncomeFlow {
    enum class Status {
        Ok,
        NoRevenue,   ///< not filed, zero or negative: nothing to split
        NoNetIncome, ///< not filed: the end of the flow is not known
    };
    Status status = Status::NoRevenue;
    QVector<FlowNode> nodes; ///< by column, top to bottom inside a column
    QVector<FlowLink> links;
    double revenue = kNoAmount;
    double prior_revenue = kNoAmount;
    double net_income = kNoAmount;
    double prior_net_income = kNoAmount;
    int find(FlowLine line) const; ///< −1 = not in the picture
};
/// `year_ago` may be all NaN; it only fills the `prior` figures.
IncomeFlow income_flow(const IncomeLines& now, const IncomeLines& year_ago);

// ── Earnings per share ───────────────────────────────────────────────────────

/// Growth of net income to ordinary shareholders per diluted share, split into its three factors.
struct EpsDrivers {
    enum class Status {
        Ok,
        NotReported, ///< revenue, net income or the share count is missing in one of the periods
        Loss,        ///< a loss in the period: no growth rate, no split
        LossBefore,  ///< a loss a year earlier
        ShareBreak,  ///< the share count changed like in a stock split: not per the same share
    };
    Status status = Status::NotReported;
    double revenue = kNoAmount;
    double prior_revenue = kNoAmount;
    double margin = kNoAmount; ///< net income to ordinary shareholders ÷ revenue
    double prior_margin = kNoAmount;
    double shares = kNoAmount;
    double prior_shares = kNoAmount;
    double eps = kNoAmount; ///< per diluted share, reporting currency
    double prior_eps = kNoAmount;
    double growth = kNoAmount; ///< fraction; the three parts add up to it
    double from_revenue = kNoAmount;
    double from_margin = kNoAmount;
    double from_shares = kNoAmount; ///< positive when there are fewer of them
};
EpsDrivers eps_drivers(const IncomeLines& now, const IncomeLines& year_ago);

// ── What stands out ──────────────────────────────────────────────────────────

/// One finding, ready to be put into words; `weight` orders them, highest first. At most one per figure.
struct IncomeFact {
    enum class Kind {
        Kept,         ///< a = net income ÷ revenue, b = a year earlier (NaN = not known)
        Lost,         ///< a = net loss ÷ revenue (positive), b = a year earlier (negative = a profit then)
        CoveredLoss,  ///< operations lost a of revenue, other income made it a profit
        OutsideShare, ///< a = part of the profit before tax that did not come from operations
        OutsideCost,  ///< a = part of the operating income that interest and other costs took
        CostShift,    ///< line = the cost whose share of revenue moved most, a = its share, b = the change
        // The next four say how profit (line = which level) followed revenue; one of them at most.
        ExtraRevenue, ///< of the added revenue a became profit, b = the rate of the year before
        CostsFell,    ///< revenue grew a, the costs changed by b (negative)
        CostsOutran,  ///< revenue grew a, profit changed by b (negative; <= -1 = it became a loss)
        FellFaster,   ///< revenue changed by a (negative), profit by b, which is more
        TaxRate,      ///< a = tax ÷ profit before tax, b = a year earlier, c = growth of net income at the old
                      ///< rate, d = the growth as it was
    };
    Kind kind = Kind::Kept;
    double weight = 0;
    FlowLine line = FlowLine::Revenue;
    double a = kNoAmount;
    double b = kNoAmount;
    double c = kNoAmount;
    double d = kNoAmount;
};
QVector<IncomeFact> income_facts(const IncomeLines& now, const IncomeLines& year_ago, const IncomeFlow& flow);

} // namespace fincept::services::equity
