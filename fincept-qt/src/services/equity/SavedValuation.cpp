// src/services/equity/SavedValuation.cpp
#include "services/equity/SavedValuation.h"

#include "services/equity/EquityValuationModels.h"

#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace fincept::services::equity::valuation {

namespace {

QString saved_val_tr(const char* text) {
    return QCoreApplication::translate("SavedValuation", text);
}

struct SavedValField {
    const char* key;
    double Assumptions::*value;
};

/// Every number, by its name in the stored JSON.
constexpr SavedValField kSavedValFields[] = {
    {"base_fcf", &Assumptions::base_fcf},
    {"growth", &Assumptions::growth},
    {"terminal_growth", &Assumptions::terminal_growth},
    {"shares", &Assumptions::shares},
    {"discount", &Assumptions::discount},
    {"risk_free", &Assumptions::risk_free},
    {"beta", &Assumptions::beta},
    {"equity_premium", &Assumptions::equity_premium},
    {"country_premium", &Assumptions::country_premium},
    {"cost_of_debt", &Assumptions::cost_of_debt},
    {"tax_rate", &Assumptions::tax_rate},
    {"market_cap", &Assumptions::market_cap},
    {"gross_debt", &Assumptions::gross_debt},
    {"net_debt", &Assumptions::net_debt},
    {"minority", &Assumptions::minority},
    {"dividend_ps", &Assumptions::dividend_ps},
    {"book_value_ps", &Assumptions::book_value_ps},
    {"roe", &Assumptions::roe},
    {"payout", &Assumptions::payout},
    {"price", &Assumptions::price},
};

} // namespace

QString model_key(Model m) {
    switch (m) {
        case Model::Fcff:
            return QStringLiteral("fcff");
        case Model::Ddm:
            return QStringLiteral("ddm");
        case Model::ResidualIncome:
            return QStringLiteral("ri");
        case Model::Fcfe:
            break;
    }
    return QStringLiteral("fcfe");
}

Model model_of(const QString& key) {
    return key == QLatin1String("fcff")  ? Model::Fcff
           : key == QLatin1String("ddm") ? Model::Ddm
           : key == QLatin1String("ri")  ? Model::ResidualIncome
                                         : Model::Fcfe;
}

QString model_name(Model m) {
    switch (m) {
        case Model::Fcff:
            return saved_val_tr("Free cash flow to the firm");
        case Model::Ddm:
            return saved_val_tr("Dividend discount");
        case Model::ResidualIncome:
            return saved_val_tr("Residual income");
        case Model::Fcfe:
            break;
    }
    return saved_val_tr("Free cash flow to equity");
}

QJsonObject to_json(const Assumptions& a) {
    QJsonObject o{{QStringLiteral("model"), model_key(a.model)},
                  {QStringLiteral("currency"), a.currency},
                  {QStringLiteral("base_source"), a.base_source},
                  {QStringLiteral("years"), a.years},
                  {QStringLiteral("fade"), a.fade},
                  {QStringLiteral("discount_typed"), a.discount_typed},
                  {QStringLiteral("risk_free_source"), a.risk_free_source},
                  {QStringLiteral("statements"), a.statements}};
    for (const SavedValField& f : kSavedValFields)
        if (std::isfinite(a.*f.value)) // a key that is missing is "not known"
            o.insert(QLatin1String(f.key), a.*f.value);
    return o;
}

Assumptions assumptions_from(const QJsonObject& o) {
    Assumptions a;
    a.model = model_of(o.value(QLatin1String("model")).toString());
    a.currency = o.value(QLatin1String("currency")).toString();
    a.base_source = o.value(QLatin1String("base_source")).toString();
    a.years = o.value(QLatin1String("years")).toInt(a.years);
    a.fade = o.value(QLatin1String("fade")).toBool();
    a.discount_typed = o.value(QLatin1String("discount_typed")).toBool();
    a.risk_free_source = o.value(QLatin1String("risk_free_source")).toString();
    a.statements = o.value(QLatin1String("statements")).toString();
    for (const SavedValField& f : kSavedValFields)
        a.*f.value = o.value(QLatin1String(f.key)).toDouble(Assumptions::kUnknown);
    return a;
}

double cost_of_equity(const Assumptions& a) {
    const double country = std::isfinite(a.country_premium) ? a.country_premium : 0.0;
    return a.risk_free + std::max(a.beta, 0.3) * a.equity_premium + country;
}

double built_discount(const Assumptions& a) {
    const double ke = cost_of_equity(a);
    if (a.model != Model::Fcff || !(a.market_cap > 0.0) || !(a.gross_debt > 0.0))
        return ke;
    return (a.market_cap * ke + a.gross_debt * a.cost_of_debt * (1.0 - a.tax_rate)) / (a.market_cap + a.gross_debt);
}

