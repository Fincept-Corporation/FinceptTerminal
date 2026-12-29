#include "services/equity/IncomeFlow.h"

#include "services/equity/GrowthSplit.h"

#include <QLatin1String>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace fincept::services::equity {

namespace {

// All as a part of revenue.
constexpr double kIncflRounding = 1e-4; ///< a smaller difference is rounding in the filing
constexpr double kIncflLeast = 0.01;    ///< a smaller line goes into "other"
constexpr double kIncflLevel = 0.02;    ///< profit before tax is a level of its own from here on

bool incfl_ok(double v) {
    return std::isfinite(v);
}

double incfl_get(const QJsonObject& o, std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isDouble() && incfl_ok(v.toDouble()))
            return v.toDouble();
        if (v.isString()) {
            bool ok = false;
            const double d = v.toString().toDouble(&ok);
            if (ok && incfl_ok(d))
                return d;
        }
    }
    return kNoAmount;
}

/// A cost line. One below zero is a correction inside the costs, not an income: it is left to the costs
/// without a name, where it only makes them smaller.
double incfl_cost(const QJsonObject& o, std::initializer_list<const char*> keys) {
    const double v = incfl_get(o, keys);
    return v >= 0 ? v : kNoAmount;
}

double incfl_or_none(double v) {
    return incfl_ok(v) ? v : 0;
}

/// The running costs from the total some banks file beside the lines, or instead of them. One that leaves
/// clearly less than the profit has the interest paid in it: it is no such total. A one-off cost and a
/// provision are shown beside the running costs. When they and the total are more than there is between
/// revenue and profit, they are in the total as well and are taken out of it.
double incfl_running_total(const QJsonObject& o, const IncomeLines& l) {
    double total = incfl_cost(o, {"Operating Expense"});
    const double room = l.revenue - l.pretax;
    if (!incfl_ok(total) || total > room + 0.1 * l.revenue)
        return kNoAmount;
    const double most = room + kIncflRounding * l.revenue;
    if (total > most)
        return total; // other income or a release covers a part of it
    double spent = total;
    const double provision = std::abs(incfl_get(o, {"Credit Losses Provision", "Provision For Doubtful Accounts"}));
    for (const double beside : {l.one_off, provision}) {
        if (!(beside > 0))
            continue;
        if (spent + beside > most)
            total -= beside;
        else
            spent += beside;
    }
    return total;
}

/// The running costs of a bank. Many filings have no total for them, only the lines.
void incfl_bank_costs(const QJsonObject& o, IncomeLines* l) {
    l->staff = incfl_cost(o, {"Salaries And Wages"});
    l->premises = incfl_cost(o, {"Occupancy And Equipment"});
    l->outside_services = incfl_cost(o, {"Professional Expense And Contract Services Expense"});
    l->marketing = l->selling;
    // Staff and marketing are inside the selling, general and administrative costs: what else is in them
    // is a line of its own.
    const double named = incfl_or_none(l->staff) + incfl_or_none(l->marketing);
    if (named > 0) {
        const double rest = incfl_ok(l->selling_admin) ? l->selling_admin - named : l->admin - incfl_or_none(l->staff);
        l->admin = rest > 0 ? rest : kNoAmount;
        l->selling_admin = kNoAmount;
    } else if (incfl_ok(l->selling_admin)) {
        l->admin = kNoAmount; // inside it as well
    }
    l->other_costs = incfl_cost(o, {"Other Non Interest Expense"});
    const double lines = named + incfl_or_none(l->selling_admin) + incfl_or_none(l->admin) +
                         incfl_or_none(l->premises) + incfl_or_none(l->outside_services);
    const double filed = incfl_cost(o, {"Non Interest Expense"});
    if (!incfl_ok(l->other_costs)) {
        const double rest = filed - lines;
        l->other_costs = rest > 0 ? rest : kNoAmount;
    }
    if (!incfl_ok(filed)) { // the other total counts only where it is more than all the lines
        const double total = incfl_running_total(o, *l);
        if (total - lines - incfl_or_none(l->other_costs) > kIncflRounding * l->revenue)
            l->other_costs = total - lines;
    }
}

