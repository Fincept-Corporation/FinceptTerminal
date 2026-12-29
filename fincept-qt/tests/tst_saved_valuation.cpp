// Unit tests for src/services/equity/SavedValuation (codec, value, comparison) and
// ValuationWorkbook: every formula of the Excel sheet is calculated with the terminal's own
// spreadsheet engine and must give the result written beside it, and the value of the model.

#include "screens/excel/FormulaEngine.h"
#include "services/equity/EquityValuationModels.h"
#include "services/equity/SavedValuation.h"
#include "services/equity/ValuationWorkbook.h"

#include <QHash>
#include <QTest>

#include <cmath>

using namespace fincept::services::equity::valuation;
namespace fe = fincept::screens::formula;

namespace {

bool tsv_near(double a, double b, double tol = 1e-9) {
    return (std::isnan(a) && std::isnan(b)) || std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b));
}

Assumptions tsv_fcfe() {
    Assumptions a;
    a.model = Model::Fcfe;
    a.currency = QStringLiteral("USD");
    a.base_source = QStringLiteral("ttm");
    a.base_fcf = 100e9;
    a.growth = 0.08;
    a.terminal_growth = 0.025;
    a.years = 10;
    a.fade = true;
    a.shares = 15e9;
    a.risk_free = 0.042;
    a.beta = 1.2;
    a.equity_premium = 0.045;
    a.country_premium = 0.0;
    a.discount = 0.096; // 4.2 % + 1.2 × 4.5 %
    a.price = 230;
    a.statements = QStringLiteral("to 2025-09-27");
    return a;
}

Assumptions tsv_fcff() {
    Assumptions a = tsv_fcfe();
    a.model = Model::Fcff;
    a.fade = false;
    a.market_cap = 300e9;
    a.gross_debt = 100e9;
    a.cost_of_debt = 0.05;
    a.tax_rate = 0.2;
    a.discount = 0.082; // (300 × 9.6 % + 100 × 5 % × 0.8) ÷ 400
    a.net_debt = 40e9;
    a.minority = 5e9;
    return a;
}

Assumptions tsv_ddm() {
    Assumptions a = tsv_fcfe();
    a.model = Model::Ddm;
    a.dividend_ps = 3.2;
    a.years = 5;
    return a;
}

Assumptions tsv_ri() {
    Assumptions a = tsv_fcfe();
    a.model = Model::ResidualIncome;
    a.book_value_ps = 120;
    a.roe = 0.16;
    a.payout = 0.35;
    a.terminal_growth = 0.03;
    return a;
}

/// Calculates a sheet from its inputs.
class Calculator : public fe::EvalContext {
  public:
    explicit Calculator(const WorkbookSheet& sheet) {
        for (const WorkbookCell& c : sheet.cells) {
            if (cells_.contains({c.row, c.column}))
                clash = clash.isEmpty() ? fe::cell_label(c.row - 1, c.column - 1) : clash;
            cells_.insert({c.row, c.column}, c);
        }
    }
    fe::Value cell(const QString& sheet, int row, int col) override {
        const QPair<int, int> at{row + 1, col + 1};
        if (!sheet.isEmpty())
            return fe::Value::err(fe::errors::ref());
        const auto known = values_.constFind(at);
        if (known != values_.cend())
            return *known;
        const auto it = cells_.constFind(at);
        fe::Value v;
        if (it != cells_.cend())
            v = !it->formula.isEmpty() ? fe::evaluate(fe::compile(it->formula), *this)
                : !it->text.isEmpty()  ? fe::Value::str(it->text)
                                       : fe::Value::num(it->number);
        values_.insert(at, v);
        return v;
    }
    int row_count(const QString&) override { return 200; }
    int col_count(const QString&) override { return 30; }