double value_per_share(const Assumptions& a, QString* error) {
    const auto answer = [error](const auto& result) {
        if (!result.ok && error)
            *error = result.error;
        return result.ok ? result.per_share : Assumptions::kUnknown;
    };
    switch (a.model) {
        case Model::Ddm: {
            DdmInputs in;
            in.dps = a.dividend_ps;
            in.growth = a.growth;
            in.terminal_growth = a.terminal_growth;
            in.cost_of_equity = a.discount;
            in.years = a.years;
            return answer(ddm(in));
        }
        case Model::ResidualIncome: {
            ResidualIncomeInputs in;
            in.book_value_ps = a.book_value_ps;
            in.roe = a.roe;
            in.long_run_roe = a.discount + std::max(0.0, a.terminal_growth - 0.02);
            in.payout = std::isfinite(a.payout) ? a.payout : 0.4;
            in.cost_of_equity = a.discount;
            in.years = a.years;
            return answer(residual_income(in));
        }
        case Model::Fcfe:
        case Model::Fcff:
            break;
    }
    DcfInputs in;
    in.fcf = a.base_fcf;
    in.growth = a.growth;
    in.terminal_growth = a.terminal_growth;
    in.discount = a.discount;
    in.years = a.years;
    in.shares = a.shares;
    in.fade = a.fade;
    in.unlevered = a.model == Model::Fcff;
    in.net_debt = a.net_debt;
    in.minority = a.minority;
    return answer(dcf(in));
}

double shares_per_old_share(const QVector<SplitEvent>& splits, const QDate& saved) {
    double factor = 1.0;
    for (const SplitEvent& s : splits) {
        // The split's date is the exchange's, the other one the user's: a day apart at most.
        const qint64 days = saved.daysTo(s.date);
        if (days > 1)
            factor *= s.ratio;
        else if (days >= -1)
            return Assumptions::kUnknown;
    }
    return factor;
}

Assumptions per_todays_share(Assumptions a, double factor) {
    if (!(factor > 0.0))
        return a;
    a.shares *= factor;
    for (double Assumptions::*per_share : {&Assumptions::dividend_ps, &Assumptions::book_value_ps, &Assumptions::price})
        a.*per_share /= factor;
    return a;
}

QVector<Difference> differences(const Assumptions& first, const Assumptions& second) {
    constexpr int kDcf = 1, kFirm = 2, kDividend = 4, kBook = 8, kAll = 15;
    struct Row {
        const char* label;
        Unit unit;
        int models;
        double Assumptions::*value;
        bool direct; ///< enters the value by itself, not through the discount rate
    };
    static constexpr Row kRows[] = {
        {QT_TRANSLATE_NOOP("SavedValuation", "Base free cash flow"), Unit::Money, kDcf | kFirm, &Assumptions::base_fcf,
         true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Dividend per share"), Unit::PerShare, kDividend,
         &Assumptions::dividend_ps, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Book value per share"), Unit::PerShare, kBook,
         &Assumptions::book_value_ps, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Return on equity"), Unit::Percent, kBook, &Assumptions::roe, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Share of profit paid out"), Unit::Percent, kBook, &Assumptions::payout,
         true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Growth of the first years"), Unit::Percent, kDcf | kFirm | kDividend,
         &Assumptions::growth, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Terminal growth"), Unit::Percent, kAll, &Assumptions::terminal_growth,
         true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Discount rate"), Unit::Percent, kAll, &Assumptions::discount, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Risk-free rate"), Unit::Percent, kAll, &Assumptions::risk_free, false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Beta"), Unit::Number, kAll, &Assumptions::beta, false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Equity risk premium"), Unit::Percent, kAll, &Assumptions::equity_premium,
         false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Country risk premium"), Unit::Percent, kAll,
         &Assumptions::country_premium, false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Cost of debt before tax"), Unit::Percent, kFirm,
         &Assumptions::cost_of_debt, false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Tax rate"), Unit::Percent, kFirm, &Assumptions::tax_rate, false},
        {QT_TRANSLATE_NOOP("SavedValuation", "Net debt"), Unit::Money, kFirm, &Assumptions::net_debt, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Minority interest and preferred stock"), Unit::Money, kFirm,
         &Assumptions::minority, true},
        {QT_TRANSLATE_NOOP("SavedValuation", "Shares"), Unit::Shares, kDcf | kFirm, &Assumptions::shares, true},
    };
    const auto bit = [](Model m) {
        return m == Model::Fcfe ? kDcf : m == Model::Fcff ? kFirm : m == Model::Ddm ? kDividend : kBook;
    };
    const int used = bit(first.model) | bit(second.model);
    const bool same_terms = first.model == second.model && first.currency == second.currency;
    const double base = value_per_share(first);
    const auto effect_of = [&](auto change) {
        Assumptions a = first;
        change(a);
        return same_terms ? value_per_share(a) - base : Assumptions::kUnknown;
    };
    QVector<Difference> out;
    for (const Row& r : kRows) {
        if (!(r.models & used))
            continue;
        Difference d;
        d.label = saved_val_tr(r.label);
        d.unit = r.unit;
        if (r.models & bit(first.model))
            d.first = first.*r.value;
        if (r.models & bit(second.model))
            d.second = second.*r.value;
        if (r.direct)
            d.effect = effect_of([&](Assumptions& a) { a.*r.value = second.*r.value; });
        out.append(d);
    }
    Difference years;
    years.label = saved_val_tr("Years before the terminal value");
    years.unit = Unit::Years;
    years.first = first.years;
    years.second = second.years;
    years.effect = effect_of([&](Assumptions& a) { a.years = second.years; });
    out.append(years);
    if (used & (kDcf | kFirm)) {
        Difference fade;
        fade.label = saved_val_tr("Growth fades to the terminal rate");
        fade.unit = Unit::YesNo;
        if (bit(first.model) & (kDcf | kFirm))
            fade.first = first.fade ? 1.0 : 0.0;
        if (bit(second.model) & (kDcf | kFirm))
            fade.second = second.fade ? 1.0 : 0.0;
        fade.effect = effect_of([&](Assumptions& a) { a.fade = second.fade; });
        out.append(fade);
    }
    return out;
}

} // namespace fincept::services::equity::valuation