/// What a bank provided for credit losses, > 0 as a cost, < 0 as a release. The sign in the source is not
/// a safe guide (a charge can stand there with a minus), but the statement tells: it is what is missing
/// between revenue, running costs and profit before tax. NaN when that cannot be worked out; the amount
/// is then part of the costs without a name.
double incfl_provision(const QJsonObject& o, const IncomeLines& l) {
    const double amount = std::abs(incfl_get(o, {"Credit Losses Provision", "Provision For Doubtful Accounts"}));
    double running = incfl_cost(o, {"Non Interest Expense"});
    if (!incfl_ok(running)) {
        running = 0;
        for (const double line :
             {l.staff, l.marketing, l.selling_admin, l.admin, l.premises, l.outside_services, l.other_costs})
            running += incfl_or_none(line);
    }
    if (running <= 0)
        return kNoAmount;
    const double missing = l.revenue - running - incfl_or_none(l.one_off) - l.pretax;
    return !incfl_ok(missing) ? kNoAmount : missing >= 0 ? amount : -amount;
}

/// One line between two levels: a cost (> 0) or an income (< 0), and the same a year earlier.
struct IncflItem {
    FlowLine line = FlowLine::AllCosts;
    double amount = 0;
    double prior = kNoAmount;
    bool grouped = false; ///< shown under the node that adds the operating costs up
};

struct IncflStage {
    FlowLine level = FlowLine::NetIncome; ///< the level it ends in
    double end = 0;
    double prior_end = kNoAmount;
    QVector<IncflItem> items;
};

struct IncflLine {
    FlowLine line = FlowLine::AllCosts;
    double now = kNoAmount;
    double prior = kNoAmount;
    double least = kIncflLeast;
    bool grouped = false;
    bool maybe_inside = false; ///< some filings count it inside another line as well
};

/// The stage from one level to the next. What its lines leave unexplained becomes the item `rest`.
IncflStage incfl_stage(FlowLine level, double from, double end, double prior_from, double prior_end,
                       const QVector<IncflLine>& lines, FlowLine rest, bool rest_grouped, double revenue) {
    IncflStage s;
    s.level = level;
    s.end = end;
    s.prior_end = prior_end;
    double left = from - end;
    double prior_left = prior_from - prior_end;
    for (const IncflLine& l : lines) {
        if (!incfl_ok(l.now) || std::abs(l.now) < std::max(l.least, kIncflRounding) * revenue)
            continue;
        if (l.maybe_inside && l.now > left + kIncflRounding * revenue)
            continue; // more than is left: it was counted already
        s.items.append({l.line, l.now, l.prior, l.grouped});
        left -= l.now;
        prior_left -= l.prior; // a line missing a year earlier leaves nothing comparable for the rest
    }
    if (std::abs(left) > kIncflRounding * revenue)
        s.items.append({rest, left, prior_left, rest_grouped});
    return s;
}

struct IncflShare {
    int node = 0;
    double amount = 0;
};

/// Pays the uses from the sources, both in their order, and returns what stays unpaid.
QVector<IncflShare> incfl_pay(QVector<IncflShare> sources, QVector<IncflShare> uses, double nothing,
                              QVector<FlowLink>* links) {
    qsizetype i = 0;
    qsizetype k = 0;
    while (i < sources.size() && k < uses.size()) {
        const double x = std::min(sources.at(i).amount, uses.at(k).amount);
        if (x > nothing)
            links->append({sources.at(i).node, uses.at(k).node, x});
        sources[i].amount -= x;
        uses[k].amount -= x;
        if (sources.at(i).amount <= nothing)
            ++i;
        if (uses.at(k).amount <= nothing)
            ++k;
    }
    return uses.mid(k);
}

/// The two parts of selling, general and administrative costs when they add up to it, else the sum.
void incfl_overheads(const IncomeLines& now, const IncomeLines& old, bool grouped, QVector<IncflLine>* out) {
    const double parts = now.selling + now.admin;
    const bool split = incfl_ok(parts) && (!incfl_ok(now.selling_admin) ||
                                           std::abs(parts - now.selling_admin) <= 0.02 * std::abs(now.selling_admin));
    if (split || !incfl_ok(now.selling_admin)) {
        out->append({FlowLine::Selling, now.selling, old.selling, kIncflLeast, grouped, false});
        out->append({FlowLine::Admin, now.admin, old.admin, kIncflLeast, grouped, false});
    } else {
        out->append({FlowLine::SellingAdmin, now.selling_admin, old.selling_admin, kIncflLeast, grouped, false});
    }
}

