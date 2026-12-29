// src/services/equity/ValuationWorkbook.cpp
#include "services/equity/ValuationWorkbook.h"

#include "services/report_builder/SheetNames.h"

#include <QCoreApplication>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>

namespace fincept::services::equity::valuation {

namespace {

constexpr int kValBookYears = 30; ///< rows of the projection: the most years the models take
constexpr int kValBookGrid = 5;   ///< the grid is 5 × 5
constexpr double kValBookMillion = 1e6;

QString val_book_tr(const char* text) {
    return QCoreApplication::translate("ValuationWorkbook", text);
}

/// "$B$7"
QString val_book_ref(int column, int row) {
    return QStringLiteral("$%1$%2").arg(QChar(u'A' + column - 1)).arg(row);
}
QString val_book_range(int column, int first, int last) {
    return val_book_ref(column, first) + QLatin1Char(':') + val_book_ref(column, last);
}

/// Condition: a whole number of years that the projection has a row for.
QString val_book_years_ok(const QString& years) {
    return QStringLiteral("AND(%1>=1,%1<=%2,%1=INT(%1))").arg(years).arg(kValBookYears);
}

/// Appends cells; every formula comes with its result, so a viewer that does not calculate shows
/// the same figures (the test calculates them all).
class ValBookSheet {
  public:
    explicit ValBookSheet(const QString& name) { sheet_.name = name; }

    void text(int row, int column, const QString& t, CellStyle style = CellStyle::Text, bool strong = false) {
        WorkbookCell c = cell(row, column, style);
        c.text = t;
        c.strong = strong;
        sheet_.cells.append(c);
    }
    void number(int row, int column, double v, CellStyle style, bool input = false) {
        if (!std::isfinite(v))
            return text(row, column, val_book_tr("not known"), CellStyle::Note);
        WorkbookCell c = cell(row, column, style);
        c.number = v;
        c.input = input;
        sheet_.cells.append(c);
    }
    double formula(int row, int column, const QString& f, double result, CellStyle style, bool strong = false) {
        WorkbookCell c = cell(row, column, style);
        c.formula = f;
        c.number = result;
        c.strong = strong;
        sheet_.cells.append(c);
        return result;
    }
    /// The next line of the assumptions: label, value and a remark. Returns the value's address.
    QString input(const QString& label, double v, CellStyle style, const QString& remark = {}) {
        text(next, 1, label);
        number(next, 2, v, style, /*input=*/true);
        if (!remark.isEmpty())
            text(next, 3, remark, CellStyle::Note);
        return val_book_ref(2, next++);
    }
    /// … and one that follows from others.
    QString derived(const QString& label, const QString& f, double result, CellStyle style, const QString& remark = {},
                    bool strong = false) {
        text(next, 1, label, CellStyle::Text, strong);
        formula(next, 2, f, result, style, strong);
        if (!remark.isEmpty())
            text(next, 3, remark, CellStyle::Note);
        return val_book_ref(2, next++);
    }
    void heading(const QStringList& columns) {
        for (int i = 0; i < columns.size(); ++i)
            text(next, i + 1, columns.at(i), CellStyle::Heading);
        ++next;
    }
    WorkbookSheet take(const QVector<double>& widths) {
        sheet_.widths = widths;
        return sheet_;
    }

    int next = 1; ///< the row input() and derived() write to

