#include "services/portfolio/BookFundamentals.h"

#include "core/market/InstrumentCurrency.h"

#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::portfolio {

namespace {

constexpr double kBkfMinCoverage = 1.0 / 3; // of the money, before a measure is spoken of
constexpr double kBkfIndebted = 2;          // debt of more than twice the equity
constexpr int kBkfMinSpread = 3;            // holdings before "half of the money" means anything

using BkfField = double OwnedHolding::*;

/// 1 / multiple for a multiple that can be true: a company is not sold for less than a year's profit.
double bkf_yield(double multiple) {
    return std::isfinite(multiple) && std::abs(multiple) >= 1 ? 1 / multiple : kNotReported;
}

OwnedHolding bkf_look_through(const HoldingWithQuote& h, const services::InfoData* info) {
    OwnedHolding o;
    o.symbol = h.symbol;
    o.name = h.name;
    if (!info)
        return o;
    const services::InfoData& i = *info;
    if (o.name.isEmpty())
        o.name = i.name;
    const QString type = i.quote_type.isEmpty() ? h.quote_type.toUpper() : i.quote_type;
    if (type == QLatin1String("EQUITY"))
        o.kind = OwnedHolding::Kind::Company;
    else if (type == QLatin1String("ETF") || type == QLatin1String("MUTUALFUND"))
        o.kind = OwnedHolding::Kind::Fund;
    else if (!type.isEmpty())
        o.kind = OwnedHolding::Kind::Other;

    // Volume is counted in units, for coins in money.
    const double volume = i.avg_volume > 0 ? i.avg_volume : i.average_volume_10d;
    const double size = type == QLatin1String("CRYPTOCURRENCY") ? h.market_value_local : h.quantity;
    if (volume > 0 && size > 0)
        o.days_to_sell = size / (kSellableShare * volume);
    if (o.kind == OwnedHolding::Kind::Other || o.kind == OwnedHolding::Kind::Unknown)
        return o;

    o.earnings = bkf_yield(i.pe_ratio);
    o.next_earnings = bkf_yield(i.forward_pe);
    o.dividends = i.dividend_yield >= 0 && i.dividend_yield < 0.5 ? i.dividend_yield : kNotReported;
    if (o.kind == OwnedHolding::Kind::Fund)
        return o; // margins, growth and debt are a company's

    o.margin = i.profit_margin;
    if (i.price_to_sales > 0)
        o.sales = 1 / i.price_to_sales;
    if (i.price_to_book > 0)
        o.book = 1 / i.price_to_book;
    // No P/E is reported for a loss. What is lost follows from the margin and the price of the sales,
    // else from the loss per share (in pounds where the price is in pence).
    if (!std::isfinite(o.earnings) && i.profit_margin < 0 && std::isfinite(o.sales))
        o.earnings = i.profit_margin * o.sales;
    if (!std::isfinite(o.earnings) && i.trailing_eps < 0 && h.current_price > 0)
        o.earnings = i.trailing_eps * core::market::minor_unit_divisor(i.currency) / h.current_price;
    if (!std::isfinite(o.dividends) && (std::isfinite(o.sales) || std::isfinite(o.earnings)))
        o.dividends = 0; // a company with statements and no dividend reported pays none
    o.sales_growth = i.revenue_growth;
    o.earnings_growth = i.earnings_growth;
    o.debt_to_equity = i.debt_to_equity / 100;
    if (i.target_mean_price > 0 && h.current_price > 0) {
        const double gap = i.target_mean_price / h.current_price - 1;
        if (gap > -0.95 && gap < 9)
            o.target_gap = gap;
    }
    return o;
}

/// The field's average over the money in the holdings that report it.
BookFigure bkf_average(const QVector<OwnedHolding>& all, BkfField field) {
    BookFigure f;
    double sum = 0;
    for (const OwnedHolding& h : all) {
        if (!std::isfinite(h.*field))
            continue;
        sum += h.weight * h.*field;
        f.coverage += h.weight;
        ++f.holdings;
    }
    if (f.coverage > 0)
        f.value = sum / f.coverage;
    return f;
}

/// Sum of one field over the sum of another, over the holdings that report both; NaN unless the
/// lower sum is positive.
BookFigure bkf_quotient(const QVector<OwnedHolding>& all, BkfField upper, BkfField lower) {
    BookFigure f;
    double a = 0;
    double b = 0;
    for (const OwnedHolding& h : all) {
        if (!std::isfinite(h.*upper) || !std::isfinite(h.*lower))
            continue;
        a += h.weight * h.*upper;
        b += h.weight * h.*lower;
        f.coverage += h.weight;
        ++f.holdings;
    }
    if (b > 0)
        f.value = a / b;
    return f;
}

MoneySpread bkf_spread(const QVector<OwnedHolding>& all, BkfField field) {
    MoneySpread s;
    QVector<std::pair<double, double>> rows; // value, weight
    for (const OwnedHolding& h : all) {
        if (std::isfinite(h.*field) && h.weight > 0) {
            rows.append({h.*field, h.weight});
            s.coverage += h.weight;
        }
    }
    s.holdings = static_cast<int>(rows.size());
    if (rows.isEmpty())
        return s;
    std::sort(rows.begin(), rows.end());
    // The value at which `q` of the money is reached; between two holdings when it falls on the border.
    const auto at = [&](double q) {
        const double want = q * s.coverage;
        double sum = 0;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            sum += rows.at(i).second;
            if (std::abs(sum - want) <= 1e-12 && i + 1 < rows.size())
                return (rows.at(i).first + rows.at(i + 1).first) / 2;
            if (sum > want)
                return rows.at(i).first;
        }
        return rows.last().first;
    };
    s.low = at(0.1);
    s.q1 = at(0.25);
    s.median = at(0.5);
    s.q3 = at(0.75);
    s.high = at(0.9);
    return s;
}