/// From profit before tax to net income.
IncflStage incfl_after_tax(double from, double prior_from, const IncomeLines& now, const IncomeLines& old,
                           QVector<IncflLine> lines) {
    if (incfl_ok(now.tax))
        lines.prepend({FlowLine::Tax, now.tax, old.tax, 0, false, false});
    lines.append({FlowLine::Preferred, now.preferred, old.preferred, kIncflLeast, false, true});
    return incfl_stage(FlowLine::NetIncome, from, now.net_income, prior_from, old.net_income, lines,
                       incfl_ok(now.tax) ? FlowLine::AfterTax : FlowLine::TaxAndOther, false, now.revenue);
}

/// Revenue to net income of a company that sells goods or services.
void incfl_company(const IncomeLines& now, const IncomeLines& old, QVector<IncflStage>* stages) {
    const double revenue = now.revenue;
    double at = revenue;
    double prior_at = old.revenue;
    if (std::abs(revenue - now.gross_profit) > kIncflRounding * revenue) { // false when it is not filed
        stages->append(
            incfl_stage(FlowLine::GrossProfit, at, now.gross_profit, prior_at, old.gross_profit,
                        {{FlowLine::CostOfRevenue, now.cost_of_revenue, old.cost_of_revenue, 0, false, false}},
                        FlowLine::OtherOperating, false, revenue));
        at = now.gross_profit;
        prior_at = old.gross_profit;
    }

    QVector<IncflLine> costs{{FlowLine::Research, now.research, old.research, kIncflLeast, true, false}};
    incfl_overheads(now, old, true, &costs);
    costs.append({FlowLine::Depreciation, now.depreciation, old.depreciation, kIncflLeast, true, true});
    if (!incfl_ok(now.gross_profit))
        costs.append({FlowLine::CostOfRevenue, now.cost_of_revenue, old.cost_of_revenue, kIncflLeast, true, true});
    const bool named = std::any_of(costs.cbegin(), costs.cend(), [revenue](const IncflLine& l) {
        return incfl_ok(l.now) && l.now >= l.least * revenue;
    });
    const bool operating = incfl_ok(now.operating_income);
    const bool pretax = incfl_ok(now.pretax);
    if (!operating && !pretax) { // nothing filed between the costs and net income
        stages->append(incfl_stage(FlowLine::NetIncome, at, now.net_income, prior_at, old.net_income, costs,
                                   named ? FlowLine::OtherOperating : FlowLine::AllCosts, true, revenue));
        return;
    }
    const FlowLine level = operating ? FlowLine::OperatingIncome : FlowLine::PretaxIncome;
    const double end = operating ? now.operating_income : now.pretax;
    const double prior_end = operating ? old.operating_income : old.pretax;
    stages->append(incfl_stage(level, at, end, prior_at, prior_end, costs,
                               named ? FlowLine::OtherOperating : FlowLine::OperatingCosts, true, revenue));
    at = end;
    prior_at = prior_end;
    if (!operating) {
        stages->append(incfl_after_tax(at, prior_at, now, old, {}));
        return;
    }
    if (!pretax) {
        stages->append(incfl_stage(FlowLine::NetIncome, at, now.net_income, prior_at, old.net_income,
                                   {{FlowLine::Tax, now.tax, old.tax, 0, false, false}}, FlowLine::NonOperating, false,
                                   revenue));
        return;
    }

    // Between operating income and profit before tax: a level of its own only where something large
    // happens there, so that the picture keeps its shape from one period to the next.
    const double between = now.operating_income - now.pretax;
    const auto large = [revenue](double v) { return incfl_ok(v) && std::abs(v) >= kIncflLevel * revenue; };
    if (large(between) || large(now.interest_expense) || large(now.interest_income) || large(now.one_off)) {
        IncflStage s = incfl_stage(FlowLine::PretaxIncome, at, now.pretax, prior_at, old.pretax,
                                   {{FlowLine::InterestExpense, now.interest_expense, old.interest_expense},
                                    {FlowLine::InterestIncome, -now.interest_income, -old.interest_income},
                                    {FlowLine::OneOff, now.one_off, old.one_off}},
                                   FlowLine::NonOperating, false, revenue);
        // The rest holds the interest only as long as that is too small to be shown by itself.
        const auto shown = [&s](FlowLine line) {
            return std::any_of(s.items.cbegin(), s.items.cend(), [line](const IncflItem& i) { return i.line == line; });
        };
        const bool paid = shown(FlowLine::InterestExpense);
        const bool earned = shown(FlowLine::InterestIncome);
        for (IncflItem& item : s.items) {
            if (item.line == FlowLine::NonOperating && (item.amount > 0 ? paid : earned))
                item.line = FlowLine::OtherNonOperating;
        }
        stages->append(s);
        stages->append(incfl_after_tax(now.pretax, old.pretax, now, old, {}));
    } else {
        stages->append(
            incfl_after_tax(at, prior_at, now, old,
                            {{FlowLine::NonOperating, between, old.operating_income - old.pretax, 0, false, false}}));
    }
}