    /// The value beside a label in column A.
    double beside(const QString& label) {
        for (auto it = cells_.cbegin(); it != cells_.cend(); ++it)
            if (it.key().second == 1 && it->text == label)
                return cell({}, it.key().first - 1, 1).number;
        return Assumptions::kUnknown;
    }
    bool set(const QString& label, double v) {
        for (auto it = cells_.begin(); it != cells_.end(); ++it)
            if (it.key().second == 1 && it->text == label) {
                auto& input = cells_[{it.key().first, 2}];
                if (!input.input)
                    return false;
                input.number = v;
                values_.clear();
                return true;
            }
        return false;
    }

    QString clash; ///< a cell written twice

  private:
    QHash<QPair<int, int>, WorkbookCell> cells_;
    QHash<QPair<int, int>, fe::Value> values_;
};

WorkbookSheet tsv_sheet(const Assumptions& a) {
    return valuation_sheet(a,
                           {QStringLiteral("ACME"), QStringLiteral("Acme Corp"), QStringLiteral("Base case"), QString(),
                            QStringLiteral("today")},
                           QStringLiteral("ACME"));
}

} // namespace

class TestSavedValuation : public QObject {
    Q_OBJECT
  private slots:
    void value_by_hand() {
        // 100 grows 10 % once: 110, worth 100 today at 10 %. Then 110 × 1.0 ÷ 0.10 = 1100, worth 1000.
        Assumptions a;
        a.base_fcf = 100;
        a.growth = 0.10;
        a.discount = 0.10;
        a.years = 1;
        a.shares = 10;
        QVERIFY(tsv_near(value_per_share(a), 110));
        a.model = Model::Ddm;
        a.dividend_ps = 1;
        QVERIFY(tsv_near(value_per_share(a), 11));
        // Book value 100 earning 15 % at a cost of 10 %: 5 more, worth 4.545 today.
        a.model = Model::ResidualIncome;
        a.book_value_ps = 100;
        a.roe = 0.15;
        a.terminal_growth = 0.02;
        QVERIFY(tsv_near(value_per_share(a), 100 + 5 / 1.1));
        QString why;
        a.book_value_ps = Assumptions::kUnknown;
        QVERIFY(std::isnan(value_per_share(a, &why)));
        QVERIFY(!why.isEmpty());
    }

    void discount_from_its_parts() {
        QVERIFY(tsv_near(built_discount(tsv_fcfe()), 0.096));
        QVERIFY(tsv_near(built_discount(tsv_fcff()), 0.082));
        Assumptions low = tsv_fcfe();
        low.beta = -0.5; // the model uses at least 0.3
        QVERIFY(tsv_near(cost_of_equity(low), 0.042 + 0.3 * 0.045));
        Assumptions debt_free = tsv_fcff();
        debt_free.gross_debt = Assumptions::kUnknown;
        QVERIFY(tsv_near(built_discount(debt_free), 0.096));
    }

    void storage() {
        Assumptions a = tsv_fcff();
        a.discount_typed = true;
        a.risk_free_source = QStringLiteral("US 10Y");
        const Assumptions b = assumptions_from(to_json(a));
        QCOMPARE(to_json(b), to_json(a));
        QVERIFY(b.model == Model::Fcff && b.discount_typed && b.years == 10);
        QCOMPARE(b.risk_free_source, a.risk_free_source);
        QVERIFY(std::isnan(b.dividend_ps)); // was not known
        QCOMPARE(b.net_debt, a.net_debt);
        QCOMPARE(value_per_share(b), value_per_share(a));
        QVERIFY(std::isnan(value_per_share(assumptions_from({}))));
    }