/// Share of the money that reports the field for which `test` holds, with up to three of the names.
template <class Test>
double bkf_share(const QVector<OwnedHolding>& all, BkfField field, Test test, QString* names = nullptr,
                 int* count = nullptr) {
    double hit = 0;
    double covered = 0;
    QStringList found; // `all` runs from the largest holding down
    int n = 0;
    for (const OwnedHolding& h : all) {
        if (!std::isfinite(h.*field))
            continue;
        covered += h.weight;
        if (!test(h.*field))
            continue;
        hit += h.weight;
        ++n;
        if (found.size() < 3)
            found.append(h.symbol);
    }
    if (names)
        *names = found.join(QStringLiteral(", "));
    if (count)
        *count = n;
    return covered > 0 ? hit / covered : kNotReported;
}

} // namespace

BookFundamentals book_fundamentals(const QVector<HoldingWithQuote>& holdings,
                                   const QHash<QString, services::InfoData>& info) {
    BookFundamentals b;
    double total = 0;
    for (const HoldingWithQuote& h : holdings) {
        if (h.market_value > 0 && std::isfinite(h.market_value))
            total += h.market_value;
    }
    if (!(total > 0))
        return b;
    double sold = 0;
    double sellable = 0;
    for (const HoldingWithQuote& h : holdings) {
        if (!(h.market_value > 0) || !std::isfinite(h.market_value))
            continue;
        const auto it = info.constFind(h.symbol);
        OwnedHolding o = bkf_look_through(h, it == info.constEnd() ? nullptr : &*it);
        o.weight = h.market_value / total;
        (o.kind == OwnedHolding::Kind::Company ? b.companies
         : o.kind == OwnedHolding::Kind::Fund  ? b.funds
         : o.kind == OwnedHolding::Kind::Other ? b.other
                                               : b.unknown) += o.weight;
        if (std::isfinite(o.days_to_sell)) {
            sellable += o.weight;
            sold += o.weight * std::min(1.0, 1 / o.days_to_sell);
            if (!(o.days_to_sell <= b.slowest_days)) { // also the first, against NaN
                b.slowest_days = o.days_to_sell;
                b.slowest = o.symbol;
            }
        }
        b.holdings.append(o);
    }
    std::stable_sort(b.holdings.begin(), b.holdings.end(),
                     [](const OwnedHolding& x, const OwnedHolding& y) { return x.weight > y.weight; });
    if (sellable > 0)
        b.sold_in_a_day = sold / sellable;

    using H = OwnedHolding;
    b.earnings = bkf_average(b.holdings, &H::earnings);
    b.next_earnings = bkf_average(b.holdings, &H::next_earnings);
    b.sales = bkf_average(b.holdings, &H::sales);
    b.book = bkf_average(b.holdings, &H::book);
    b.dividends = bkf_average(b.holdings, &H::dividends);
    b.target_gap = bkf_average(b.holdings, &H::target_gap);
    b.margin = bkf_quotient(b.holdings, &H::earnings, &H::sales);
    b.payout = bkf_quotient(b.holdings, &H::dividends, &H::earnings);
    b.expected_growth = bkf_quotient(b.holdings, &H::next_earnings, &H::earnings);
    b.expected_growth.value -= 1;
    b.earnings_spread = bkf_spread(b.holdings, &H::earnings);
    b.margin_spread = bkf_spread(b.holdings, &H::margin);
    b.sales_growth = bkf_spread(b.holdings, &H::sales_growth);
    b.earnings_growth = bkf_spread(b.holdings, &H::earnings_growth);
    b.debt = bkf_spread(b.holdings, &H::debt_to_equity);
    b.target_spread = bkf_spread(b.holdings, &H::target_gap);
    return b;
}