void incfl_bank(const IncomeLines& now, const IncomeLines& old, QVector<IncflStage>* stages) {
    const bool losses = incfl_ok(now.credit_losses);
    const double end = incfl_ok(now.pretax) ? now.pretax : now.net_income;
    const double prior_end = incfl_ok(now.pretax) ? old.pretax : old.net_income;
    QVector<IncflLine> costs{
        {FlowLine::CreditLosses, now.credit_losses, old.credit_losses, 0, false, false},
        {FlowLine::OneOff, now.one_off, old.one_off, kIncflLeast, false, false},
        {FlowLine::Staff, now.staff, old.staff, kIncflLeast, true, false},
        {FlowLine::SellingAdmin, now.selling_admin, old.selling_admin, kIncflLeast, true, false},
        {FlowLine::Admin, now.admin, old.admin, kIncflLeast, true, false},
        {FlowLine::Premises, now.premises, old.premises, kIncflLeast, true, false},
        {FlowLine::OutsideServices, now.outside_services, old.outside_services, kIncflLeast, true, false},
        {FlowLine::Marketing, now.marketing, old.marketing, kIncflLeast, true, false}};
    // Once the credit losses are named, all that is left are running costs. Else it is the credit losses
    // and whatever comes with them: beside the running costs, and not called a provision.
    if (!losses) {
        // Without any line it is all the running costs, else what the lines leave out. Beside other lines a
        // year earlier it was another sum: nothing to compare with.
        bool alone = true;
        double prior = old.other_costs;
        for (const IncflLine& l : std::as_const(costs)) {
            if (!l.grouped)
                continue;
            alone = alone && !incfl_ok(l.now);
            if (incfl_ok(l.now) != incfl_ok(l.prior))
                prior = kNoAmount;
        }
        costs.append({alone ? FlowLine::OperatingCosts : FlowLine::OtherBankCosts, now.other_costs, prior, kIncflLeast,
                      true, false});
    }
    const bool named = std::any_of(costs.cbegin(), costs.cend(), [&now](const IncflLine& l) {
        return l.grouped && incfl_ok(l.now) && l.now >= l.least * now.revenue;
    });
    const FlowLine rest = losses ? (named ? FlowLine::OtherBankCosts : FlowLine::OperatingCosts)
                                 : (named ? FlowLine::CreditAndOther : FlowLine::AllCosts);
    stages->append(incfl_stage(incfl_ok(now.pretax) ? FlowLine::PretaxIncome : FlowLine::NetIncome, now.revenue, end,
                               old.revenue, prior_end, costs, rest, losses, now.revenue));
    if (incfl_ok(now.pretax))
        stages->append(incfl_after_tax(now.pretax, old.pretax, now, old, {}));
}

void incfl_insurer(const IncomeLines& now, const IncomeLines& old, QVector<IncflStage>* stages) {
    const double end = incfl_ok(now.pretax) ? now.pretax : now.net_income;
    const double prior_end = incfl_ok(now.pretax) ? old.pretax : old.net_income;
    QVector<IncflLine> costs{
        {FlowLine::Claims, now.claims, old.claims, 0, false, false},
        {FlowLine::ClaimsHandling, now.claims_handling, old.claims_handling, kIncflLeast, false, true}};
    incfl_overheads(now, old, false, &costs);
    costs.append({FlowLine::OtherOperating, now.other_costs, old.other_costs, kIncflLeast, false, true});
    costs.append({FlowLine::InterestExpense, now.interest_expense, old.interest_expense, kIncflLeast, false, true});
    stages->append(incfl_stage(
        incfl_ok(now.pretax) ? FlowLine::PretaxIncome : FlowLine::NetIncome, now.revenue, end, old.revenue, prior_end,
        costs, incfl_ok(now.claims) ? FlowLine::OtherInsurerCosts : FlowLine::AllCosts, false, now.revenue));
    if (incfl_ok(now.pretax))
        stages->append(incfl_after_tax(now.pretax, old.pretax, now, old, {}));
}

