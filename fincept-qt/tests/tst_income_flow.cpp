// IncomeFlow: every node of the picture balances, a loss is money in and never a negative band, what
// the filing does not explain is shown, and a growth rate that means nothing is not given.
// Expected figures are worked out by hand from the statement next to them.

#include "services/equity/IncomeFlow.h"

#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <optional>
#include <random>
#include <utility>

using namespace fincept::services::equity;
using Kind = IncomeFact::Kind;
using KV = std::initializer_list<std::pair<const char*, double>>;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

IncomeLines read(KV kv, IncomeLayout layout = IncomeLayout::Company) {
    QJsonObject o;
    for (const auto& [key, value] : kv)
        o.insert(QLatin1String(key), value);
    return income_lines(o, layout);
}

double amount(const IncomeFlow& f, FlowLine line) {
    const int i = f.find(line);
    return i < 0 ? 0 : f.nodes.at(i).amount;
}

double link(const IncomeFlow& f, FlowLine from, FlowLine to) {
    double sum = 0;
    for (const FlowLink& l : f.links) {
        if (f.nodes.at(l.from).line == from && f.nodes.at(l.to).line == to)
            sum += l.amount;
    }
    return sum;
}

int column(const IncomeFlow& f, FlowLine line) {
    const int i = f.find(line);
    return i < 0 ? -1 : f.nodes.at(i).column;
}

/// Empty when all is well: what flows into a node flows out of it, every band goes one column to the
/// right, no amount is negative, and all that comes in from the left ends at the right.
QString trouble(const IncomeFlow& f, double tolerance) {
    if (f.status != IncomeFlow::Status::Ok)
        return QStringLiteral("no flow");
    double in_total = 0;
    double out_total = 0;
    for (int i = 0; i < f.nodes.size(); ++i) {
        const FlowNode& n = f.nodes.at(i);
        double in = 0;
        double out = 0;
        for (const FlowLink& l : f.links) {
            in += l.to == i ? l.amount : 0;
            out += l.from == i ? l.amount : 0;
        }
        const QString name = QStringLiteral("line %1: in %2 out %3 amount %4")
                                 .arg(static_cast<int>(n.line))
                                 .arg(in, 0, 'g', 12)
                                 .arg(out, 0, 'g', 12)
                                 .arg(n.amount, 0, 'g', 12);
        if (!(n.amount > 0) || !std::isfinite(n.share))
            return name;
        if (in > 0 && std::abs(in - n.amount) > tolerance)
            return name;
        if (out > 0 && std::abs(out - n.amount) > tolerance)
            return name;
        if (in <= 0 && out <= 0)
            return name;
        if (in <= 0)
            in_total += n.amount;
        if (out <= 0)
            out_total += n.amount;
        if (i > 0 && f.nodes.at(i - 1).column > n.column)
            return QStringLiteral("columns out of order");
    }
    for (const FlowLink& l : f.links) {
        if (!(l.amount > 0) || f.nodes.at(l.from).column + 1 != f.nodes.at(l.to).column)
            return QStringLiteral("link %1 -> %2").arg(l.from).arg(l.to);
    }
    if (std::abs(in_total - out_total) > tolerance)
        return QStringLiteral("in %1, out %2").arg(in_total, 0, 'g', 12).arg(out_total, 0, 'g', 12);
    return {};
}

#define BALANCED(flow, tolerance)                                                                                      \
    do {                                                                                                               \
        const QString what = trouble(flow, tolerance);                                                                 \
        QVERIFY2(what.isEmpty(), qPrintable(what));                                                                    \
    } while (false)

/// A copy: the list is often a temporary.
std::optional<IncomeFact> find(const QVector<IncomeFact>& facts, Kind kind) {
    for (const IncomeFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return std::nullopt;
}

const KV kApple2024{{"Total Revenue", 391035},
                    {"Cost Of Revenue", 210352},
                    {"Gross Profit", 180683},
                    {"Research And Development", 31370},
                    {"Selling General And Administration", 26097},
                    {"Operating Income", 123216},
                    {"Pretax Income", 123485},
                    {"Tax Provision", 29749},
                    {"Net Income Common Stockholders", 93736},
                    {"Diluted Average Shares", 15408.095}};
const KV kApple2025{{"Total Revenue", 416161},
                    {"Cost Of Revenue", 220960},
                    {"Gross Profit", 195201},
                    {"Research And Development", 34550},
                    {"Selling General And Administration", 27601},
                    {"Operating Income", 133050},
                    {"Pretax Income", 132729},
                    {"Tax Provision", 20719},
                    {"Net Income Common Stockholders", 112010},
                    {"Diluted Average Shares", 15004.697}};

} // namespace

class TstIncomeFlow : public QObject {
    Q_OBJECT
  private slots:
    void a_profit_from_top_to_bottom() {
        const IncomeLines now = read({{"Total Revenue", 1000},
                                      {"Cost Of Revenue", 600},
                                      {"Gross Profit", 400},
                                      {"Research And Development", 50},
                                      {"Selling General And Administration", 150},
                                      {"Operating Income", 200},
                                      {"Interest Expense", 20},
                                      {"Pretax Income", 180},
                                      {"Tax Provision", 36},
                                      {"Net Income", 144}});
        const IncomeLines old = read({{"Total Revenue", 800},
                                      {"Cost Of Revenue", 500},
                                      {"Gross Profit", 300},
                                      {"Research And Development", 48},
                                      {"Selling General And Administration", 132},
                                      {"Operating Income", 120},
                                      {"Interest Expense", 20},
                                      {"Pretax Income", 100},
                                      {"Tax Provision", 20},
                                      {"Net Income", 80}});
        const IncomeFlow f = income_flow(now, old);
        BALANCED(f, 1e-9);
        QCOMPARE(f.nodes.size(), 11);
        QCOMPARE(f.links.size(), 10);
        NEAR(link(f, FlowLine::Revenue, FlowLine::CostOfRevenue), 600, 1e-9);
        NEAR(link(f, FlowLine::GrossProfit, FlowLine::OperatingCosts), 200, 1e-9);
        NEAR(link(f, FlowLine::OperatingCosts, FlowLine::SellingAdmin), 150, 1e-9);
        NEAR(link(f, FlowLine::OperatingIncome, FlowLine::InterestExpense), 20, 1e-9);
        NEAR(link(f, FlowLine::PretaxIncome, FlowLine::NetIncome), 144, 1e-9);
        QCOMPARE(column(f, FlowLine::NetIncome), 4);
        QCOMPARE(f.find(FlowLine::NetLoss), -1);
        // Profit stands on top of its column, the parts of a sum at the bottom.
        QVERIFY(f.find(FlowLine::PretaxIncome) < f.find(FlowLine::InterestExpense));
        QVERIFY(f.find(FlowLine::InterestExpense) < f.find(FlowLine::Research));
        const FlowNode& costs = f.nodes.at(f.find(FlowLine::OperatingCosts));
        NEAR(costs.share, 0.200, 1e-12);
        NEAR(costs.prior, 180, 1e-9);
        NEAR(costs.prior_share, 0.225, 1e-12);
        NEAR(f.nodes.at(f.find(FlowLine::NetIncome)).prior_share, 0.1, 1e-12);
    }