    void after_a_split() {
        using fincept::services::equity::SplitEvent;
        const QDate day(2026, 3, 10);
        const QVector<SplitEvent> splits{
            {QDate(2020, 8, 31), 4.0}, {QDate(2026, 6, 1), 10.0}, {QDate(2026, 9, 1), 0.5}};
        QCOMPARE(shares_per_old_share({}, day), 1.0);
        QCOMPARE(shares_per_old_share(splits, day), 5.0);
        QCOMPARE(shares_per_old_share(splits, QDate(2026, 10, 1)), 1.0);
        QVERIFY(std::isnan(shares_per_old_share(splits, QDate(2026, 6, 1)))); // before or after it?
        QVERIFY(std::isnan(shares_per_old_share(splits, QDate(2026, 5, 31))));
        QVERIFY(std::isnan(shares_per_old_share(splits, QDate(2026, 6, 2))));
        QCOMPARE(shares_per_old_share(splits, QDate(2026, 5, 30)), 5.0);
        for (const Assumptions& a : {tsv_fcfe(), tsv_fcff(), tsv_ddm(), tsv_ri()}) {
            const Assumptions b = per_todays_share(a, 4.0);
            QVERIFY(tsv_near(value_per_share(b), value_per_share(a) / 4.0));
            QVERIFY(tsv_near(value_per_share(b) / b.price, value_per_share(a) / a.price)); // the same upside
            QCOMPARE(b.base_fcf, a.base_fcf);
        }
        QCOMPARE(to_json(per_todays_share(tsv_ri(), Assumptions::kUnknown)), to_json(tsv_ri()));
    }

    void side_by_side() {
        const Assumptions a = tsv_fcfe();
        Assumptions b = a;
        b.growth = 0.10;
        b.beta = 1.4;
        b.discount = 0.105;
        const auto rows = differences(a, b);
        const auto find = [&rows](const char* label) {
            for (const Difference& d : rows)
                if (d.label == QLatin1String(label))
                    return d;
            return Difference{};
        };
        const double base = value_per_share(a);
        Assumptions only_growth = a, only_rate = a;
        only_growth.growth = 0.10;
        only_rate.discount = 0.105;
        QVERIFY(tsv_near(find("Growth of the first years").effect, value_per_share(only_growth) - base));
        QVERIFY(find("Growth of the first years").effect > 0);
        QVERIFY(tsv_near(find("Discount rate").effect, value_per_share(only_rate) - base));
        QCOMPARE(find("Beta").second, 1.4);
        QVERIFY(std::isnan(find("Beta").effect)); // through the discount rate, not a second time
        QCOMPARE(find("Terminal growth").effect, 0.0);
        QVERIFY(find("Net debt").label.isEmpty()); // not part of this model
        // Different models: their assumptions side by side, no effects.
        const auto mixed = differences(a, tsv_ri());
        for (const Difference& d : mixed)
            QVERIFY(std::isnan(d.effect));
        bool book = false;
        for (const Difference& d : mixed)
            book = book || (d.label == QLatin1String("Book value per share") && std::isnan(d.first) && d.second == 120);
        QVERIFY(book);
    }

    void formulas_give_the_models_value_data() {
        QTest::addColumn<int>("which");
        QTest::newRow("cash flow to equity, fading") << 0;
        QTest::newRow("cash flow to the firm") << 1;
        QTest::newRow("dividends") << 2;
        QTest::newRow("residual income") << 3;
        QTest::newRow("typed rate, one year") << 4;
        QTest::newRow("thirty years") << 5;
        QTest::newRow("payout not known") << 6;
    }
    void formulas_give_the_models_value() {
        QFETCH(int, which);
        Assumptions a = which == 1                 ? tsv_fcff()
                        : which == 2               ? tsv_ddm()
                        : which == 3 || which == 6 ? tsv_ri()
                                                   : tsv_fcfe();
        if (which == 4) {
            a.discount_typed = true;
            a.discount = 0.11;
            a.years = 1;
        }
        if (which == 5)
            a.years = 30;
        if (which == 6)
            a.payout = Assumptions::kUnknown;
        const WorkbookSheet sheet = tsv_sheet(a);
        Calculator calc(sheet);
        QCOMPARE(calc.clash, QString());
        int formulas = 0;
        for (const WorkbookCell& c : sheet.cells) {
            if (c.formula.isEmpty())
                continue;
            ++formulas;
            const fe::Value v = calc.cell({}, c.row - 1, c.column - 1);
            QVERIFY2(v.is_number() && tsv_near(v.number, c.number, 1e-7),
                     qPrintable(QStringLiteral("%1: %2 gives %3 %4, written %5")
                                    .arg(fe::cell_label(c.row - 1, c.column - 1), c.formula, v.text)
                                    .arg(v.number, 0, 'g', 12)
                                    .arg(c.number, 0, 'g', 12)));
        }
        QVERIFY(formulas > 90);
        QVERIFY(tsv_near(calc.beside(QStringLiteral("Value per share")), value_per_share(a), 1e-9));
        QVERIFY(tsv_near(calc.beside(QStringLiteral("Against the price")), value_per_share(a) / a.price - 1, 1e-9));
    }

