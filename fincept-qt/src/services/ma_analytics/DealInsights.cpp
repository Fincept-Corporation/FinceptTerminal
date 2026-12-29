#include "services/ma_analytics/DealInsights.h"

#include "services/analytics/SeriesStats.h"

#include <QHash>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::services::ma {

namespace {

/// A finite number under `key`, else NaN. The database can hand figures over as text.
double dins_number(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return v.toDouble();
    if (v.isString()) {
        bool ok = false;
        const double d = v.toString().trimmed().toDouble(&ok);
        if (ok && std::isfinite(d))
            return d;
    }
    return kNoFigure;
}

/// The exit the headline returns belong to. The script keys its scenarios by the multiple.
QJsonObject dins_base_exit(const QJsonObject& scenarios, double equity_out) {
    QVector<QJsonObject> all;
    for (const QJsonValue& v : scenarios)
        all.append(v.toObject());
    std::sort(all.begin(), all.end(), [](const QJsonObject& a, const QJsonObject& b) {
        return dins_number(a, "exit_multiple") < dins_number(b, "exit_multiple");
    });
    const auto fits = [equity_out](const QJsonObject& s) {
        const double equity = dins_number(s, "exit_equity_value");
        return std::abs(equity - equity_out) <= 1e-9 * std::max(1.0, std::abs(equity_out));
    };
    if (all.isEmpty())
        return {};
    if (const QJsonObject middle = all.at(all.size() / 2); fits(middle))
        return middle;
    for (const QJsonObject& s : std::as_const(all)) {
        if (fits(s))
            return s;
    }
    return {};
}

double dins_annual(double money_multiple, int years) {
    return years > 0 ? 100 * (std::pow(money_multiple, 1.0 / years) - 1) : kNoFigure;
}

PaidSpread dins_spread(QVector<double> values) {
    PaidSpread out;
    out.deals = static_cast<int>(values.size());
    if (values.isEmpty())
        return out;
    std::sort(values.begin(), values.end());
    out.median = analytics::quantile_sorted(values, 0.5);
    out.low = values.first();
    out.high = values.last();
    if (values.size() >= kMinMiddleHalf) {
        out.q1 = analytics::quantile_sorted(values, 0.25);
        out.q3 = analytics::quantile_sorted(values, 0.75);
    }
    return out;
}

PaidGroup dins_group(const QString& name, const QVector<PaidDeal>& deals) {
    PaidGroup out;
    out.name = name;
    out.deals = static_cast<int>(deals.size());
    QVector<double> premiums;
    QVector<double> multiples;
    for (const PaidDeal& d : deals) {
        if (std::isfinite(d.premium))
            premiums.append(d.premium);
        if (std::isfinite(d.ev_ebitda) && d.ev_ebitda > 0)
            multiples.append(d.ev_ebitda);
    }
    out.premium = dins_spread(premiums);
    out.ev_ebitda = dins_spread(multiples);
    return out;
}

} // namespace