double incfl_ratio(double part, double whole) {
    return incfl_ok(part) && incfl_ok(whole) && whole > 0 ? part / whole : kNoAmount;
}

} // namespace

IncomeLines income_lines(const QJsonObject& o, IncomeLayout layout) {
    IncomeLines l;
    l.layout = layout;
    l.revenue = incfl_get(o, {"Total Revenue", "Operating Revenue"});
    l.pretax = incfl_get(o, {"Pretax Income"});
    l.tax = incfl_get(o, {"Tax Provision"});
    l.net_income_all = incfl_get(o, {"Net Income Including Noncontrolling Interests"});
    l.net_income = incfl_get(o, {"Net Income Common Stockholders", "Net Income"});
    l.preferred = incfl_cost(o, {"Preferred Stock Dividends"});
    l.diluted_shares = incfl_get(o, {"Diluted Average Shares", "Basic Average Shares"});
    l.selling_admin = incfl_cost(o, {"Selling General And Administration"});
    l.selling = incfl_cost(o, {"Selling And Marketing Expense"});
    l.admin = incfl_cost(o, {"General And Administrative Expense"});
    switch (layout) {
        case IncomeLayout::Company:
            l.cost_of_revenue = incfl_cost(o, {"Cost Of Revenue"});
            l.gross_profit = incfl_get(o, {"Gross Profit"});
            if (!incfl_ok(l.gross_profit))
                l.gross_profit = l.revenue - l.cost_of_revenue;
            if (!incfl_ok(l.cost_of_revenue))
                l.cost_of_revenue = l.revenue - l.gross_profit;
            // Neither is filed: there is no gross profit then. The source still works a cost of revenue out,
            // which can hold any part of the operating costs: a line at most, never a level.
            if (!incfl_ok(l.cost_of_revenue))
                l.cost_of_revenue = incfl_cost(o, {"Reconciled Cost Of Revenue"});
            l.research = incfl_cost(o, {"Research And Development"});
            l.depreciation = incfl_cost(o, {"Depreciation And Amortization In Income Statement",
                                            "Depreciation Amortization Depletion Income Statement"});
            l.operating_income = incfl_get(o, {"Operating Income", "Total Operating Income As Reported"});
            l.interest_expense = incfl_cost(o, {"Interest Expense Non Operating", "Interest Expense"});
            l.interest_income = incfl_get(o, {"Interest Income Non Operating", "Interest Income"});
            l.one_off = -incfl_get(o, {"Special Income Charges"});
            break;
        case IncomeLayout::Bank:
            l.interest_received = incfl_get(o, {"Interest Income"});
            l.interest_paid = incfl_cost(o, {"Interest Expense"});
            l.net_interest = incfl_get(o, {"Net Interest Income"});
            l.one_off = -incfl_get(o, {"Special Income Charges"});
            incfl_bank_costs(o, &l);
            l.credit_losses = incfl_provision(o, l);
            break;
        case IncomeLayout::Insurer:
            l.premiums = incfl_get(o, {"Total Premiums Earned", "Net Premiums Written"});
            l.investment_income = incfl_get(o, {"Net Investment Income", "Interest Income"});
            l.claims = incfl_cost(o, {"Net Policyholder Benefits And Claims", "Policyholder Benefits Gross"});
            l.claims_handling = incfl_cost(o, {"Loss Adjustment Expense"});
            if (std::abs(l.claims_handling - l.claims) <= 0.001 * l.claims)
                l.claims_handling = kNoAmount; // the source gives the claims under both names
            l.other_costs = incfl_cost(o, {"Other Operating Expenses"});
            l.interest_expense = incfl_cost(o, {"Interest Expense Non Operating", "Interest Expense"});
            break;
    }
    return l;
}

int IncomeFlow::find(FlowLine line) const {
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).line == line)
            return i;
    }
    return -1;
}