    void changing_an_input_changes_the_value() {
        Assumptions a = tsv_fcff();
        Calculator calc(tsv_sheet(a));
        QVERIFY(calc.set(QStringLiteral("Growth of the first years"), 0.05));
        QVERIFY(calc.set(QStringLiteral("Years before the terminal value"), 7));
        QVERIFY(calc.set(QStringLiteral("Growth fades to the terminal rate"), 1));
        QVERIFY(calc.set(QStringLiteral("Beta"), 1.0));
        QVERIFY(calc.set(QStringLiteral("Net debt (millions)"), -10000));
        a.growth = 0.05;
        a.years = 7;
        a.fade = true;
        a.beta = 1.0;
        a.net_debt = -10e9;
        a.discount = std::round(built_discount(a) * 1e4) / 1e4;
        QVERIFY(tsv_near(calc.beside(QStringLiteral("Value per share")), value_per_share(a), 1e-9));
        QVERIFY(!calc.set(QStringLiteral("Value per share"), 1)); // not an input
    }

    void an_impossible_input_gives_no_value() {
        for (const Assumptions& a : {tsv_fcfe(), tsv_fcff(), tsv_ddm(), tsv_ri()}) {
            const WorkbookSheet sheet = tsv_sheet(a);
            int value_row = 0;
            for (const WorkbookCell& c : sheet.cells)
                if (c.column == 1 && c.text == QLatin1String("Value per share"))
                    value_row = c.row;
            QVERIFY(value_row > 0);
            const QString years = a.model == Model::ResidualIncome ? QStringLiteral("Years")
                                                                   : QStringLiteral("Years before the terminal value");
            for (const double n : {0.0, 2.5, 31.0}) {
                Calculator calc(sheet);
                QVERIFY(calc.set(years, n));
                QVERIFY(calc.cell({}, value_row - 1, 1).is_error());
            }
            if (a.model == Model::ResidualIncome)
                continue; // has no terminal value
            Calculator calc(sheet);
            QVERIFY(calc.set(QStringLiteral("Terminal growth"), 0.12)); // above the discount rate
            QVERIFY(calc.cell({}, value_row - 1, 1).is_error());
        }
    }

    void the_grid_is_the_model_at_other_rates() {
        const Assumptions a = tsv_fcfe();
        const WorkbookSheet sheet = tsv_sheet(a);
        int axis = 0;
        for (const WorkbookCell& c : sheet.cells)
            if (c.text == QLatin1String("Step of terminal growth"))
                axis = c.row + 1;
        QVERIFY(axis > 0);
        Calculator calc(sheet);
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 5; ++j) {
                Assumptions at = a;
                at.discount = a.discount + (i - 2) * 0.01;
                at.terminal_growth = a.terminal_growth + (j - 2) * 0.005;
                QVERIFY(tsv_near(calc.cell({}, axis + i, 1 + j).number, value_per_share(at), 1e-9));
            }
    }

    void sheet_names() {
        QVector<WorkbookSheet> taken(1);
        taken[0].name = QStringLiteral("AAPL Base");
        QCOMPARE(sheet_name_for(QStringLiteral("AAPL: Base?"), taken), QStringLiteral("AAPL Base 2"));
        QCOMPARE(sheet_name_for(QStringLiteral("a/b\\c[1]*'"), {}), QStringLiteral("a b c 1"));
        QCOMPARE(sheet_name_for(QString(40, QLatin1Char('x')), {}).size(), 31);
        QVERIFY(!sheet_name_for(QStringLiteral("  "), {}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestSavedValuation)
#include "tst_saved_valuation.moc"
