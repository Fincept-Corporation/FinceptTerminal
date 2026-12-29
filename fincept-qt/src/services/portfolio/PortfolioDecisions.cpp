#include "services/portfolio/PortfolioDecisions.h"

#include <QHash>

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

namespace {

constexpr int kPfdecMaxGapDays = 7; // a benchmark level this old still stands for a date

double pfdec_median(QVector<double> v) {
    if (v.isEmpty())
        return kNoAnswer;
    std::sort(v.begin(), v.end());
    const qsizetype n = v.size();
    return n % 2 ? v.at(n / 2) : (v.at(n / 2 - 1) + v.at(n / 2)) / 2;
}

/// Benchmark levels by date; the last level at or before a date, when it is recent enough.
class PfdecLevels {
  public:
    PfdecLevels(const QStringList& dates, const QVector<double>& levels) {
        const qsizetype n = std::min(dates.size(), levels.size());
        for (qsizetype i = 0; i < n; ++i) {
            const QDate d = QDate::fromString(dates.at(i).left(10), Qt::ISODate);
            if (d.isValid() && std::isfinite(levels.at(i)) && levels.at(i) > 0)
                rows_.append({d, levels.at(i)});
        }
        std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) { return a.date < b.date; });
    }
    double at(const QDate& d) const {
        auto it = std::upper_bound(rows_.cbegin(), rows_.cend(), d,
                                   [](const QDate& day, const Row& row) { return day < row.date; });
        if (it == rows_.cbegin())
            return kNoAnswer;
        --it;
        return it->date.daysTo(d) <= kPfdecMaxGapDays ? it->level : kNoAnswer;
    }

  private:
    struct Row {
        QDate date;
        double level = 0;
    };
    QVector<Row> rows_;
};

} // namespace

BenchmarkMirror benchmark_mirror(const QVector<TwrPoint>& series, const QStringList& bench_dates,
                                 const QVector<double>& bench_levels) {
    BenchmarkMirror m;
    const PfdecLevels levels(bench_dates, bench_levels);
    double units = 0;
    for (const TwrPoint& p : series) {
        const QDate day = QDate::fromString(p.date.left(10), Qt::ISODate);
        if (!day.isValid() || !std::isfinite(p.nav))
            continue;
        const double level = levels.at(day);
        if (m.points.isEmpty()) {
            // The first day with money in the book and a level to compare with.
            if (!(p.nav > 0) || !std::isfinite(level))
                continue;
            units = p.nav / level;
            m.started_with = p.nav;
            m.points.append({day, p.nav, p.nav});
            continue;
        }
        if (p.flow_unknown || !std::isfinite(p.net_flow)) {
            m.stop = BenchmarkMirror::Stop::UnknownFlow;
            m.stopped_on = day;
            break;
        }
        if (!std::isfinite(level)) {
            m.stop = BenchmarkMirror::Stop::NoBenchmark;
            m.stopped_on = day;
            break;
        }
        if (p.net_flow != 0) {
            units += p.net_flow / level;
            ++m.flows;
            (p.net_flow > 0 ? m.added : m.withdrawn) += std::abs(p.net_flow);
        }
        // An empty book is matched by an empty mirror; below zero there is nothing left to compare.
        if (units * level < -1e-6 * std::max(1.0, m.started_with)) {
            m.stop = BenchmarkMirror::Stop::Overdrawn;
            m.stopped_on = day;
            break;
        }
        m.points.append({day, p.nav, std::max(0.0, units * level)});
    }
    return m;
}

SaleRecord sale_record(const QVector<RealizedLot>& realized) {
    SaleRecord r;
    struct Sum {
        int at = -1; // position in r.sales; −1 = left out
        double days = 0;
        double units = 0;
        bool known = true;
    };
    QHash<QString, Sum> by_sale;
    QVector<ClosedSale> all;
    for (qsizetype i = 0; i < realized.size(); ++i) {
        const RealizedLot& lot = realized.at(i);
        // A row without an id is a sale of its own.
        const QString key = lot.sell_id.isEmpty() ? QStringLiteral("#%1").arg(i) : lot.sell_id;
        Sum& s = by_sale[key];
        if (s.at < 0) {
            s.at = static_cast<int>(all.size());
            ClosedSale sale;
            sale.sell_id = lot.sell_id;
            sale.symbol = lot.symbol;
            sale.closed = lot.close_date;
            all.append(sale);
        }
        ClosedSale& sale = all[s.at];
        if (!std::isfinite(lot.gain_base) || !std::isfinite(lot.cost_base))
            s.known = false;
        else {
            sale.gain += lot.gain_base;
            sale.cost += lot.cost_base;
        }
        s.days += lot.holding_days * lot.quantity;
        s.units += lot.quantity;
    }
    QVector<bool> known(all.size(), true);
    for (const Sum& s : std::as_const(by_sale)) {
        known[s.at] = s.known;
        if (s.units > 0)
            all[s.at].held_days = static_cast<int>(std::lround(s.days / s.units));
    }
    QVector<double> days_won;
    QVector<double> days_lost;
    for (qsizetype i = 0; i < all.size(); ++i) {
        if (!known.at(i)) {
            ++r.unknown;
            continue;
        }
        const ClosedSale& sale = all.at(i);
        r.sales.append(sale);
        r.net += sale.gain;
        if (sale.gain > 0) {
            ++r.wins;
            r.won += sale.gain;
            days_won.append(sale.held_days);
        } else if (sale.gain < 0) {
            ++r.losses;
            r.lost -= sale.gain;
            days_lost.append(sale.held_days);
        }
    }
    std::stable_sort(r.sales.begin(), r.sales.end(),
                     [](const ClosedSale& a, const ClosedSale& b) { return a.closed < b.closed; });
    r.median_days_won = pfdec_median(days_won);
    r.median_days_lost = pfdec_median(days_lost);
    return r;
}

QVector<TrimEffect> trim_effects(const QVector<HoldingWithQuote>& holdings, const MarketAnalytics& risk, double slice) {
    QVector<TrimEffect> out;
    if (!risk.ann_vol || !(*risk.ann_vol > 0) || !(slice > 0))
        return out;
    double covered = 0;
    double share = 0;
    for (const HoldingWithQuote& h : holdings) {
        const auto it = risk.holdings.constFind(h.symbol);
        if (it == risk.holdings.constEnd() || !it->risk_contribution || !std::isfinite(h.weight) || h.weight <= 0)
            continue;
        TrimEffect t;
        t.symbol = h.symbol;
        t.weight = h.weight / 100;
        t.risk_share = *it->risk_contribution;
        covered += t.weight;
        share += t.risk_share;
        out.append(t);
    }
    // One holding cannot be trimmed into "the others", and shares that add up to nothing say nothing.
    if (out.size() < 2 || !(covered > 0) || !(std::abs(share) > 1e-9))
        return {};
    const double vol = *risk.ann_vol;
    for (TrimEffect& t : out) {
        t.weight /= covered;
        t.risk_share /= share;
        // d(vol)/d(weight i) = vol × risk share / weight; the others gain in proportion to theirs.
        const double marginal = vol * t.risk_share / t.weight;
        t.into_cash = -slice * marginal;
        t.into_others = t.weight < 1 ? slice * (vol - marginal) / (1 - t.weight) : 0;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const TrimEffect& a, const TrimEffect& b) { return a.into_others < b.into_others; });
    return out;
}

} // namespace fincept::portfolio