IncomeFlow income_flow(const IncomeLines& now, const IncomeLines& old) {
    IncomeFlow f;
    f.revenue = now.revenue;
    f.prior_revenue = old.revenue;
    f.net_income = now.net_income;
    f.prior_net_income = old.net_income;
    if (!incfl_ok(now.revenue) || now.revenue <= 0)
        return f;
    if (!incfl_ok(now.net_income)) {
        f.status = IncomeFlow::Status::NoNetIncome;
        return f;
    }
    f.status = IncomeFlow::Status::Ok;
    const double revenue = now.revenue;

    // What revenue itself is made of, for a bank and an insurer.
    FlowLine first = FlowLine::Revenue;
    double level = revenue;
    double prior_level = old.revenue;
    QVector<IncflStage> stages;
    if (now.layout == IncomeLayout::Bank && incfl_ok(now.net_interest)) {
        const double paid = now.interest_received - now.net_interest;
        const bool gross =
            incfl_ok(paid) && now.interest_received > 0 && paid >= 0 &&
            (!incfl_ok(now.interest_paid) || std::abs(paid - now.interest_paid) <= kIncflLevel * revenue);
        if (gross) {
            first = FlowLine::InterestReceived;
            level = now.interest_received;
            prior_level = old.interest_received;
            stages.append(incfl_stage(FlowLine::NetInterest, level, now.net_interest, prior_level, old.net_interest, {},
                                      FlowLine::InterestPaid, false, revenue));
        } else if (now.net_interest > 0) {
            first = FlowLine::NetInterest;
            level = now.net_interest;
            prior_level = old.net_interest;
        }
        if (first != FlowLine::Revenue)
            stages.append(incfl_stage(FlowLine::Revenue, now.net_interest, revenue, old.net_interest, old.revenue, {},
                                      FlowLine::OtherRevenue, false, revenue));
    } else if (now.layout == IncomeLayout::Insurer && now.premiums > 0 && now.premiums <= revenue * 1.05) {
        first = FlowLine::Premiums;
        level = now.premiums;
        prior_level = old.premiums;
        stages.append(incfl_stage(FlowLine::Revenue, level, revenue, prior_level, old.revenue,
                                  {{FlowLine::InvestmentIncome, -now.investment_income, -old.investment_income}},
                                  FlowLine::OtherRevenue, false, revenue));
    }
    switch (now.layout) {
        case IncomeLayout::Company:
            incfl_company(now, old, &stages);
            break;
        case IncomeLayout::Bank:
            incfl_bank(now, old, &stages);
            break;
        case IncomeLayout::Insurer:
            incfl_insurer(now, old, &stages);
            break;
    }

    // Where a node stands inside its column, top to bottom.
    enum Band { kJoinsAbove, kLevel, kJoinsBelow, kLoss, kCost, kPart };
    QVector<int> band;
    const auto add = [&f, &band, &old, revenue](FlowLine line, bool inflow, int column, Band where, double amount,
                                                double prior) {
        FlowNode n;
        n.line = line;
        n.inflow = inflow;
        n.column = column;
        n.amount = amount;
        n.share = amount / revenue;
        n.prior = prior;
        n.prior_share = incfl_ratio(prior, old.revenue);
        f.nodes.append(n);
        band.append(where);
        return static_cast<int>(f.nodes.size()) - 1;
    };

    const double nothing = 1e-9 * revenue;
    int column = 0; // of the last positive level
    int at = add(first, false, column, kLevel, level, prior_level);
    QVector<IncflShare> unpaid;
    for (const IncflStage& s : std::as_const(stages)) {
        QVector<IncflShare> sources;
        QVector<IncflShare> uses = unpaid;
        if (level > 0)
            sources.append({at, level});
        QVector<IncflItem> parts;
        bool has_costs = false;
        for (const IncflItem& item : s.items) {
            has_costs = has_costs || item.amount > 0;
            if (item.amount > 0 && item.grouped)
                parts.append(item);
        }
        for (const IncflItem& item : s.items) {
            if (item.amount > 0 && !item.grouped)
                uses.append({add(item.line, false, column + 1, kCost, item.amount, item.prior), item.amount});
        }
        if (parts.size() == 1) {
            const IncflItem& only = parts.first();
            uses.append({add(only.line, false, column + 1, kCost, only.amount, only.prior), only.amount});
        } else if (parts.size() > 1) {
            double sum = 0;
            double prior = 0;
            for (const IncflItem& p : std::as_const(parts)) {
                sum += p.amount;
                prior += p.prior;
            }
            const int group = add(FlowLine::OperatingCosts, false, column + 1, kCost, sum, prior);
            for (const IncflItem& p : std::as_const(parts))
                f.links.append({group, add(p.line, false, column + 2, kPart, p.amount, p.prior), p.amount});
            uses.append({group, sum});
        }
        for (const IncflItem& item : s.items) {
            if (item.amount < 0)
                sources.append({add(item.line, true, column, s.end > 0 && has_costs ? kJoinsAbove : kJoinsBelow,
                                    -item.amount, -item.prior),
                                -item.amount});
        }
        if (s.end > 0) {
            at = add(s.level, false, column + 1, kLevel, s.end, s.prior_end);
            uses.append({at, s.end});
        }
        unpaid = incfl_pay(sources, uses, nothing, &f.links);
        level = s.end;
        if (s.end > 0) {
            ++column;
            unpaid.clear(); // at most rounding in the filing
        }
    }
    double loss = 0;
    for (const IncflShare& u : std::as_const(unpaid))
        loss += u.amount;
    if (loss > kIncflRounding * revenue) {
        const int node = add(FlowLine::NetLoss, true, column, kLoss, loss, -old.net_income);
        for (const IncflShare& u : std::as_const(unpaid))
            f.links.append({node, u.node, u.amount});
    }

    // Columns from left to right, each from top to bottom.
    QVector<int> order(f.nodes.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&f, &band](int a, int b) {
        return std::pair(f.nodes.at(a).column, band.at(a)) < std::pair(f.nodes.at(b).column, band.at(b));
    });
    QVector<FlowNode> sorted;
    QVector<int> moved(order.size());
    for (int i = 0; i < order.size(); ++i) {
        moved[order.at(i)] = i;
        sorted.append(f.nodes.at(order.at(i)));
    }
    f.nodes = sorted;
    for (FlowLink& l : f.links) {
        l.from = moved.at(l.from);
        l.to = moved.at(l.to);
    }
    return f;
}

