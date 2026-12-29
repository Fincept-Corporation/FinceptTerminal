#include "services/alt_investments/AltInsights.h"

#include <QHash>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::alt {

namespace {

double altin_number(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() && std::isfinite(v.toDouble()) ? v.toDouble() : kNoAltFigure;
}

void altin_add(FundGroup* g, double paid_in, double distributed, double nav) {
    ++g->funds;
    g->paid_in += paid_in;
    g->distributed += distributed;
    g->nav += nav;
}

FundGroup* altin_group(QVector<FundGroup>* groups, const QString& key) {
    for (FundGroup& g : *groups) {
        if (g.key == key)
            return &g;
    }
    FundGroup fresh;
    fresh.key = key;
    groups->append(fresh);
    return &groups->last();
}

} // namespace

QVector<BookValue> book_value(const QJsonObject& book) {
    QVector<BookValue> out;
    const auto of_currency = [&out](const QString& currency) -> BookValue& {
        for (BookValue& b : out) {
            if (b.currency == currency)
                return b;
        }
        BookValue fresh;
        fresh.currency = currency;
        out.append(fresh);
        return out.last();
    };
    // The book's own order of currencies, the one its tiles follow.
    for (const QJsonValue& v : book.value(QLatin1String("pooled")).toArray())
        of_currency(v.toObject().value(QLatin1String("currency")).toString());

    for (const QJsonValue& v : book.value(QLatin1String("funds")).toArray()) {
        const QJsonObject f = v.toObject();
        BookValue& b = of_currency(f.value(QLatin1String("currency")).toString());
        const double paid_in = altin_number(f, "paid_in");
        const double nav = altin_number(f, "nav");
        if (!(paid_in > 0)) {
            ++b.not_called;
            continue;
        }
        if (!std::isfinite(nav)) {
            ++b.unvalued;
            b.unvalued_paid_in += paid_in;
            continue;
        }
        const double paid = altin_number(f, "distributed");
        const double distributed = std::isfinite(paid) ? paid : 0;
        const int vintage = f.value(QLatin1String("vintage")).toInt();
        altin_add(&b.all, paid_in, distributed, nav);
        altin_add(altin_group(&b.by_strategy, f.value(QLatin1String("strategy")).toString()), paid_in, distributed,
                  nav);
        altin_add(altin_group(&b.by_vintage, vintage > 0 ? QString::number(vintage) : QString()), paid_in, distributed,
                  nav);
    }
    for (BookValue& b : out) {
        std::stable_sort(b.by_strategy.begin(), b.by_strategy.end(),
                         [](const FundGroup& a, const FundGroup& c) { return a.paid_in > c.paid_in; });
        std::sort(b.by_vintage.begin(), b.by_vintage.end(), [](const FundGroup& a, const FundGroup& c) {
            return a.key.isEmpty() != c.key.isEmpty() ? c.key.isEmpty() : a.key.toInt() < c.key.toInt();
        });
    }
    return out;
}

OccupancyPlan occupancy_plan(const QJsonObject& proforma) {
    OccupancyPlan out;
    for (const QJsonValue& v : proforma.value(QLatin1String("years")).toArray()) {
        const QJsonObject row = v.toObject();
        const double potential = altin_number(row, "potential_rent") + altin_number(row, "other_income");
        const double collected = altin_number(row, "egi");
        const double debt = altin_number(row, "debt_service");
        const double fixed = altin_number(row, "opex") + altin_number(row, "capex") + debt;
        OccupancyYear y;
        y.year = row.value(QLatin1String("year")).toInt();
        y.cash = altin_number(row, "cfads");
        if (!(potential > 0) || !(collected > 0) || !std::isfinite(fixed))
            continue;
        const double kept = 1 - altin_number(row, "mgmt_fee") / collected; // of each unit collected, after the fee
        if (!(kept > 0))
            continue;
        y.planned = 100 * collected / potential;
        y.break_even = 100 * fixed / (potential * kept);
        out.has_loan = out.has_loan || debt > 0;
        out.years.append(y);
        if (out.tightest < 0 || y.cushion() < out.years.at(out.tightest).cushion())
            out.tightest = static_cast<int>(out.years.size()) - 1;
    }
    return out;
}

} // namespace fincept::services::alt