LboBridge lbo_bridge(const QJsonObject& model) {
    LboBridge out;
    const QJsonObject deal = model.value(QLatin1String("transaction_summary")).toObject();
    const QJsonObject returns = model.value(QLatin1String("returns")).toObject();
    const QJsonObject leverage =
        model.value(QLatin1String("capital_structure")).toObject().value(QLatin1String("leverage_metrics")).toObject();
    out.equity_in = dins_number(returns, "entry_equity");
    out.equity_out = dins_number(returns, "exit_equity");
    const QJsonObject exit = dins_base_exit(model.value(QLatin1String("exit_scenarios")).toObject(), out.equity_out);
    out.entry_ebitda = dins_number(deal, "entry_ebitda");
    out.entry_multiple = dins_number(deal, "entry_multiple");
    out.exit_ebitda = dins_number(exit, "exit_ebitda");
    out.exit_multiple = dins_number(exit, "exit_multiple");
    out.exit_net_debt = dins_number(exit, "exit_net_debt");
    const double entry_debt = dins_number(leverage, "total_debt");

    out.growth = (out.exit_ebitda - out.entry_ebitda) * out.entry_multiple;
    out.multiple = (out.exit_multiple - out.entry_multiple) * out.exit_ebitda;
    out.debt = entry_debt - out.exit_net_debt;
    const double left = out.exit_ebitda * out.exit_multiple - out.exit_net_debt; // for the equity, if positive
    out.lenders = left < 0 ? -left : 0;
    const double sum = out.growth + out.multiple + out.debt + out.lenders;
    const double scale = std::max(1.0, std::abs(out.entry_ebitda * out.entry_multiple));
    // NaN fails both comparisons. Parts that do not add up are not shown as if they did.
    if (!(out.equity_in > 0) || !(std::abs(sum - out.gain()) <= 1e-6 * scale))
        return out;
    out.ok = true;

    out.years = static_cast<int>(std::lround(std::max(0.0, deal.value(QLatin1String("holding_period")).toDouble())));
    out.moic = out.equity_out / out.equity_in;
    out.irr = dins_number(returns, "irr_pct");
    const double flat = std::max(0.0, out.exit_ebitda * out.entry_multiple - out.exit_net_debt);
    out.flat_moic = flat / out.equity_in;
    out.flat_irr = dins_annual(out.flat_moic, out.years);
    out.target_irr = dins_number(model.value(QLatin1String("assumptions")).toObject(), "target_irr_pct");
    if (out.exit_ebitda > 0) {
        out.break_even_multiple = (out.equity_in + out.exit_net_debt) / out.exit_ebitda;
        if (std::isfinite(out.target_irr) && out.years > 0) {
            const double wanted = out.equity_in * std::pow(1 + out.target_irr / 100, out.years);
            out.target_multiple = (wanted + out.exit_net_debt) / out.exit_ebitda;
        }
    }
    return out;
}

PaidDeal paid_deal(const QJsonObject& row) {
    PaidDeal out;
    out.verified = row.value(QLatin1String("verified")).toInt() == 1;
    const QString status = row.value(QLatin1String("deal_status")).toString().trimmed();
    out.called_off = status.compare(QLatin1String("Terminated"), Qt::CaseInsensitive) == 0 ||
                     status.compare(QLatin1String("Withdrawn"), Qt::CaseInsensitive) == 0;
    const QDate day = QDate::fromString(row.value(QLatin1String("announcement_date")).toString().left(10), Qt::ISODate);
    out.year = day.isValid() ? day.year() : 0;
    out.industry = row.value(QLatin1String("industry")).toString().simplified();
    out.premium = dins_number(row, "premium_1day");
    out.ev_ebitda = dins_number(row, "ev_ebitda");
    return out;
}

PricesPaid prices_paid(const QVector<PaidDeal>& deals) {
    PricesPaid out;
    out.listed = static_cast<int>(deals.size());
    QVector<PaidDeal> counted;
    for (const PaidDeal& d : deals) {
        if (!d.verified) {
            ++out.unverified;
        } else if (d.called_off) {
            ++out.called_off;
        } else {
            counted.append(d);
            out.no_premium += std::isfinite(d.premium) ? 0 : 1;
            out.no_multiple += std::isfinite(d.ev_ebitda) ? 0 : 1;
            out.no_earnings += d.ev_ebitda <= 0 ? 1 : 0; // NaN compares false
            out.no_industry += d.industry.isEmpty() ? 1 : 0;
            out.no_year += d.year > 0 ? 0 : 1;
        }
    }
    out.all = dins_group(QString(), counted);

    QHash<QString, QVector<PaidDeal>> industries; // by the name in lower case, shown as first written
    QHash<QString, QString> written;
    QHash<int, QVector<PaidDeal>> years;
    for (const PaidDeal& d : std::as_const(counted)) {
        if (!d.industry.isEmpty()) {
            const QString key = d.industry.toLower();
            if (!written.contains(key))
                written.insert(key, d.industry);
            industries[key].append(d);
        }
        if (d.year > 0)
            years[d.year].append(d);
    }
    for (auto it = industries.cbegin(); it != industries.cend(); ++it)
        out.by_industry.append(dins_group(written.value(it.key()), it.value()));
    std::sort(out.by_industry.begin(), out.by_industry.end(), [](const PaidGroup& a, const PaidGroup& b) {
        return a.deals != b.deals ? a.deals > b.deals : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QVector<int> order;
    for (auto it = years.cbegin(); it != years.cend(); ++it)
        order.append(it.key());
    std::sort(order.begin(), order.end(), std::greater<>());
    for (int year : std::as_const(order))
        out.by_year.append(dins_group(QString::number(year), years.value(year)));
    return out;
}

} // namespace fincept::services::ma