  private:
    static WorkbookCell cell(int row, int column, CellStyle style) {
        WorkbookCell c;
        c.row = row;
        c.column = column;
        c.style = style;
        return c;
    }
    WorkbookSheet sheet_;
};

/// The cost of equity, or the WACC, down to the rate the model uses. Returns its address.
QString val_book_discount(ValBookSheet& s, const Assumptions& a) {
    const double built = std::round(built_discount(a) * 1e4) / 1e4;
    const bool follows = !a.discount_typed && std::isfinite(built) && std::fabs(built - a.discount) < 5e-7;
    if (!follows)
        return s.input(val_book_tr("Discount rate"), a.discount, CellStyle::Percent,
                       a.discount_typed ? val_book_tr("typed by hand") : val_book_tr("as used in the terminal"));
    const QString rf = s.input(val_book_tr("Risk-free rate"), a.risk_free, CellStyle::Percent, a.risk_free_source);
    const QString beta =
        s.input(val_book_tr("Beta"), a.beta, CellStyle::Number, val_book_tr("0.3 is the least the model uses"));
    const QString erp = s.input(val_book_tr("Equity risk premium"), a.equity_premium, CellStyle::Percent);
    const QString crp =
        s.input(val_book_tr("Country risk premium"), std::isfinite(a.country_premium) ? a.country_premium : 0.0,
                CellStyle::Percent, val_book_tr("on top of the risk-free rate"));
    const QString ke =
        s.derived(val_book_tr("Cost of equity"), QStringLiteral("=%1+MAX(%2,0.3)*%3+%4").arg(rf, beta, erp, crp),
                  cost_of_equity(a), CellStyle::Percent);
    if (a.model != Model::Fcff || !(a.market_cap > 0.0) || !(a.gross_debt > 0.0))
        return s.derived(val_book_tr("Discount rate"), QStringLiteral("=ROUND(%1,4)").arg(ke), built,
                         CellStyle::Percent, val_book_tr("the cost of equity"));
    const QString equity = s.input(val_book_tr("Market value of the equity (millions)"), a.market_cap / kValBookMillion,
                                   CellStyle::Amount);
    const QString debt = s.input(val_book_tr("Debt (millions)"), a.gross_debt / kValBookMillion, CellStyle::Amount);
    const QString kd = s.input(val_book_tr("Cost of debt before tax"), a.cost_of_debt, CellStyle::Percent);
    const QString tax = s.input(val_book_tr("Tax rate"), a.tax_rate, CellStyle::Percent);
    return s.derived(val_book_tr("Discount rate"),
                     QStringLiteral("=ROUND((%1*%2+%3*%4*(1-%5))/(%1+%3),4)").arg(equity, ke, debt, kd, tax), built,
                     CellStyle::Percent, val_book_tr("WACC: equity and debt by their weights"));
}

/// Discounted cash flows and dividends: a yearly amount that grows, then grows for ever.
void val_book_growing(ValBookSheet& s, const Assumptions& a) {
    const bool dividends = a.model == Model::Ddm, firm = a.model == Model::Fcff;
    const double unit = dividends ? 1.0 : kValBookMillion;
    const CellStyle amount = dividends ? CellStyle::PerShare : CellStyle::Amount;
    const double base = (dividends ? a.dividend_ps : a.base_fcf) / unit;
    const int n = std::clamp(a.years, 1, kValBookYears);

    const QString c_base = s.input(dividends ? val_book_tr("Dividend per share, last twelve months")
                                   : firm    ? val_book_tr("Base free cash flow to the firm (millions)")
                                             : val_book_tr("Base free cash flow to equity (millions)"),
                                   base, amount, a.statements);
    const QString c_growth = s.input(val_book_tr("Growth of the first years"), a.growth, CellStyle::Percent);
    const QString c_terminal = s.input(val_book_tr("Terminal growth"), a.terminal_growth, CellStyle::Percent);
    const QString c_years =
        s.input(val_book_tr("Years before the terminal value"), n, CellStyle::Whole, val_book_tr("1 to 30"));
    const QString c_fade = dividends ? QStringLiteral("0")
                                     : s.input(val_book_tr("Growth fades to the terminal rate"), a.fade ? 1 : 0,
                                               CellStyle::Whole, val_book_tr("1 = yes, 0 = no"));
    const QString c_rate = val_book_discount(s, a);
    QString c_shares, c_debt, c_minority;
    if (!dividends)
        c_shares = s.input(val_book_tr("Shares (millions of the quoted share)"), a.shares / kValBookMillion,
                           CellStyle::Amount);
    if (firm) {
        c_debt = s.input(val_book_tr("Net debt (millions)"), a.net_debt / kValBookMillion, CellStyle::Amount);
        c_minority = s.input(val_book_tr("Minority interest and preferred stock (millions)"),
                             a.minority / kValBookMillion, CellStyle::Amount);
    }
    const QString c_price =
        std::isfinite(a.price) ? s.input(val_book_tr("Price of the share"), a.price, CellStyle::PerShare) : QString();

    // The rows below are laid out first: the result stands above the projection it comes from.
    const int result_row = s.next + 2; // under an empty line and the heading
    const int lines = (dividends ? 1 : firm ? 4 : 2) + 4 + (c_price.isEmpty() ? 0 : 1);
    const int head = result_row + lines + 1;
    const int first = head + 1, last = head + kValBookYears;
    constexpr int kYear = 1, kGrowthCol = 2, kFlow = 3, kFactor = 4, kPresent = 5;
    // Workings of the grid, beside the projection: growth factors per terminal growth, discount
    // factors per rate.
    constexpr int kGrowthOf = 7, kFactorOf = 7 + kValBookGrid;

    // Values
    std::array<double, kValBookYears> flow{}, factor{}, present{}, rate{};
    double pv = 0.0;
    for (int t = 1; t <= kValBookYears; ++t) {
        const bool in = t <= n;
        rate[t - 1] = !in                             ? 0.0
                      : !dividends && a.fade && n > 1 ? a.growth + (a.terminal_growth - a.growth) * (t - 1) / (n - 1)
                                                      : a.growth;
        flow[t - 1] = in ? (t == 1 ? base : flow[t - 2]) * (1.0 + rate[t - 1]) : 0.0;
        factor[t - 1] = 1.0 / std::pow(1.0 + a.discount, t);
        present[t - 1] = flow[t - 1] * factor[t - 1];
        pv += present[t - 1];
    }
    const double last_flow = flow[n - 1];
    const double terminal = last_flow * (1.0 + a.terminal_growth) / (a.discount - a.terminal_growth);
    const double terminal_pv = terminal / std::pow(1.0 + a.discount, n);

    // Result
    s.next = result_row - 1;
    s.heading({val_book_tr("Result"), a.currency, QString()});
    const QString r_pv = s.derived(val_book_tr("Present value of the years"),
                                   QStringLiteral("=SUM(%1)").arg(val_book_range(kPresent, first, last)), pv, amount);
    const QString r_last =
        s.derived(dividends ? val_book_tr("Dividend of the last year") : val_book_tr("Cash flow of the last year"),
                  QStringLiteral("=IF(%4,SUMIF(%1,%2,%3),NA())")
                      .arg(val_book_range(kYear, first, last), c_years, val_book_range(kFlow, first, last),
                           val_book_years_ok(c_years)),
                  last_flow, amount);
    const QString r_terminal =
        s.derived(val_book_tr("Terminal value"),
                  QStringLiteral("=IF(%3>%2,%1*(1+%2)/(%3-%2),NA())").arg(r_last, c_terminal, c_rate), terminal, amount,
                  val_book_tr("the discount rate must be above terminal growth"));
    const QString r_terminal_pv =
        s.derived(val_book_tr("Present value of it"), QStringLiteral("=%1/(1+%2)^%3").arg(r_terminal, c_rate, c_years),
                  terminal_pv, amount);
    QString r_value;
    double value = pv + terminal_pv;
    if (dividends) {
        r_value = s.derived(val_book_tr("Value per share"), QStringLiteral("=%1+%2").arg(r_pv, r_terminal_pv), value,
                            CellStyle::PerShare, {}, true);
    } else {
        const double debt = a.net_debt / kValBookMillion, minority = a.minority / kValBookMillion;
        QString r_equity;
        if (firm) {
            const QString r_firm = s.derived(val_book_tr("Value of the firm"),
                                             QStringLiteral("=%1+%2").arg(r_pv, r_terminal_pv), value, amount);
            value -= debt + minority;
            r_equity = s.derived(val_book_tr("Less net debt, minority and preferred"),
                                 QStringLiteral("=%1-%2-%3").arg(r_firm, c_debt, c_minority), value, amount);
            value *= kValBookMillion / a.shares;
            r_value = s.derived(val_book_tr("Value per share"), QStringLiteral("=%1/%2").arg(r_equity, c_shares), value,
                                CellStyle::PerShare, {}, true);
        } else {
            r_equity = s.derived(val_book_tr("Value of the equity"), QStringLiteral("=%1+%2").arg(r_pv, r_terminal_pv),
                                 value, amount);
            value *= kValBookMillion / a.shares;
            r_value = s.derived(val_book_tr("Value per share"), QStringLiteral("=%1/%2").arg(r_equity, c_shares), value,
                                CellStyle::PerShare, {}, true);
        }
    }
    if (!c_price.isEmpty())
        s.derived(val_book_tr("Against the price"), QStringLiteral("=%1/%2-1").arg(r_value, c_price),
                  value / a.price - 1.0, CellStyle::Percent, {}, true);

    // Projection
    s.next = head;
    s.heading({val_book_tr("Year"), val_book_tr("Growth"),
               dividends ? val_book_tr("Dividend") : val_book_tr("Cash flow (millions)"),
               val_book_tr("Discount factor"), val_book_tr("Present value")});
    s.text(head, kGrowthOf, val_book_tr("Workings of the grid below"), CellStyle::Note);
    for (int t = 1; t <= kValBookYears; ++t) {
        const int row = head + t;
        const QString year = val_book_ref(kYear, row);
        s.number(row, kYear, t, CellStyle::Whole);
        s.formula(row, kGrowthCol,
                  dividends ? QStringLiteral("=IF(%1>%2,0,%3)").arg(year, c_years, c_growth)
                            : QStringLiteral("=IF(%1>%2,0,IF(AND(%3=1,%2>1),%4+(%5-%4)*(%1-1)/(%2-1),%4))")
                                  .arg(year, c_years, c_fade, c_growth, c_terminal),
                  rate[t - 1], CellStyle::Percent);
        s.formula(
            row, kFlow,
            QStringLiteral("=IF(%1>%2,0,%3*(1+%4))")
                .arg(year, c_years, t == 1 ? c_base : val_book_ref(kFlow, row - 1), val_book_ref(kGrowthCol, row)),
            flow[t - 1], amount);
        s.formula(row, kFactor, QStringLiteral("=1/(1+%1)^%2").arg(c_rate, year), factor[t - 1], CellStyle::Factor);
        s.formula(row, kPresent, QStringLiteral("=%1*%2").arg(val_book_ref(kFlow, row), val_book_ref(kFactor, row)),
                  present[t - 1], amount);
    }

    // The grid: value per share at other discount rates (rows) and terminal growths (columns)
    const int grid = last + 2;
    s.text(grid, 1, val_book_tr("Value per share at other rates"), CellStyle::Heading);
    s.text(grid, 2, val_book_tr("Terminal growth across, discount rate down"), CellStyle::Note);
    s.text(grid + 1, 1, val_book_tr("Step of the discount rate"));
    s.number(grid + 1, 2, 0.01, CellStyle::Percent, true);
    s.text(grid + 2, 1, val_book_tr("Step of terminal growth"));
    s.number(grid + 2, 2, 0.005, CellStyle::Percent, true);
    const int axis = grid + 3, half = kValBookGrid / 2;
    const QString step_rate = val_book_ref(2, grid + 1), step_terminal = val_book_ref(2, grid + 2);
    std::array<std::array<double, kValBookYears>, kValBookGrid> growths{};
    for (int j = 0; j < kValBookGrid; ++j) { // columns: terminal growth
        const double tg = a.terminal_growth + (j - half) * 0.005;
        s.formula(axis, 2 + j, QStringLiteral("=%1+(%2)*%3").arg(c_terminal).arg(j - half).arg(step_terminal), tg,
                  CellStyle::Percent, true);
        const QString c_tg = val_book_ref(2 + j, axis);
        for (int t = 1; t <= kValBookYears; ++t) {
            const int row = head + t;
            const QString year = val_book_ref(kYear, row);
            const double g = !dividends && a.fade && n > 1 ? a.growth + (tg - a.growth) * (t - 1) / (n - 1) : a.growth;
            const double before = t == 1 ? 1.0 : growths[j][t - 2];
            growths[j][t - 1] = t <= n ? before * (1.0 + g) : 0.0;
            const QString previous = t == 1 ? QStringLiteral("1") : val_book_ref(kGrowthOf + j, row - 1);
            s.formula(row, kGrowthOf + j,
                      dividends ? QStringLiteral("=IF(%1>%2,0,%3*(1+%4))").arg(year, c_years, previous, c_growth)
                                : QStringLiteral("=IF(%1>%2,0,%3*(1+IF(AND(%4=1,%2>1),%5+(%6-%5)*(%1-1)/(%2-1),%5)))")
                                      .arg(year, c_years, previous, c_fade, c_growth, c_tg),
                      growths[j][t - 1], CellStyle::Factor);
        }
    }
    for (int i = 0; i < kValBookGrid; ++i) { // rows: discount rate
        const int row = axis + 1 + i;
        const double r = a.discount + (i - half) * 0.01;
        s.formula(row, 1, QStringLiteral("=%1+(%2)*%3").arg(c_rate).arg(i - half).arg(step_rate), r, CellStyle::Percent,
                  true);
        const QString c_r = val_book_ref(1, row);
        std::array<double, kValBookYears> factors{};
        for (int t = 1; t <= kValBookYears; ++t) {
            factors[t - 1] = 1.0 / std::pow(1.0 + r, t);
            s.formula(head + t, kFactorOf + i, QStringLiteral("=1/(1+%1)^%2").arg(c_r, val_book_ref(kYear, head + t)),
                      factors[t - 1], CellStyle::Factor);
        }
        for (int j = 0; j < kValBookGrid; ++j) {
            const double tg = a.terminal_growth + (j - half) * 0.005;
            double sum = 0.0;
            for (int t = 0; t < kValBookYears; ++t)
                sum += growths[j][t] * factors[t];
            sum += growths[j][n - 1] * (1.0 + tg) / (r - tg) / std::pow(1.0 + r, n);
            double v = base * sum;
            if (firm)
                v -= (a.net_debt + a.minority) / kValBookMillion;
            if (!dividends)
                v *= kValBookMillion / a.shares;
            const QString c_tg = val_book_ref(2 + j, axis);
            const QString growth_range = val_book_range(kGrowthOf + j, first, last);
            QString f = QStringLiteral("%1*(SUMPRODUCT(%2,%3)+SUMIF(%4,%5,%2)*(1+%6)/(%7-%6)/(1+%7)^%5)")
                            .arg(c_base, growth_range, val_book_range(kFactorOf + i, first, last),
                                 val_book_range(kYear, first, last), c_years, c_tg, c_r);
            if (firm)
                f = QStringLiteral("(%1-%2-%3)").arg(f, c_debt, c_minority);
            if (!dividends)
                f += QStringLiteral("/") + c_shares;
            s.formula(row, 2 + j, QStringLiteral("=IF(AND(%1>%2,ISNUMBER(%4)),%3,\"-\")").arg(c_r, c_tg, f, r_last),
                      r > tg ? v : Assumptions::kUnknown, CellStyle::PerShare, i == half && j == half);
        }
    }
}

/// Book value and what the company earns on it above its cost of equity.
void val_book_residual(ValBookSheet& s, const Assumptions& a) {
    const int n = std::clamp(a.years, 1, kValBookYears);
    const double payout = std::clamp(std::isfinite(a.payout) ? a.payout : 0.4, 0.0, 1.0);
    const QString c_book =
        s.input(val_book_tr("Book value per share"), a.book_value_ps, CellStyle::PerShare, a.statements);
    const QString c_roe = s.input(val_book_tr("Return on equity"), a.roe, CellStyle::Percent);
    const QString c_payout = s.input(val_book_tr("Share of profit paid out"), payout, CellStyle::Percent,
                                     std::isfinite(a.payout) ? QString() : val_book_tr("not known: 40% assumed"));
    const QString c_terminal = s.input(val_book_tr("Terminal growth"), a.terminal_growth, CellStyle::Percent);
    const QString c_years = s.input(val_book_tr("Years"), n, CellStyle::Whole, val_book_tr("1 to 30"));
    const QString c_rate = val_book_discount(s, a);
    const double long_run = a.discount + std::max(0.0, a.terminal_growth - 0.02);
    const QString c_long_run = s.derived(
        val_book_tr("Return on equity in the end"), QStringLiteral("=%1+MAX(0,%2-0.02)").arg(c_rate, c_terminal),
        long_run, CellStyle::Percent, val_book_tr("the cost of equity, plus terminal growth above 2%"));
    const QString c_price =
        std::isfinite(a.price) ? s.input(val_book_tr("Price of the share"), a.price, CellStyle::PerShare) : QString();

    const int result_row = s.next + 2, head = result_row + (c_price.isEmpty() ? 2 : 3) + 1;
    const int first = head + 1, last = head + kValBookYears;
    constexpr int kYear = 1, kRoe = 2, kBook = 3, kExcess = 4, kFactor = 5, kPresent = 6;
    std::array<double, kValBookYears> roe{}, book{}, excess{}, factor{}, present{};
    double pv = 0.0;
    for (int t = 1; t <= kValBookYears; ++t) {
        const bool in = t <= n;
        roe[t - 1] = !in ? 0.0 : n > 1 ? a.roe + (long_run - a.roe) * (t - 1) / (n - 1) : a.roe;
        book[t - 1] = !in ? 0.0 : t == 1 ? a.book_value_ps : book[t - 2] * (1.0 + roe[t - 2] * (1.0 - payout));
        excess[t - 1] = in ? (roe[t - 1] - a.discount) * book[t - 1] : 0.0;
        factor[t - 1] = 1.0 / std::pow(1.0 + a.discount, t);
        present[t - 1] = excess[t - 1] * factor[t - 1];
        pv += present[t - 1];
    }
    s.next = result_row - 1;
    s.heading({val_book_tr("Result"), a.currency, QString()});
    const QString r_pv = s.derived(
        val_book_tr("Present value of the excess returns"),
        QStringLiteral("=IF(%2,SUM(%1),NA())").arg(val_book_range(kPresent, first, last), val_book_years_ok(c_years)),
        pv, CellStyle::PerShare);
    const double value = a.book_value_ps + pv;
    const QString r_value = s.derived(val_book_tr("Value per share"), QStringLiteral("=%1+%2").arg(c_book, r_pv), value,
                                      CellStyle::PerShare, val_book_tr("book value and the excess returns"), true);
    if (!c_price.isEmpty())
        s.derived(val_book_tr("Against the price"), QStringLiteral("=%1/%2-1").arg(r_value, c_price),
                  value / a.price - 1.0, CellStyle::Percent, {}, true);

    s.next = head;
    s.heading({val_book_tr("Year"), val_book_tr("Return on equity"), val_book_tr("Book value at the start"),
               val_book_tr("Above the cost of equity"), val_book_tr("Discount factor"), val_book_tr("Present value")});
    for (int t = 1; t <= kValBookYears; ++t) {
        const int row = head + t;
        const QString year = val_book_ref(kYear, row);
        s.number(row, kYear, t, CellStyle::Whole);
        s.formula(
            row, kRoe,
            QStringLiteral("=IF(%1>%2,0,IF(%2>1,%3+(%4-%3)*(%1-1)/(%2-1),%3))").arg(year, c_years, c_roe, c_long_run),
            roe[t - 1], CellStyle::Percent);
        s.formula(row, kBook,
                  t == 1 ? QStringLiteral("=%1").arg(c_book)
                         : QStringLiteral("=IF(%1>%2,0,%3*(1+%4*(1-%5)))")
                               .arg(year, c_years, val_book_ref(kBook, row - 1), val_book_ref(kRoe, row - 1), c_payout),
                  book[t - 1], CellStyle::PerShare);
        s.formula(row, kExcess,
                  QStringLiteral("=IF(%1>%2,0,(%3-%4)*%5)")
                      .arg(year, c_years, val_book_ref(kRoe, row), c_rate, val_book_ref(kBook, row)),
                  excess[t - 1], CellStyle::PerShare);
        s.formula(row, kFactor, QStringLiteral("=1/(1+%1)^%2").arg(c_rate, year), factor[t - 1], CellStyle::Factor);
        s.formula(row, kPresent, QStringLiteral("=%1*%2").arg(val_book_ref(kExcess, row), val_book_ref(kFactor, row)),
                  present[t - 1], CellStyle::PerShare);
    }
}

} // namespace

WorkbookSheet valuation_sheet(const Assumptions& a, const ValuationTitle& title, const QString& sheet_name) {
    ValBookSheet s(sheet_name);
    s.text(1, 1, title.company.isEmpty() ? title.symbol : QStringLiteral("%1 (%2)").arg(title.company, title.symbol),
           CellStyle::Title);
    QStringList about{model_name(a.model)};
    if (!title.name.isEmpty())
        about << title.name;
    about << val_book_tr("saved %1").arg(title.saved);
    s.text(2, 1, about.join(QStringLiteral(", ")), CellStyle::Note);
    if (!title.note.isEmpty())
        s.text(3, 1, title.note, CellStyle::Note);
    s.text(4, 1, val_book_tr("The coloured cells are the assumptions: change them and everything below follows."),
           CellStyle::Note);
    s.next = 6;
    s.heading({val_book_tr("Assumptions"), a.currency, QString()});
    if (a.model == Model::ResidualIncome)
        val_book_residual(s, a);
    else
        val_book_growing(s, a);
    QVector<double> widths{46, 16, 22, 18, 18, 16};
    if (a.model != Model::ResidualIncome)
        for (int i = 0; i < 2 * kValBookGrid; ++i)
            widths.append(11);
    return s.take(widths);
}

QString sheet_name_for(const QString& wanted, const QVector<WorkbookSheet>& taken) {
    QStringList names;
    for (const WorkbookSheet& s : taken)
        names << s.name;
    return services::sheet_name(wanted, names, val_book_tr("Valuation"));
}

} // namespace fincept::services::equity::valuation
