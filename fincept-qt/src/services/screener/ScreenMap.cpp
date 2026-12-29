#include "services/screener/ScreenMap.h"

#include "services/analytics/SeriesStats.h"
#include "services/screener/ScreenerMoney.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::screen_map {

namespace {

bool smap_amount(const QString& unit) {
    return screener_money::is_money(unit) || unit == QLatin1String("shares");
}

/// The currency most rows report the metric in; empty when it is no money or nobody says.
QString smap_currency(const QVector<ScreenerRow>& rows, const Metric& m) {
    if (!screener_money::is_money(m.unit))
        return {};
    QVector<QPair<QString, int>> seen;
    for (const ScreenerRow& r : rows) {
        const QString code = std::isfinite(value_of(r, m.id)) ? screener_money::currency_of(r, m.unit) : QString();
        if (code.isEmpty())
            continue;
        const auto it = std::find_if(seen.begin(), seen.end(), [&code](const auto& s) { return s.first == code; });
        if (it == seen.end())
            seen.append({code, 1});
        else
            ++it->second;
    }
    const auto most =
        std::max_element(seen.cbegin(), seen.cend(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return most == seen.cend() ? QString() : most->first;
}

/// The figure if it can be compared with the others: reported, and in their currency.
double smap_comparable(const ScreenerRow& row, const Metric& m, const QString& currency) {
    const double v = value_of(row, m.id);
    if (!std::isfinite(v))
        return kNone;
    return screener_money::is_money(m.unit) && screener_money::currency_of(row, m.unit) != currency ? kNone : v;
}

QVector<double> smap_figures(const QVector<ScreenerRow>& rows, const Metric& m, const QString& currency) {
    QVector<double> out;
    out.reserve(rows.size());
    for (const ScreenerRow& r : rows)
        out.append(smap_comparable(r, m, currency));
    return out;
}

double smap_rank(const QVector<double>& figures, double value, int wanted) {
    const double rank = analytics::percentile_rank(figures, value);
    return wanted < 0 ? 100 - rank : rank;
}

} // namespace

bool Metric::judges() const {
    return wanted != 0 && !smap_amount(unit);
}

double value_of(const ScreenerRow& row, const QString& metric_id) {
    static const QHash<QString, double ScreenerRow::*> kBase{
        {QStringLiteral("price"), &ScreenerRow::price},
        {QStringLiteral("change"), &ScreenerRow::change},
        {QStringLiteral("change_pct"), &ScreenerRow::change_pct},
        {QStringLiteral("volume"), &ScreenerRow::volume},
        {QStringLiteral("avg_volume_3m"), &ScreenerRow::avg_volume_3m},
        {QStringLiteral("market_cap"), &ScreenerRow::market_cap},
        {QStringLiteral("pe"), &ScreenerRow::pe},
        {QStringLiteral("forward_pe"), &ScreenerRow::forward_pe},
        {QStringLiteral("beta"), &ScreenerRow::beta},
    };
    const auto field = row.fields.constFind(metric_id);
    if (field != row.fields.constEnd() && std::isfinite(field.value()))
        return field.value();
    const auto base = kBase.constFind(metric_id);
    return base == kBase.constEnd() ? kNone : row.*base.value();
}

QVector<Metric> metrics_of(const QVector<ScreenerRow>& rows, const QVector<Metric>& base,
                           const QVector<ScreenerColumn>& columns, const QString& criteria_text) {
    QVector<Metric> known;
    for (const ScreenerColumn& c : columns) {
        // "Change % @ screen" repeats a field at the moment the list was drawn up: the live one is shown.
        if (c.id != c.field)
            continue;
        Metric m;
        m.id = c.id;
        m.label = c.label;
        m.unit = c.unit;
        known.append(m);
    }
    const int extra = static_cast<int>(known.size());
    for (const Metric& b : base) {
        if (std::none_of(known.cbegin(), known.cend(), [&b](const Metric& m) { return m.id == b.id; }))
            known.append(b);
    }

    // The labels the script writes the base fields with (scripts/screener_data.py, FIELDS).
    static const QHash<QString, QString> kWritten{
        {QStringLiteral("price"), QStringLiteral("Price")},
        {QStringLiteral("change"), QStringLiteral("Change")},
        {QStringLiteral("change_pct"), QStringLiteral("Change %")},
        {QStringLiteral("volume"), QStringLiteral("Volume")},
        {QStringLiteral("avg_volume_3m"), QStringLiteral("Avg Volume (3M)")},
        {QStringLiteral("market_cap"), QStringLiteral("Market Cap")},
        {QStringLiteral("pe"), QStringLiteral("P/E (TTM)")},
        {QStringLiteral("beta"), QStringLiteral("Beta")},
    };
    QVector<int> order;
    const QStringList parts = criteria_text.split(QStringLiteral(" AND "), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        int found = -1;
        qsizetype matched = 0;
        for (int i = 0; i < known.size(); ++i) {
            const QString label = i < extra ? known.at(i).label : kWritten.value(known.at(i).id);
            if (!label.isEmpty() && label.size() > matched && part.startsWith(label + QLatin1Char(' '))) {
                found = i;
                matched = label.size();
            }
        }
        if (found < 0)
            continue;
        Metric& m = known[found];
        const QString said = part.mid(matched + 1).trimmed();
        const QStringList range = said.split(QStringLiteral(" to "));
        if (said.startsWith(QLatin1Char('>')))
            m.wanted = 1;
        else if (said.startsWith(QLatin1Char('<')))
            m.wanted = -1;
        else if (range.size() == 2)
            m.wanted = range.first() == QLatin1String("0") ? -1 : 0; // "0 to 20" says: below 20, but not negative
        else
            continue;
        m.criterion = said;
        if (!order.contains(found))
            order.append(found);
    }
    for (int i = 0; i < known.size(); ++i) {
        if (!order.contains(i))
            order.append(i);
    }

    QVector<Metric> out;
    for (int i : std::as_const(order)) {
        const auto reported = std::count_if(rows.cbegin(), rows.cend(), [&](const ScreenerRow& r) {
            return std::isfinite(value_of(r, known.at(i).id));
        });
        if (reported >= kFewestRows)
            out.append(known.at(i));
    }
    return out;
}

// ── The map ──────────────────────────────────────────────────────────────────

double Axis::place(const ScreenerRow& row) const {
    const double v = smap_comparable(row, metric, currency);
    if (!std::isfinite(v) || !std::isfinite(lo))
        return kNone;
    const double inside = std::clamp(v, lo, hi);
    return log ? std::log10(inside) : inside;
}

double Axis::figure(double place) const {
    return log ? std::pow(10.0, place) : place;
}

int Axis::edge(double place) const {
    const double low = log ? std::log10(lo) : lo;
    const double high = log ? std::log10(hi) : hi;
    return above > 0 && place >= high ? 1 : below > 0 && place <= low ? -1 : 0;
}

Axis axis_of(const QVector<ScreenerRow>& rows, const Metric& metric) {
    Axis a;
    a.metric = metric;
    a.currency = smap_currency(rows, metric);
    QVector<double> sorted;
    for (const ScreenerRow& r : rows) {
        if (!std::isfinite(value_of(r, metric.id)))
            ++a.missing;
        else if (const double v = smap_comparable(r, metric, a.currency); std::isfinite(v))
            sorted.append(v);
        else
            ++a.foreign;
    }
    a.shown = static_cast<int>(sorted.size());
    if (sorted.isEmpty())
        return a;
    std::sort(sorted.begin(), sorted.end());
    a.lo = sorted.first();
    a.hi = sorted.last();
    if (a.shown < kFewestRows)
        return a;
    a.median = analytics::quantile_sorted(sorted, 0.5);
    a.log = smap_amount(metric.unit) && a.lo > 0 && a.hi > 100 * a.lo;
    const auto scale = [&a](double v) { return a.log ? std::log10(v) : v; };
    const double q1 = scale(analytics::quantile_sorted(sorted, 0.25));
    const double q3 = scale(analytics::quantile_sorted(sorted, 0.75));
    if (q3 > q1) {
        const double reach = 3 * (q3 - q1);
        a.lo = std::max(a.lo, a.figure(q1 - reach));
        a.hi = std::min(a.hi, a.figure(q3 + reach));
    }
    for (double v : std::as_const(sorted)) {
        a.below += v < a.lo ? 1 : 0;
        a.above += v > a.hi ? 1 : 0;
    }
    return a;
}

// ── Standing among the results ───────────────────────────────────────────────

QVector<Standing> standings(const QVector<ScreenerRow>& rows, const QVector<Metric>& metrics, const QString& symbol) {
    QVector<Standing> out;
    const auto row =
        std::find_if(rows.cbegin(), rows.cend(), [&symbol](const ScreenerRow& r) { return r.symbol == symbol; });
    if (row == rows.cend())
        return out;
    for (const Metric& m : metrics) {
        Standing s;
        s.metric = m;
        s.value = value_of(*row, m.id);
        // Among those in its own currency: a yen figure has a place among yen figures.
        s.currency = screener_money::is_money(m.unit) ? screener_money::currency_of(*row, m.unit) : QString();
        const QVector<double> figures = analytics::finite_only(smap_figures(rows, m, s.currency));
        s.among = static_cast<int>(figures.size());
        if (s.among >= kFewestRows) {
            s.median = analytics::median(figures);
            s.rank = smap_rank(figures, s.value, m.wanted);
        }
        out.append(s);
    }
    return out;
}

OverallList overall(const QVector<ScreenerRow>& rows, const QVector<Metric>& metrics) {
    OverallList out;
    QVector<Metric> judges;
    QVector<QVector<double>> figures;
    for (const Metric& m : metrics) {
        if (!m.judges())
            continue;
        const QVector<double> f = smap_figures(rows, m, QString());
        if (analytics::finite_only(f).size() < kFewestRows)
            continue;
        judges.append(m);
        figures.append(f);
    }
    out.criteria = static_cast<int>(judges.size());
    if (out.criteria < 2)
        return out;
    for (int i = 0; i < rows.size(); ++i) {
        Overall o;
        o.symbol = rows.at(i).symbol;
        double sum = 0;
        for (int k = 0; k < judges.size(); ++k) {
            const double rank = smap_rank(figures.at(k), figures.at(k).at(i), judges.at(k).wanted);
            sum += rank; // NaN stays NaN: a row that hides a figure is not ranked by the others
            if (!(rank >= o.worst)) {
                o.worst = rank;
                o.weakest = judges.at(k).label;
            }
            if (!(rank <= o.best))
                o.best = rank;
        }
        o.average = sum / out.criteria;
        if (std::isfinite(o.average))
            out.rows.append(o);
        else
            ++out.incomplete;
    }
    std::stable_sort(out.rows.begin(), out.rows.end(),
                     [](const Overall& a, const Overall& b) { return a.average > b.average; });
    return out;
}

double rank_correlation(const QVector<ScreenerRow>& rows, const Metric& a, const Metric& b, int* pairs) {
    const QString in_a = smap_currency(rows, a);
    const QString in_b = smap_currency(rows, b);
    QVector<double> x;
    QVector<double> y;
    for (const ScreenerRow& r : rows) {
        const double u = smap_comparable(r, a, in_a);
        const double v = smap_comparable(r, b, in_b);
        if (std::isfinite(u) && std::isfinite(v)) {
            x.append(u);
            y.append(v);
        }
    }
    if (pairs)
        *pairs = static_cast<int>(x.size());
    if (x.size() < 20)
        return kNone;
    QVector<double> rank_x;
    QVector<double> rank_y;
    for (int i = 0; i < x.size(); ++i) {
        rank_x.append(analytics::percentile_rank(x, x.at(i)));
        rank_y.append(analytics::percentile_rank(y, y.at(i)));
    }
    return analytics::correlation(rank_x, rank_y);
}

QVector<QPair<QString, int>> sectors_of(const QVector<ScreenerRow>& rows) {
    QVector<QPair<QString, int>> out;
    for (const ScreenerRow& r : rows) {
        if (r.sector.isEmpty())
            continue;
        const auto it = std::find_if(out.begin(), out.end(), [&r](const auto& s) { return s.first == r.sector; });
        if (it == out.end())
            out.append({r.sector, 1});
        else
            ++it->second;
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    return out;
}

} // namespace fincept::services::screen_map