EpsDrivers eps_drivers(const IncomeLines& now, const IncomeLines& old) {
    EpsDrivers d;
    d.revenue = now.revenue;
    d.prior_revenue = old.revenue;
    d.margin = incfl_ratio(now.net_income, now.revenue);
    d.prior_margin = incfl_ratio(old.net_income, old.revenue);
    d.shares = now.diluted_shares;
    d.prior_shares = old.diluted_shares;
    d.eps = incfl_ratio(now.net_income, now.diluted_shares);
    d.prior_eps = incfl_ratio(old.net_income, old.diluted_shares);
    if (!incfl_ok(d.margin) || !incfl_ok(d.prior_margin) || !incfl_ok(d.eps) || !incfl_ok(d.prior_eps))
        return d;
    if (now.net_income <= 0) {
        d.status = EpsDrivers::Status::Loss;
        return d;
    }
    if (old.net_income <= 0) {
        d.status = EpsDrivers::Status::LossBefore;
        return d;
    }
    if (looks_like_split(d.shares / d.prior_shares)) {
        d.status = EpsDrivers::Status::ShareBreak;
        return d;
    }
    const QVector<double> parts =
        split_growth({d.revenue / d.prior_revenue, d.margin / d.prior_margin, d.prior_shares / d.shares});
    if (parts.size() != 3)
        return d;
    d.status = EpsDrivers::Status::Ok;
    d.growth = d.eps / d.prior_eps - 1;
    d.from_revenue = parts.at(0);
    d.from_margin = parts.at(1);
    d.from_shares = parts.at(2);
    return d;
}

