#include "services/relationship_map/HolderFlows.h"

#include <QHash>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::relmap {

namespace {

QDate hflow_day(const QString& iso) {
    return QDate::fromString(iso.left(10), Qt::ISODate);
}

void hflow_span(const QDate& day, QDate* first, QDate* last) {
    if (!day.isValid())
        return;
    if (!first->isValid() || day < *first)
        *first = day;
    if (!last->isValid() || day > *last)
        *last = day;
}

/// Symbol of the first entry with this role; empty = none.
QString hflow_with_role(const CorrelationSet& set, const char* role) {
    for (const QString& s : set.symbols) {
        if (set.roles.value(s) == QLatin1String(role))
            return s;
    }
    return {};
}

double hflow_number(const QHash<QString, double>& table, const QString& key) {
    return table.value(key, kNoFlow);
}

} // namespace

HolderFlows holder_flows(const QVector<InstitutionalHolder>& holders) {
    HolderFlows out;
    for (int i = 0; i < holders.size(); ++i) {
        const InstitutionalHolder& h = holders.at(i);
        if (!(std::isfinite(h.shares) && h.shares > 0))
            continue;
        ++out.holders;
        const bool share_known = std::isfinite(h.percentage) && h.percentage > 0;
        if (share_known)
            out.held += h.percentage;
        hflow_span(hflow_day(h.date_reported), &out.first_report, &out.last_report);
        // A position still held cannot have been cut by 100 % or more.
        if (!std::isfinite(h.change_percent) || h.change_percent == 0 || h.change_percent <= -100) {
            ++out.unchanged;
            continue;
        }
        const double part = h.change_percent / (100 + h.change_percent); // of what is held now
        HolderFlow f;
        f.index = i;
        f.moved = h.shares * part;
        if (share_known)
            f.of_company = h.percentage * part;
        ++(f.moved > 0 ? out.buyers : out.sellers);
        (f.moved > 0 ? out.bought : out.sold) += std::abs(f.moved);
        if (share_known)
            (f.moved > 0 ? out.bought_of_company : out.sold_of_company) += std::abs(f.of_company);
        out.rows.append(f);
    }
    std::stable_sort(out.rows.begin(), out.rows.end(),
                     [](const HolderFlow& a, const HolderFlow& b) { return a.moved > b.moved; });
    return out;
}

InsiderFlows insider_flows(const QVector<RelInsiderTrade>& trades, const QDate& since) {
    InsiderFlows out;
    QHash<QString, int> row_of;
    QStringList currencies;
    bool all_valued = true;
    QVector<double> values; // of each row, signed
    for (const RelInsiderTrade& t : trades) {
        const QDate day = hflow_day(t.date);
        if (since.isValid() && day.isValid() && day < since)
            continue;
        const int side = t.kind == QLatin1String("buy") ? 1 : t.kind == QLatin1String("sell") ? -1 : 0;
        if (side == 0) {
            ++out.left_out;
            continue;
        }
        if (!(std::isfinite(t.shares) && t.shares > 0))
            continue;
        ++out.trades;
        hflow_span(day, &out.first, &out.last);
        (side > 0 ? out.bought_shares : out.sold_shares) += t.shares;
        const double value = std::isfinite(t.value) && t.value > 0   ? t.value
                             : std::isfinite(t.price) && t.price > 0 ? t.price * t.shares
                                                                     : 0;
        all_valued = all_valued && value > 0 && !t.currency.isEmpty();
        if (!t.currency.isEmpty() && !currencies.contains(t.currency))
            currencies.append(t.currency);

        const QString who = t.insider.simplified().toUpper();
        auto at = row_of.constFind(who);
        if (at == row_of.constEnd()) {
            InsiderFlow fresh;
            fresh.name = t.insider.simplified();
            fresh.position = t.position;
            out.rows.append(fresh);
            values.append(0);
            at = row_of.insert(who, static_cast<int>(out.rows.size()) - 1);
        }
        InsiderFlow& row = out.rows[*at];
        ++row.trades;
        row.shares += side * t.shares;
        values[*at] += side * value;
        if (day.isValid() && (!row.last.isValid() || day > row.last))
            row.last = day;
    }
    if (out.trades > 0 && all_valued && currencies.size() == 1) {
        out.currency = currencies.first();
        out.bought = 0;
        out.sold = 0;
        for (int i = 0; i < out.rows.size(); ++i)
            out.rows[i].value = values.at(i);
        for (const RelInsiderTrade& t : trades) {
            const QDate day = hflow_day(t.date);
            if ((since.isValid() && day.isValid() && day < since) || !(t.shares > 0))
                continue;
            const double value = t.value > 0 ? t.value : t.price * t.shares;
            if (t.kind == QLatin1String("buy"))
                out.bought += value;
            else if (t.kind == QLatin1String("sell"))
                out.sold += value;
        }
    }
    const bool by_value = !out.currency.isEmpty();
    const auto size = [by_value](const InsiderFlow& f) { return by_value ? f.value : f.shares; };
    for (const InsiderFlow& f : std::as_const(out.rows)) {
        out.buyers += size(f) > 0 ? 1 : 0;
        out.sellers += size(f) < 0 ? 1 : 0;
    }
    std::stable_sort(out.rows.begin(), out.rows.end(),
                     [&size](const InsiderFlow& a, const InsiderFlow& b) { return size(a) > size(b); });
    return out;
}