    void small_items_below_operations_join_one_node() {
        // −321 between operating income and profit before tax is 0.08 % of revenue: no level of its own.
        const IncomeFlow f = income_flow(read(kApple2025), read(kApple2024));
        BALANCED(f, 1e-6);
        QCOMPARE(f.find(FlowLine::PretaxIncome), -1);
        NEAR(amount(f, FlowLine::NonOperating), 321, 1e-6);
        const FlowNode& n = f.nodes.at(f.find(FlowLine::NonOperating));
        QVERIFY(!n.inflow);
        NEAR(n.prior, -269, 1e-6); // an income a year earlier
        NEAR(link(f, FlowLine::OperatingIncome, FlowLine::NetIncome), 112010, 1e-6);
        QCOMPARE(column(f, FlowLine::NetIncome), 3);
    }

    void a_loss_pays_for_what_revenue_does_not() {
        const IncomeLines snap = read({{"Total Revenue", 4606},
                                       {"Cost Of Revenue", 2114},
                                       {"Gross Profit", 2492},
                                       {"Research And Development", 1910},
                                       {"Selling And Marketing Expense", 1123},
                                       {"General And Administrative Expense", 857},
                                       {"Selling General And Administration", 1980},
                                       {"Operating Income", -1398},
                                       {"Interest Income", 168},
                                       {"Interest Expense", 22},
                                       {"Pretax Income", -1294},
                                       {"Tax Provision", 28},
                                       {"Net Income", -1322}});
        const IncomeFlow f = income_flow(snap, IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::OperatingIncome), -1);
        QCOMPARE(f.find(FlowLine::NetIncome), -1);
        NEAR(amount(f, FlowLine::NetLoss), 1322, 1e-9);
        NEAR(amount(f, FlowLine::OperatingCosts), 3890, 1e-9);
        NEAR(link(f, FlowLine::GrossProfit, FlowLine::OperatingCosts), 2492, 1e-9);
        NEAR(link(f, FlowLine::InterestIncome, FlowLine::OperatingCosts), 168, 1e-9);
        NEAR(link(f, FlowLine::NetLoss, FlowLine::OperatingCosts), 1230, 1e-9);
        // 22 of interest is too small for a line of its own and joins the 42 the filing does not name.
        NEAR(link(f, FlowLine::NetLoss, FlowLine::NonOperating), 64, 1e-9);
        NEAR(link(f, FlowLine::NetLoss, FlowLine::Tax), 28, 1e-9);
        QVERIFY(f.nodes.at(f.find(FlowLine::NetLoss)).inflow);
        QCOMPARE(column(f, FlowLine::NetLoss), column(f, FlowLine::GrossProfit));
        QVERIFY(amount(f, FlowLine::Selling) > 0 && amount(f, FlowLine::Admin) > 0);
        QVERIFY(std::isnan(f.nodes.at(0).prior_share)); // no year earlier
    }

    void a_gross_loss_starts_beside_revenue() {
        const IncomeLines rivian = read({{"Total Revenue", 4970},
                                         {"Cost Of Revenue", 6170},
                                         {"Gross Profit", -1200},
                                         {"Research And Development", 1613},
                                         {"Selling General And Administration", 1876},
                                         {"Operating Income", -4689},
                                         {"Pretax Income", -4741},
                                         {"Tax Provision", 5},
                                         {"Net Income", -4746}});
        const IncomeFlow f = income_flow(rivian, IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::OtherNonOperating), -1);
        NEAR(amount(f, FlowLine::NonOperating), 52, 1e-9);
        QCOMPARE(column(f, FlowLine::Revenue), 0);
        QCOMPARE(column(f, FlowLine::NetLoss), 0);
        NEAR(link(f, FlowLine::Revenue, FlowLine::CostOfRevenue), 4970, 1e-9);
        NEAR(link(f, FlowLine::NetLoss, FlowLine::CostOfRevenue), 1200, 1e-9);
        NEAR(link(f, FlowLine::NetLoss, FlowLine::OperatingCosts), 3489, 1e-9);
        NEAR(amount(f, FlowLine::NetLoss), 4746, 1e-9);
        QCOMPARE(f.find(FlowLine::GrossProfit), -1);
    }

    void other_income_can_cover_an_operating_loss() {
        const IncomeLines now = read({{"Total Revenue", 100},
                                      {"Cost Of Revenue", 60},
                                      {"Selling General And Administration", 50},
                                      {"Operating Income", -10},
                                      {"Interest Income", 30},
                                      {"Pretax Income", 20},
                                      {"Tax Provision", 5},
                                      {"Net Income", 15}});
        const IncomeFlow f = income_flow(now, IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::NetLoss), -1);
        NEAR(link(f, FlowLine::GrossProfit, FlowLine::SellingAdmin), 40, 1e-9);
        NEAR(link(f, FlowLine::InterestIncome, FlowLine::SellingAdmin), 10, 1e-9);
        NEAR(link(f, FlowLine::InterestIncome, FlowLine::PretaxIncome), 20, 1e-9);
        const std::optional<IncomeFact> covered = find(income_facts(now, IncomeLines(), f), Kind::CoveredLoss);
        QVERIFY(covered);
        NEAR(covered->a, 0.10, 1e-12);
    }

    void the_rest_says_whether_interest_is_in_it() {
        const IncomeFlow f = income_flow(read({{"Total Revenue", 1000},
                                               {"Cost Of Revenue", 500},
                                               {"Operating Income", 300},
                                               {"Interest Expense", 100},
                                               {"Pretax Income", 180},
                                               {"Tax Provision", 40},
                                               {"Net Income", 140}}),
                                         IncomeLines());
        BALANCED(f, 1e-9);
        NEAR(amount(f, FlowLine::InterestExpense), 100, 1e-9);
        NEAR(amount(f, FlowLine::OtherNonOperating), 20, 1e-9);
        QCOMPARE(f.find(FlowLine::NonOperating), -1);
    }

    void a_tax_credit_is_money_in() {
        const IncomeFlow f = income_flow(read({{"Total Revenue", 1000},
                                               {"Cost Of Revenue", 700},
                                               {"Operating Income", 100},
                                               {"Pretax Income", 100},
                                               {"Tax Provision", -10},
                                               {"Net Income", 110}}),
                                         IncomeLines());
        BALANCED(f, 1e-9);
        QVERIFY(f.nodes.at(f.find(FlowLine::Tax)).inflow);
        NEAR(link(f, FlowLine::Tax, FlowLine::NetIncome), 10, 1e-9);
        // No operating cost is named: the 200 up to operating income are one node.
        NEAR(amount(f, FlowLine::OperatingCosts), 200, 1e-9);
    }

    void what_does_not_add_up_is_shown() {
        // 100 − 30 is not 60, and 60 − 20 − 15 is not 20.
        const IncomeFlow f = income_flow(read({{"Total Revenue", 100},
                                               {"Cost Of Revenue", 30},
                                               {"Gross Profit", 60},
                                               {"Research And Development", 20},
                                               {"Selling General And Administration", 15},
                                               {"Operating Income", 20},
                                               {"Pretax Income", 20},
                                               {"Tax Provision", 5},
                                               {"Net Income", 12}}),
                                         IncomeLines());
        BALANCED(f, 1e-9);
        double other = 0;
        for (const FlowNode& n : f.nodes)
            other += n.line == FlowLine::OtherOperating ? n.amount : 0;
        NEAR(other, 10 + 5, 1e-9);
        NEAR(amount(f, FlowLine::AfterTax), 3, 1e-9); // 20 − 5 is not 12 either
    }

    void rounding_is_not_a_node() {
        const IncomeFlow f = income_flow(read({{"Total Revenue", 1e11},
                                               {"Cost Of Revenue", 6e10},
                                               {"Gross Profit", 4e10},
                                               {"Selling General And Administration", 1e10},
                                               {"Operating Income", 3e10 + 1000},
                                               {"Pretax Income", 3e10},
                                               {"Tax Provision", 6e9},
                                               {"Net Income", 2.4e10}}),
                                         IncomeLines());
        BALANCED(f, 2000);
        QCOMPARE(f.find(FlowLine::OtherOperating), -1);
        QCOMPARE(f.find(FlowLine::NonOperating), -1);
    }

    void a_line_counted_twice_is_not_paid_twice() {
        // The depreciation is inside the other two lines: 400 − 200 leaves nothing for it.
        const IncomeFlow f = income_flow(read({{"Total Revenue", 1000},
                                               {"Cost Of Revenue", 600},
                                               {"Research And Development", 80},
                                               {"Selling General And Administration", 120},
                                               {"Depreciation And Amortization In Income Statement", 40},
                                               {"Operating Income", 200},
                                               {"Pretax Income", 200},
                                               {"Tax Provision", 50},
                                               {"Net Income", 150}}),
                                         IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::Depreciation), -1);
        QCOMPARE(f.find(FlowLine::OtherOperating), -1);
    }

    void a_company_without_a_gross_profit() {
        const auto railway = [](double worked_out) {
            return read({{"Total Revenue", 1000},
                         {"Reconciled Cost Of Revenue", worked_out},
                         {"Selling General And Administration", 300},
                         {"Depreciation And Amortization In Income Statement", 100},
                         {"Operating Income", 250},
                         {"Pretax Income", 240},
                         {"Tax Provision", 60},
                         {"Net Income", 180}});
        };
        // The cost of revenue the source works out is a line, not a level of the company's own.
        const IncomeFlow f = income_flow(railway(340), IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::GrossProfit), -1);
        NEAR(amount(f, FlowLine::OperatingCosts), 750, 1e-9);
        NEAR(link(f, FlowLine::OperatingCosts, FlowLine::CostOfRevenue), 340, 1e-9);
        NEAR(amount(f, FlowLine::OtherOperating), 10, 1e-9);
        // When it holds all costs, the other lines are inside it: it is not counted on top of them.
        const IncomeFlow g = income_flow(railway(750), IncomeLines());
        BALANCED(g, 1e-9);
        QCOMPARE(g.find(FlowLine::CostOfRevenue), -1);
        NEAR(amount(g, FlowLine::OtherOperating), 350, 1e-9);
        QVERIFY(!g.nodes.at(g.find(FlowLine::OtherOperating)).inflow);
        // Without any such figure.
        const IncomeFlow h = income_flow(railway(std::nan("")), IncomeLines());
        BALANCED(h, 1e-9);
        NEAR(amount(h, FlowLine::OtherOperating), 350, 1e-9);
        // A cost of revenue that is filed gives the gross profit that is not.
        const IncomeLines filed = read({{"Total Revenue", 1000}, {"Cost Of Revenue", 600}, {"Net Income", 50}});
        NEAR(filed.gross_profit, 400, 1e-12);
    }

    void a_filing_with_two_lines() {
        const IncomeFlow f = income_flow(read({{"Total Revenue", 60}, {"Net Income", 8}}),
                                         read({{"Total Revenue", 50}, {"Net Income", 5}}));
        BALANCED(f, 1e-12);
        QCOMPARE(f.nodes.size(), 3);
        NEAR(amount(f, FlowLine::AllCosts), 52, 1e-12);
        NEAR(f.nodes.at(f.find(FlowLine::AllCosts)).prior, 45, 1e-12);
        const IncomeFlow g =
            income_flow(read({{"Total Revenue", 100}, {"Cost Of Revenue", 40}, {"Net Income", -10}}), IncomeLines());
        BALANCED(g, 1e-12);
        NEAR(amount(g, FlowLine::AllCosts), 70, 1e-12);
        NEAR(amount(g, FlowLine::NetLoss), 10, 1e-12);
    }

    void no_tax_line() {
        const IncomeFlow f = income_flow(
            read({{"Total Revenue", 100}, {"Operating Income", 30}, {"Pretax Income", 28}, {"Net Income", 20}}),
            IncomeLines());
        BALANCED(f, 1e-12);
        NEAR(amount(f, FlowLine::TaxAndOther), 8, 1e-12);
        QCOMPARE(f.find(FlowLine::Tax), -1);
    }

    void a_bank() {
        // JPMorgan, 2023, in millions. 68 837 of other revenue; 21 291 of costs without a line.
        const IncomeLines jpm = read({{"Total Revenue", 158104},
                                      {"Interest Income", 170588},
                                      {"Interest Expense", 81321},
                                      {"Net Interest Income", 89267},
                                      {"Credit Losses Provision", 9320},
                                      {"Salaries And Wages", 46465},
                                      {"Occupancy And Equipment", 4590},
                                      {"Professional Expense And Contract Services Expense", 10235},
                                      {"Selling And Marketing Expense", 4591},
                                      {"Non Interest Expense", 87172},
                                      {"Pretax Income", 61612},
                                      {"Tax Provision", 12060},
                                      {"Net Income Common Stockholders", 47760}},
                                     IncomeLayout::Bank);
        const IncomeFlow f = income_flow(jpm, IncomeLines());
        BALANCED(f, 1e-6);
        QCOMPARE(f.nodes.at(0).line, FlowLine::InterestReceived);
        NEAR(amount(f, FlowLine::InterestPaid), 81321, 1e-6);
        NEAR(amount(f, FlowLine::OtherRevenue), 68837, 1e-6);
        QVERIFY(f.nodes.at(f.find(FlowLine::OtherRevenue)).inflow);
        NEAR(amount(f, FlowLine::Revenue), 158104, 1e-6);
        NEAR(amount(f, FlowLine::OperatingCosts), 87172, 1e-6);
        NEAR(amount(f, FlowLine::OtherBankCosts), 21291, 1e-6);
        NEAR(amount(f, FlowLine::CreditLosses), 9320, 1e-6);
        NEAR(amount(f, FlowLine::AfterTax), 1792, 1e-6);
        QCOMPARE(column(f, FlowLine::NetIncome), 4);
    }

    void provisions_with_either_sign_in_the_source() {
        const auto bank = [](double provision, double revenue, double costs, double pretax) {
            return read({{"Total Revenue", revenue},
                         {"Net Interest Income", revenue / 2},
                         {"Credit Losses Provision", provision},
                         {"Non Interest Expense", costs},
                         {"Pretax Income", pretax},
                         {"Tax Provision", pretax / 5},
                         {"Net Income", pretax * 4 / 5}},
                        IncomeLayout::Bank);
        };
        // JPMorgan 2023: 158 104 less 87 172 of costs and 61 612 of profit leaves a charge of 9 320.
        NEAR(bank(9320, 158104, 87172, 61612).credit_losses, 9320, 1e-9);
        NEAR(bank(-9320, 158104, 87172, 61612).credit_losses, 9320, 1e-9);
        // Bank of America 2021: 89 113 less 59 731 is less than the 33 976 of profit: 4 594 were released.
        for (const double provision : {4594.0, -4594.0}) {
            const IncomeLines l = bank(provision, 89113, 59731, 33976);
            NEAR(l.credit_losses, -4594, 1e-9);
            const IncomeFlow f = income_flow(l, IncomeLines());
            BALANCED(f, 1e-6);
            QVERIFY(f.nodes.at(f.find(FlowLine::CreditLosses)).inflow);
        }
        // Without the running costs the sign cannot be told: no line of its own.
        const IncomeLines unknown = bank(9320, 158104, std::nan(""), 61612);
        QVERIFY(std::isnan(unknown.credit_losses));
        QCOMPARE(income_flow(unknown, IncomeLines()).find(FlowLine::CreditLosses), -1);
        // The parts of the running costs do as well.
        const IncomeLines parts = read({{"Total Revenue", 100},
                                        {"Credit Losses Provision", -5},
                                        {"Selling General And Administration", 40},
                                        {"Occupancy And Equipment", 6},
                                        {"Other Non Interest Expense", 9},
                                        {"Pretax Income", 40}},
                                       IncomeLayout::Bank);
        NEAR(parts.credit_losses, 5, 1e-12);
    }

    void a_bank_as_the_source_has_it() {
        // JPMorgan, 2025 and 2024, in billions, as yfinance gives them: no total revenue, no total of the
        // running costs and no provision.
        const KV y2025{{"Operating Revenue", 181.85},
                       {"Interest Income", 193.34},
                       {"Interest Expense", 97.90},
                       {"Net Interest Income", 95.44},
                       {"Selling General And Administration", 60.02},
                       {"General And Administrative Expense", 54.49},
                       {"Salaries And Wages", 54.49},
                       {"Selling And Marketing Expense", 5.53},
                       {"Occupancy And Equipment", 16.49},
                       {"Professional Expense And Contract Services Expense", 12.36},
                       {"Other Non Interest Expense", 7.18},
                       {"Special Income Charges", 1.03},
                       {"Other Special Charges", -0.40},
                       {"Restructuring And Mergern Acquisition", -0.63},
                       {"Gain On Sale Of Security", -0.03},
                       {"Pretax Income", 72.60},
                       {"Tax Provision", 15.55},
                       {"Net Income", 57.05},
                       {"Preferred Stock Dividends", 1.10},
                       {"Net Income Common Stockholders", 55.68}};
        const KV y2024{{"Operating Revenue", 169.44},
                       {"Interest Income", 193.93},
                       {"Interest Expense", 101.35},
                       {"Net Interest Income", 92.58},
                       {"Selling General And Administration", 56.33},
                       {"General And Administrative Expense", 51.36},
                       {"Salaries And Wages", 51.36},
                       {"Selling And Marketing Expense", 4.97},
                       {"Occupancy And Equipment", 14.86},
                       {"Professional Expense And Contract Services Expense", 11.06},
                       {"Other Non Interest Expense", 7.31},
                       {"Special Income Charges", 5.85},
                       {"Other Special Charges", -6.52},
                       {"Restructuring And Mergern Acquisition", 0.67},
                       {"Gain On Sale Of Security", -1.04},
                       {"Pretax Income", 75.08},
                       {"Tax Provision", 16.61},
                       {"Net Income", 58.47},
                       {"Preferred Stock Dividends", 1.26},
                       {"Net Income Common Stockholders", 56.87}};
        const IncomeLines now = read(y2025, IncomeLayout::Bank);
        const IncomeLines old = read(y2024, IncomeLayout::Bank);
        const IncomeFlow f = income_flow(now, old);
        BALANCED(f, 1e-9);
        QCOMPARE(f.nodes.at(0).line, FlowLine::InterestReceived);
        NEAR(amount(f, FlowLine::InterestPaid), 97.90, 1e-9);
        NEAR(amount(f, FlowLine::Revenue), 181.85, 1e-9);
        NEAR(amount(f, FlowLine::OtherRevenue), 86.41, 1e-9);
        NEAR(amount(f, FlowLine::Staff), 54.49, 1e-9);
        NEAR(amount(f, FlowLine::OtherBankCosts), 7.18, 1e-9);
        NEAR(amount(f, FlowLine::OperatingCosts), 96.05, 1e-9); // the sum of the lines given
        // What is missing up to the profit is not called a provision of that size.
        QCOMPARE(f.find(FlowLine::CreditLosses), -1);
        NEAR(link(f, FlowLine::Revenue, FlowLine::CreditAndOther), 13.20, 1e-9);
        NEAR(f.nodes.at(f.find(FlowLine::CreditAndOther)).prior, 4.80, 1e-9);
        QCOMPARE(f.find(FlowLine::Admin), -1); // salaries and marketing are all of it
        QCOMPARE(f.find(FlowLine::SellingAdmin), -1);
        NEAR(amount(f, FlowLine::NetIncome), 55.68, 1e-9);
        // In 2024 a gain of 5.85 (shares of Visa) stood against what was provided.
        const IncomeFlow g = income_flow(old, IncomeLines());
        BALANCED(g, 1e-9);
        QVERIFY(g.nodes.at(g.find(FlowLine::OneOff)).inflow);
        NEAR(amount(g, FlowLine::OneOff), 5.85, 1e-9);
        NEAR(amount(g, FlowLine::CreditAndOther), 10.65, 1e-9);
    }

    void a_bank_with_a_total_and_few_lines() {
        // HSBC, 2025, in millions: the administration and a total, no other running cost, no provision.
        const IncomeLines now = read({{"Operating Revenue", 71020},
                                      {"Interest Income", 97872},
                                      {"Interest Expense", 63078},
                                      {"Net Interest Income", 34794},
                                      {"Selling General And Administration", 11959},
                                      {"Operating Expense", 33059},
                                      {"Special Income Charges", -7115},
                                      {"Pretax Income", 29907},
                                      {"Tax Provision", 6776},
                                      {"Net Income", 22285},
                                      {"Net Income Common Stockholders", 21102}},
                                     IncomeLayout::Bank);
        // 2024 as if it had come without the total.
        const IncomeLines old = read({{"Operating Revenue", 67396},
                                      {"Interest Income", 108631},
                                      {"Interest Expense", 75898},
                                      {"Net Interest Income", 32733},
                                      {"Selling General And Administration", 10498},
                                      {"Special Income Charges", -1653},
                                      {"Pretax Income", 32309},
                                      {"Tax Provision", 7310},
                                      {"Net Income", 23979},
                                      {"Net Income Common Stockholders", 22917}},
                                     IncomeLayout::Bank);
        NEAR(now.other_costs, 21100, 1e-9); // 33 059 less 11 959
        QVERIFY(std::isnan(old.other_costs));
        const IncomeFlow f = income_flow(now, old);
        BALANCED(f, 1e-6);
        NEAR(amount(f, FlowLine::OperatingCosts), 33059, 1e-6);
        NEAR(amount(f, FlowLine::SellingAdmin), 11959, 1e-6);
        NEAR(amount(f, FlowLine::OtherBankCosts), 21100, 1e-6);
        NEAR(amount(f, FlowLine::OneOff), 7115, 1e-6);
        // 71 020 less 33 059, 7 115 and 29 907. It was 22 039, most of it running costs.
        NEAR(amount(f, FlowLine::CreditAndOther), 939, 1e-6);
        QVERIFY(std::isnan(f.nodes.at(f.find(FlowLine::OtherBankCosts)).prior));
    }

    void a_total_of_running_costs_is_counted_once() {
        const auto bank = [](double admin, double total, double one_off, double provision) {
            return read({{"Total Revenue", 100},
                         {"Selling General And Administration", admin},
                         {"Operating Expense", total},
                         {"Special Income Charges", -one_off},
                         {"Credit Losses Provision", provision},
                         {"Pretax Income", 50},
                         {"Tax Provision", 10},
                         {"Net Income", 40}},
                        IncomeLayout::Bank);
        };
        const double none = std::nan("");
        // 50 lie between revenue and profit. A total of 50 has the one-off cost of 10 in it.
        const IncomeLines within = bank(20, 50, 10, none);
        NEAR(within.other_costs, 20, 1e-12);
        const IncomeFlow f = income_flow(within, IncomeLines());
        BALANCED(f, 1e-12);
        NEAR(amount(f, FlowLine::OperatingCosts), 40, 1e-12);
        NEAR(amount(f, FlowLine::OneOff), 10, 1e-12);
        QCOMPARE(f.find(FlowLine::CreditAndOther), -1);
        // One of 40 stands beside it: the same picture.
        NEAR(bank(20, 40, 10, none).other_costs, 20, 1e-12);

        // The provision likewise, and its direction still shows: 5 charged, 5 charged, 5 released.
        NEAR(bank(20, 50, none, 5).other_costs, 25, 1e-12);
        NEAR(bank(20, 50, none, 5).credit_losses, 5, 1e-12);
        NEAR(bank(20, 45, none, 5).credit_losses, 5, 1e-12);
        NEAR(bank(20, 55, none, 5).credit_losses, -5, 1e-12);

        // Less than its line, or more than the profit leaves room for: no total of the running costs.
        QVERIFY(std::isnan(bank(20, 15, none, none).other_costs));
        QVERIFY(std::isnan(bank(20, 90, none, none).other_costs));

        // Without any line the total is all of the running costs, and no change of a remainder.
        const IncomeFlow g = income_flow(bank(none, 45, none, none), bank(20, 40, none, none));
        BALANCED(g, 1e-12);
        NEAR(amount(g, FlowLine::OperatingCosts), 45, 1e-12);
        NEAR(amount(g, FlowLine::CreditAndOther), 5, 1e-12);
        QCOMPARE(g.find(FlowLine::OtherBankCosts), -1);
        QVERIFY(std::isnan(g.nodes.at(g.find(FlowLine::OperatingCosts)).prior));

        // Lines that add up to less, a line "other" among them: 20 + 5 + 5 of 40.
        const IncomeLines more = read({{"Total Revenue", 100},
                                       {"Selling General And Administration", 20},
                                       {"Occupancy And Equipment", 5},
                                       {"Other Non Interest Expense", 5},
                                       {"Operating Expense", 40},
                                       {"Pretax Income", 50},
                                       {"Net Income", 40}},
                                      IncomeLayout::Bank);
        NEAR(more.other_costs, 15, 1e-12);
        const IncomeFlow h = income_flow(more, IncomeLines());
        BALANCED(h, 1e-12);
        NEAR(amount(h, FlowLine::OperatingCosts), 40, 1e-12);
        NEAR(amount(h, FlowLine::CreditAndOther), 10, 1e-12);
    }

    void what_a_banks_overheads_hold() {
        const auto bank = [](KV kv) { return read(kv, IncomeLayout::Bank); };
        // 60 of overheads with 40 of salaries and 5 of marketing in them: 15 are something else.
        const IncomeLines all = bank({{"Total Revenue", 200},
                                      {"Selling General And Administration", 60},
                                      {"General And Administrative Expense", 55},
                                      {"Selling And Marketing Expense", 5},
                                      {"Salaries And Wages", 40},
                                      {"Pretax Income", 90},
                                      {"Net Income", 70}});
        NEAR(all.admin, 15, 1e-12);
        QVERIFY(std::isnan(all.selling_admin));
        NEAR(amount(income_flow(all, IncomeLines()), FlowLine::OperatingCosts), 60, 1e-12);
        // No salaries: the sum is one line, and its part is not counted again.
        const IncomeLines sum = bank({{"Total Revenue", 200},
                                      {"Selling General And Administration", 60},
                                      {"General And Administrative Expense", 55},
                                      {"Pretax Income", 90},
                                      {"Net Income", 70}});
        const IncomeFlow f = income_flow(sum, IncomeLines());
        BALANCED(f, 1e-12);
        NEAR(amount(f, FlowLine::SellingAdmin), 60, 1e-12);
        QCOMPARE(f.find(FlowLine::Admin), -1);
        NEAR(amount(f, FlowLine::CreditAndOther), 50, 1e-12);
    }

    void a_bank_with_few_lines() {
        const IncomeLines bank = read({{"Total Revenue", 100},
                                       {"Net Interest Income", 60},
                                       {"Pretax Income", 40},
                                       {"Tax Provision", 8},
                                       {"Net Income", 32}},
                                      IncomeLayout::Bank);
        const IncomeFlow f = income_flow(bank, IncomeLines());
        BALANCED(f, 1e-12);
        QCOMPARE(f.nodes.at(f.find(FlowLine::NetInterest)).column, 0);
        NEAR(amount(f, FlowLine::OtherRevenue), 40, 1e-12);
        NEAR(amount(f, FlowLine::AllCosts), 60, 1e-12); // nothing says that these are credit losses
        // Interest paid above the interest received: other income has to cover it.
        const IncomeFlow g = income_flow(read({{"Total Revenue", 25},
                                               {"Interest Income", 10},
                                               {"Interest Expense", 15},
                                               {"Net Interest Income", -5},
                                               {"Pretax Income", 5},
                                               {"Tax Provision", 1},
                                               {"Net Income", 4}},
                                              IncomeLayout::Bank),
                                         IncomeLines());
        BALANCED(g, 1e-12);
        NEAR(link(g, FlowLine::OtherRevenue, FlowLine::InterestPaid), 5, 1e-12);
        NEAR(link(g, FlowLine::OtherRevenue, FlowLine::Revenue), 25, 1e-12);
    }

    void an_insurer() {
        // Progressive, 2023, in millions; 0.4 of the filing is rounding.
        const IncomeLines pgr = read({{"Total Revenue", 62108.5},
                                      {"Total Premiums Earned", 58665},
                                      {"Net Investment Income", 1892},
                                      {"Net Policyholder Benefits And Claims", 45654.7},
                                      {"Loss Adjustment Expense", 45654.7},
                                      {"Interest Expense", 268.4},
                                      {"Pretax Income", 4903},
                                      {"Tax Provision", 1001},
                                      {"Net Income", 3902.4}},
                                     IncomeLayout::Insurer);
        const IncomeFlow f = income_flow(pgr, IncomeLines());
        BALANCED(f, 7);
        QCOMPARE(f.nodes.at(0).line, FlowLine::Premiums);
        NEAR(amount(f, FlowLine::InvestmentIncome), 1892, 1e-6);
        NEAR(amount(f, FlowLine::OtherRevenue), 1551.5, 1e-6);
        NEAR(amount(f, FlowLine::Claims), 45654.7, 1e-6);
        QCOMPARE(f.find(FlowLine::ClaimsHandling), -1); // the same amount again
        NEAR(amount(f, FlowLine::OtherInsurerCosts), 11550.8, 1e-6);
    }

    void insurers_as_the_source_has_them() {
        // Progressive, 2025 and 2024, in billions, as yfinance gives them: no total revenue, no premiums,
        // and the claims a second time as the cost of handling them.
        const IncomeLines pgr = read({{"Operating Revenue", 87.64},
                                      {"Total Expenses", 73.41},
                                      {"Net Policyholder Benefits And Claims", 55.18},
                                      {"Loss Adjustment Expense", 55.18},
                                      {"Interest Expense", 0.28},
                                      {"Other Income Expense", 0.50},
                                      {"Pretax Income", 14.22},
                                      {"Tax Provision", 2.92},
                                      {"Net Income", 11.31},
                                      {"Net Income Common Stockholders", 11.31}},
                                     IncomeLayout::Insurer);
        const IncomeLines pgr_before = read({{"Operating Revenue", 75.34},
                                             {"Total Expenses", 64.63},
                                             {"Net Policyholder Benefits And Claims", 49.06},
                                             {"Loss Adjustment Expense", 49.06},
                                             {"Interest Expense", 0.28},
                                             {"Pretax Income", 10.71},
                                             {"Tax Provision", 2.23},
                                             {"Net Income", 8.48},
                                             {"Net Income Common Stockholders", 8.46}},
                                            IncomeLayout::Insurer);
        const IncomeFlow f = income_flow(pgr, pgr_before);
        BALANCED(f, 0.02);
        QCOMPARE(f.nodes.at(0).line, FlowLine::Revenue);
        NEAR(amount(f, FlowLine::Revenue), 87.64, 1e-9);
        NEAR(amount(f, FlowLine::Claims), 55.18, 1e-9);
        QCOMPARE(f.find(FlowLine::ClaimsHandling), -1);
        NEAR(amount(f, FlowLine::OtherInsurerCosts), 18.24, 1e-9); // the rest of the total expenses
        NEAR(f.nodes.at(f.find(FlowLine::OtherInsurerCosts)).prior, 15.57, 1e-9);

        // Allstate, 2025 and 2024: with a line below zero among the costs.
        const IncomeLines all = read({{"Operating Revenue", 67.07},
                                      {"Total Expenses", 53.91},
                                      {"Net Policyholder Benefits And Claims", 38.11},
                                      {"Loss Adjustment Expense", 38.11},
                                      {"Other Operating Expenses", 8.98},
                                      {"Depreciation And Amortization In Income Statement", 0.23},
                                      {"Selling General And Administration", -0.04},
                                      {"Interest Expense", 0.40},
                                      {"Other Income Expense", 2.96},
                                      {"Special Income Charges", 1.54},
                                      {"Pretax Income", 13.16},
                                      {"Tax Provision", 2.89},
                                      {"Net Income", 10.28},
                                      {"Minority Interests", 0.02},
                                      {"Preferred Stock Dividends", 0.12},
                                      {"Net Income Common Stockholders", 10.16}},
                                     IncomeLayout::Insurer);
        const IncomeLines all_before = read({{"Operating Revenue", 63.52},
                                             {"Net Policyholder Benefits And Claims", 40.98},
                                             {"Loss Adjustment Expense", 40.98},
                                             {"Other Operating Expenses", 8.63},
                                             {"Selling General And Administration", -0.04},
                                             {"Pretax Income", 5.76},
                                             {"Tax Provision", 1.16},
                                             {"Net Income Common Stockholders", 4.55}},
                                            IncomeLayout::Insurer);
        const IncomeFlow g = income_flow(all, all_before);
        BALANCED(g, 0.02);
        NEAR(amount(g, FlowLine::Claims), 38.11, 1e-9);
        NEAR(amount(g, FlowLine::OtherOperating), 8.98, 1e-9);
        NEAR(amount(g, FlowLine::OtherInsurerCosts), 6.82, 1e-9);
        NEAR(g.nodes.at(g.find(FlowLine::OtherInsurerCosts)).prior, 8.15, 1e-9);
        QCOMPARE(g.find(FlowLine::SellingAdmin), -1);
        for (const FlowNode& n : g.nodes)
            QVERIFY(!n.inflow); // neither the line below zero nor a gain that is in the revenue already
        NEAR(amount(g, FlowLine::NetIncome), 10.16, 1e-9);
    }

    void the_claims_are_not_counted_under_two_names() {
        // Enough costs are left that the second figure would fit.
        const IncomeFlow f = income_flow(read({{"Total Revenue", 100},
                                               {"Net Policyholder Benefits And Claims", 30},
                                               {"Loss Adjustment Expense", 30},
                                               {"Pretax Income", 20},
                                               {"Net Income", 16}},
                                              IncomeLayout::Insurer),
                                         IncomeLines());
        BALANCED(f, 1e-12);
        QCOMPARE(f.find(FlowLine::ClaimsHandling), -1);
        NEAR(amount(f, FlowLine::OtherInsurerCosts), 50, 1e-12);
        // A figure of its own is one.
        const IncomeLines both = read({{"Total Revenue", 100},
                                       {"Net Policyholder Benefits And Claims", 30},
                                       {"Loss Adjustment Expense", 8},
                                       {"Pretax Income", 20},
                                       {"Net Income", 16}},
                                      IncomeLayout::Insurer);
        NEAR(amount(income_flow(both, IncomeLines()), FlowLine::ClaimsHandling), 8, 1e-12);
    }

    void a_cost_below_zero_is_not_an_income() {
        // 600 + 150 − 20 of costs: the correction makes the unnamed costs smaller.
        const IncomeFlow f = income_flow(read({{"Total Revenue", 1000},
                                               {"Cost Of Revenue", 600},
                                               {"Research And Development", -20},
                                               {"Selling General And Administration", 150},
                                               {"Operating Income", 230},
                                               {"Pretax Income", 230},
                                               {"Tax Provision", 30},
                                               {"Net Income", 200}}),
                                         IncomeLines());
        BALANCED(f, 1e-9);
        QCOMPARE(f.find(FlowLine::Research), -1);
        NEAR(amount(f, FlowLine::GrossProfit), 400, 1e-9);
        NEAR(amount(f, FlowLine::OperatingIncome), 230, 1e-9);
    }

    void nothing_to_split() {
        QVERIFY(income_flow(IncomeLines(), IncomeLines()).status == IncomeFlow::Status::NoRevenue);
        QVERIFY(income_flow(read({{"Total Revenue", 0}, {"Net Income", -5}}), IncomeLines()).status ==
                IncomeFlow::Status::NoRevenue);
        QVERIFY(income_flow(read({{"Total Revenue", -3}, {"Net Income", -5}}), IncomeLines()).status ==
                IncomeFlow::Status::NoRevenue);
        const IncomeFlow f = income_flow(read({{"Total Revenue", 10}}), IncomeLines());
        QVERIFY(f.status == IncomeFlow::Status::NoNetIncome);
        QVERIFY(f.nodes.isEmpty() && f.links.isEmpty());
        QVERIFY(income_facts(read({{"Total Revenue", 10}}), IncomeLines(), f).isEmpty());
    }

    void any_statement_balances() {
        // Whatever is missing or negative: the picture has to add up.
        std::mt19937 rng(20251228);
        std::uniform_real_distribution<double> u(0, 1);
        const auto maybe = [&](double chance, double value) { return u(rng) < chance ? value : kNoAmount; };
        for (int i = 0; i < 6000; ++i) {
            IncomeLines l;
            l.layout = static_cast<IncomeLayout>(i % 3);
            const double scale = std::pow(10.0, 12 * u(rng));
            const auto any = [&](double from, double to) { return scale * (from + (to - from) * u(rng)); };
            l.revenue = any(0.5, 1.5);
            l.net_income = any(-2, 1);
            l.pretax = maybe(0.8, any(-2, 1));
            l.tax = maybe(0.8, any(-0.3, 0.4));
            l.preferred = maybe(0.3, any(0, 0.1));
            l.cost_of_revenue = maybe(0.7, any(0, 1.5));
            l.gross_profit = maybe(0.7, any(-0.5, 1.2));
            l.research = maybe(0.5, any(0, 0.8));
            l.selling_admin = maybe(0.6, any(0, 0.8));
            l.selling = maybe(0.4, any(0, 0.4));
            l.admin = maybe(0.4, any(0, 0.4));
            l.depreciation = maybe(0.3, any(0, 0.3));
            l.operating_income = maybe(0.7, any(-1.5, 1));
            l.interest_expense = maybe(0.6, any(0, 0.4));
            l.interest_income = maybe(0.5, any(0, 0.3));
            l.one_off = maybe(0.3, any(-0.3, 0.3));
            l.interest_received = maybe(0.7, any(0, 1.5));
            l.net_interest = maybe(0.8, any(-0.2, 1));
            l.interest_paid = maybe(0.6, l.interest_received - l.net_interest);
            l.credit_losses = maybe(0.6, any(-0.1, 0.4));
            l.staff = maybe(0.6, any(0, 0.5));
            l.premises = maybe(0.5, any(0, 0.2));
            l.other_costs = maybe(0.5, any(0, 0.3));
            l.premiums = maybe(0.8, any(0, 1.6));
            l.investment_income = maybe(0.6, any(-0.1, 0.4));
            l.claims = maybe(0.8, any(0, 1.2));
            l.claims_handling = maybe(0.4, any(0, 1.2));
            const IncomeFlow f = income_flow(l, IncomeLines());
            const QString what = trouble(f, 6e-4 * l.revenue); // a few differences taken as rounding
            QVERIFY2(what.isEmpty(), qPrintable(QStringLiteral("case %1: %2").arg(i).arg(what)));
            const double in = l.net_income < 0 ? amount(f, FlowLine::NetLoss) : 0;
            QVERIFY(std::abs(in - std::max(0.0, -l.net_income)) <= 6e-4 * l.revenue);
        }
    }

    void earnings_per_share_in_three_parts() {
        // Apple, fiscal 2025 against 2024. Worked out in Python: growth × ln(ratio) ÷ ln(total ratio).
        const EpsDrivers d = eps_drivers(read(kApple2025), read(kApple2024));
        QVERIFY(d.status == EpsDrivers::Status::Ok);
        NEAR(d.eps, 7.464996, 1e-6);
        NEAR(d.prior_eps, 6.083555, 1e-6);
        NEAR(d.growth, 0.2270777969, 1e-9);
        NEAR(d.from_revenue, 0.0691048018, 1e-9);
        NEAR(d.from_margin, 0.1285337637, 1e-9);
        NEAR(d.from_shares, 0.0294392314, 1e-9);
        NEAR(d.from_revenue + d.from_margin + d.from_shares, d.growth, 1e-12);
    }

    void earnings_per_share_without_an_answer() {
        const IncomeLines year = read({{"Total Revenue", 100}, {"Net Income", 10}, {"Diluted Average Shares", 5}});
        IncomeLines loss = year;
        loss.net_income = -10;
        QVERIFY(eps_drivers(loss, year).status == EpsDrivers::Status::Loss);
        QVERIFY(eps_drivers(year, loss).status == EpsDrivers::Status::LossBefore);
        IncomeLines split = year;
        split.diluted_shares = 49; // ten for one, less a few bought back
        QVERIFY(eps_drivers(split, year).status == EpsDrivers::Status::ShareBreak);
        QVERIFY(eps_drivers(year, IncomeLines()).status == EpsDrivers::Status::NotReported);
        IncomeLines no_shares = year;
        no_shares.diluted_shares = 0;
        QVERIFY(eps_drivers(no_shares, year).status == EpsDrivers::Status::NotReported);
        const EpsDrivers same = eps_drivers(year, year);
        QVERIFY(same.status == EpsDrivers::Status::Ok);
        NEAR(same.growth, 0, 1e-15);
        NEAR(same.from_margin, 0, 1e-15);
    }

    void what_is_worth_saying() {
        const IncomeLines now = read(kApple2025);
        const IncomeLines old = read(kApple2024);
        const QVector<IncomeFact> facts = income_facts(now, old, income_flow(now, old));
        QCOMPARE(facts.size(), 4);
        QCOMPARE(facts.at(0).kind, Kind::Kept);
        NEAR(facts.at(0).a, 0.26915064, 1e-7);
        NEAR(facts.at(0).b, 0.23971256, 1e-7);
        // The tax rate fell from 24.1 % to 15.6 %: most of the growth of net income is that.
        QCOMPARE(facts.at(1).kind, Kind::TaxRate);
        NEAR(facts.at(1).a, 0.1561000, 1e-6);
        NEAR(facts.at(1).b, 0.2409119, 1e-6);
        NEAR(facts.at(1).c, 0.07485929, 1e-7);
        NEAR(facts.at(1).d, 0.1949518, 1e-6);
        QCOMPARE(facts.at(2).kind, Kind::CostShift);
        QCOMPARE(facts.at(2).line, FlowLine::CostOfRevenue);
        NEAR(facts.at(2).b, -0.00698814, 1e-7);
        QCOMPARE(facts.at(3).kind, Kind::ExtraRevenue);
        NEAR(facts.at(3).a, 0.3913874, 1e-6);
        NEAR(facts.at(3).b, 0.3151022, 1e-6);
    }

    void profit_against_revenue_is_said_once() {
        const auto company = [](double revenue, double operating) {
            IncomeLines l;
            l.revenue = revenue;
            l.operating_income = operating;
            l.pretax = operating;
            l.tax = 0;
            l.net_income = operating;
            return l;
        };
        const auto kind = [](const IncomeLines& now, const IncomeLines& old) {
            int said = 0;
            Kind k = Kind::Kept;
            for (const IncomeFact& f : income_facts(now, old, income_flow(now, old))) {
                if (f.kind == Kind::ExtraRevenue || f.kind == Kind::CostsFell || f.kind == Kind::CostsOutran ||
                    f.kind == Kind::FellFaster) {
                    ++said;
                    k = f.kind;
                }
            }
            return said == 1 ? static_cast<int>(k) : -said;
        };
        QCOMPARE(kind(company(110, 12), company(100, 10)), static_cast<int>(Kind::ExtraRevenue));
        QCOMPARE(kind(company(110, 25), company(100, 10)), static_cast<int>(Kind::CostsFell));
        QCOMPARE(kind(company(110, 8), company(100, 10)), static_cast<int>(Kind::CostsOutran));
        QCOMPARE(kind(company(90, 5), company(100, 10)), static_cast<int>(Kind::FellFaster));
        QCOMPARE(kind(company(90, 9.5), company(100, 10)), 0);  // fell less than revenue
        QCOMPARE(kind(company(101, 12), company(100, 10)), 0);  // revenue hardly moved
        QCOMPARE(kind(company(110, 12), company(100, -10)), 0); // no rate out of a loss
    }
};

QTEST_GUILESS_MAIN(TstIncomeFlow)
#include "tst_income_flow.moc"