QVector<IncomeFact> income_facts(const IncomeLines& now, const IncomeLines& old, const IncomeFlow& flow) {
    using Kind = IncomeFact::Kind;
    QVector<IncomeFact> out;
    if (flow.status != IncomeFlow::Status::Ok)
        return out;
    const auto add = [&out](Kind kind, double weight) -> IncomeFact& {
        IncomeFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    const double revenue = now.revenue;
    const double margin = now.net_income / revenue;
    const double prior_margin = incfl_ratio(old.net_income, old.revenue);
    if (now.net_income >= 0) {
        IncomeFact& f = add(Kind::Kept, 100);
        f.a = margin;
        f.b = prior_margin;
    } else {
        IncomeFact& f = add(Kind::Lost, 100);
        f.a = -margin;
        f.b = -prior_margin;
    }

    // What happens between operating income and profit before tax.
    const double op = now.operating_income;
    if (incfl_ok(op) && incfl_ok(now.pretax)) {
        if (op < 0 && now.net_income > 0) {
            add(Kind::CoveredLoss, 90).a = -op / revenue;
        } else if (op > 0 && now.pretax > 0) {
            const double outside = (now.pretax - op) / now.pretax;
            const double lost = (op - now.pretax) / op;
            if (outside >= 0.15)
                add(Kind::OutsideShare, 75).a = outside;
            else if (lost >= 0.2)
                add(Kind::OutsideCost, 74).a = lost;
        }
    }

    // A tax rate that moved a lot makes net income grow or fall without the business doing so.
    if (now.pretax > 0 && old.pretax > 0 && now.net_income > 0 && old.net_income > 0) {
        const double rate = now.tax / now.pretax;
        const double prior_rate = old.tax / old.pretax;
        if (std::abs(rate - prior_rate) >= 0.03 && std::abs(rate) < 1 && std::abs(prior_rate) < 1) {
            IncomeFact f;
            f.kind = Kind::TaxRate;
            f.a = rate;
            f.b = prior_rate;
            f.c = (now.net_income + (rate - prior_rate) * now.pretax) / old.net_income - 1;
            f.d = now.net_income / old.net_income - 1;
            f.weight = std::abs(f.c - f.d) >= 0.05 ? 85 : 55;
            out.append(f);
        }
    }

    // The cost whose part of revenue moved most. A node with parts of its own is only their sum.
    const FlowNode* moved = nullptr;
    for (int i = 0; i < flow.nodes.size(); ++i) {
        const FlowNode& n = flow.nodes.at(i);
        const bool is_cost = n.line >= FlowLine::CostOfRevenue && n.line != FlowLine::NetLoss &&
                             n.line != FlowLine::Tax && n.line != FlowLine::TaxAndOther &&
                             n.line != FlowLine::AfterTax && n.line != FlowLine::Preferred &&
                             n.line != FlowLine::InterestPaid && !n.inflow; // a bank's revenue is after that one
        const bool is_sum =
            std::any_of(flow.links.cbegin(), flow.links.cend(), [i](const FlowLink& l) { return l.from == i; });
        if (!is_cost || is_sum || !incfl_ok(n.prior_share))
            continue;
        if (!moved || std::abs(n.share - n.prior_share) > std::abs(moved->share - moved->prior_share))
            moved = &n;
    }
    if (moved && std::abs(moved->share - moved->prior_share) >= 0.005) {
        IncomeFact& f = add(Kind::CostShift, 70);
        f.line = moved->line;
        f.a = moved->share;
        f.b = moved->share - moved->prior_share;
    }

    // How profit followed revenue.
    const bool by_operations = incfl_ok(op) && incfl_ok(old.operating_income);
    const double profit = by_operations ? op : now.pretax;
    const double prior_profit = by_operations ? old.operating_income : old.pretax;
    const double growth = incfl_ratio(revenue, old.revenue) - 1;
    if (incfl_ok(profit) && prior_profit > 0 && std::abs(growth) >= 0.02) {
        const double change = profit / prior_profit - 1;
        const double added = (profit - prior_profit) / (revenue - old.revenue);
        IncomeFact f;
        f.weight = 60;
        f.line = by_operations ? FlowLine::OperatingIncome : FlowLine::PretaxIncome;
        f.a = growth;
        f.b = change;
        bool said = true;
        if (growth > 0 && change < 0) {
            f.kind = Kind::CostsOutran;
        } else if (growth > 0 && added > 1) {
            f.kind = Kind::CostsFell;
            f.b = (revenue - profit) / (old.revenue - prior_profit) - 1;
        } else if (growth > 0) {
            f.kind = Kind::ExtraRevenue;
            f.a = added;
            f.b = prior_profit / old.revenue;
        } else {
            f.kind = Kind::FellFaster;
            said = change < growth;
        }
        if (said)
            out.append(f);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const IncomeFact& x, const IncomeFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::equity