QVector<EarningsPart> earnings_parts(const BookFundamentals& book) {
    QVector<EarningsPart> out;
    double earned = 0;
    double money = 0;
    for (const OwnedHolding& h : book.holdings) {
        if (!std::isfinite(h.earnings))
            continue;
        EarningsPart p;
        p.symbol = h.symbol;
        p.share = h.weight * h.earnings;
        p.weight = h.weight;
        earned += p.share;
        money += p.weight;
        out.append(p);
    }
    if (!(earned > 0))
        return {};
    for (EarningsPart& p : out) {
        p.share /= earned;
        p.weight /= money;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const EarningsPart& a, const EarningsPart& b) { return a.share > b.share; });
    return out;
}

QVector<FundamentalFact> fundamental_facts(const BookFundamentals& book) {
    using Kind = FundamentalFact::Kind;
    using H = OwnedHolding;
    QVector<FundamentalFact> out;
    const auto add = [&out](Kind kind, double weight) -> FundamentalFact& {
        FundamentalFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (book.holdings.isEmpty())
        return out;

    if (book.earnings.coverage >= kBkfMinCoverage) {
        const bool earns = book.earnings.value > 0;
        FundamentalFact& f = add(earns ? Kind::Price : Kind::TogetherLose, 100);
        f.a = book.price_to_earnings();
        f.b = 100 * std::abs(book.earnings.value);
        f.c = book.earnings.coverage;
        QString names;
        int n = 0;
        const double losing = bkf_share(book.holdings, &H::earnings, [](double v) { return v < 0; }, &names, &n);
        if (n > 0 && earns) { // else the line above says it
            FundamentalFact& loss = add(Kind::LossMakers, 55 + std::min(25.0, 100 * losing));
            loss.a = losing * book.earnings.coverage;
            loss.n = n;
            loss.name = names;
        }
        // Half of the earnings from a few holdings that are much less than half of the money.
        const QVector<EarningsPart> parts = earnings_parts(book);
        double earned = 0;
        double money = 0;
        QStringList few;
        for (const EarningsPart& p : parts) {
            earned += p.share;
            money += p.weight;
            few.append(p.symbol);
            if (earned >= 0.5)
                break;
        }
        if (parts.size() >= 5 && few.size() <= 3 && earned - money >= 0.1) {
            FundamentalFact& top = add(Kind::FewEarners, 58);
            top.n = static_cast<int>(few.size());
            top.name = few.join(QStringLiteral(", "));
            top.a = money;
            top.b = earned;
        }
    }
    if (book.expected_growth.coverage >= kBkfMinCoverage && std::isfinite(book.expected_growth.value)) {
        FundamentalFact& f = add(Kind::NextYear, 70);
        f.a = book.expected_growth.value;
        f.b = book.next_price_to_earnings();
        f.c = book.expected_growth.coverage;
    }
    if (book.sales_growth.coverage >= kBkfMinCoverage && book.sales_growth.holdings >= kBkfMinSpread) {
        const double shrinking = bkf_share(book.holdings, &H::sales_growth, [](double v) { return v < 0; });
        const bool many = shrinking >= 1.0 / 3;
        FundamentalFact& f = add(many ? Kind::SalesShrink : Kind::SalesGrow, many ? 66 : 48);
        f.a = book.sales_growth.median;
        f.b = shrinking;
        f.c = book.sales_growth.coverage;
    }
    if (book.debt.coverage >= kBkfMinCoverage) {
        QString names;
        const double owing =
            bkf_share(book.holdings, &H::debt_to_equity, [](double v) { return v > kBkfIndebted; }, &names);
        if (owing >= 0.15) {
            FundamentalFact& f = add(Kind::Indebted, 40 + std::min(25.0, 60 * owing));
            f.a = owing;
            f.c = book.debt.coverage;
            f.name = names;
        }
    }
    if (book.payout.coverage >= kBkfMinCoverage && book.payout.value > 1)
        add(Kind::Payout, 62).a = book.payout.value;
    if (book.target_gap.coverage >= kBkfMinCoverage) {
        FundamentalFact& f = add(Kind::Targets, 45);
        f.a = book.target_gap.value;
        f.c = book.target_gap.coverage;
    }
    if (book.slowest_days > 5) {
        FundamentalFact& f = add(Kind::SlowToSell, 60 + std::min(25.0, book.slowest_days / 2));
        f.name = book.slowest;
        f.a = book.slowest_days;
        f.b = book.sold_in_a_day;
    } else if (book.slowest_days <= 1) {
        add(Kind::QuickToSell, 15).a = book.slowest_days;
    }
    const double without = 1 - book.earnings.coverage;
    if (without >= 0.25) {
        FundamentalFact& f = add(Kind::LittleKnown, 30 + 60 * without);
        f.a = without;
        double funds = 0; // funds for which no P/E is reported
        for (const OwnedHolding& h : book.holdings) {
            if (h.kind == H::Kind::Fund && !std::isfinite(h.earnings))
                funds += h.weight;
        }
        f.b = funds;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const FundamentalFact& a, const FundamentalFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::portfolio