MoveSplit move_split(const CorrelationSet& set, int min_days) {
    MoveSplit out;
    out.days = set.observations;
    if (!set.present || set.symbols.isEmpty() || set.observations < min_days)
        return out;
    const QString self = set.symbols.first();
    const QString index = hflow_with_role(set, "index");
    if (index.isEmpty() || index == self)
        return out;
    const double total = hflow_number(set.returns, self);
    const double r_index = hflow_number(set.returns, index);
    const double beta = hflow_number(set.beta, index);
    const double with_index = set.value(self, index);
    if (!std::isfinite(total) || !std::isfinite(r_index) || !std::isfinite(beta) || !std::isfinite(with_index))
        return out;
    out.ok = true;
    out.index = index;
    out.index_name = set.labels.value(index, index);
    out.total = 100 * total;
    out.index_return = 100 * r_index;
    out.beta = beta;
    out.market = 100 * beta * r_index;
    out.market_explains = 100 * with_index * with_index;
    out.own = out.total - out.market;
    out.own_explains = 100 - out.market_explains;

    // The sector on top of the market: the regression of the company on the index and on what the
    // sector fund does beyond the index, worked out from the pairwise figures. A correlation and the
    // beta to the same series give the ratio of the two volatilities (beta = correlation × ratio).
    const QString sector = hflow_with_role(set, "sector_etf");
    if (sector.isEmpty() || sector == self)
        return out;
    const double with_sector = set.value(self, sector);
    const double between = set.value(index, sector);
    const double beta_sector = hflow_number(set.beta, sector);
    const double r_sector = hflow_number(set.returns, sector);
    if (!std::isfinite(with_sector) || !std::isfinite(between) || !std::isfinite(beta_sector) ||
        !std::isfinite(r_sector))
        return out;
    // Without a clear correlation the ratios are noise, and a fund that is the index has no part of its own.
    if (std::abs(with_index) < 0.05 || std::abs(with_sector) < 0.05 || std::abs(between) > 0.98)
        return out;
    const double to_index = beta / with_index;          // volatility of the company / of the index
    const double to_sector = beta_sector / with_sector; // ... / of the sector fund
    if (!(to_index > 0) || !(to_sector > 0))
        return out;
    const double alone = 1 - between * between; // of the sector fund's variance: not shared with the index
    const double load = (with_sector - with_index * between) / alone * to_sector;
    const double sector_on_index = between * to_index / to_sector;
    const double both =
        (with_index * with_index + with_sector * with_sector - 2 * with_index * with_sector * between) / alone;
    // Correlations of pairs with different days can contradict each other.
    if (!(both <= 1) || both < with_index * with_index)
        return out;
    out.sector = sector;
    out.sector_name = set.labels.value(sector, sector);
    out.sector_return = 100 * r_sector;
    out.sector_part = 100 * load * (r_sector - sector_on_index * r_index);
    out.own = out.total - out.market - out.sector_part;
    out.sector_explains = 100 * both - out.market_explains;
    out.own_explains = 100 * (1 - both);
    return out;
}

} // namespace fincept::relmap
