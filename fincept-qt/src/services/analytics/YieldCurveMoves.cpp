#include "services/analytics/YieldCurveMoves.h"

#include <QDateTime>
#include <QJsonObject>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::services::analytics {

namespace {

constexpr double kYcmLittle = 5; // bp: a move this small is the noise of a few days
constexpr int kYcmMonth = 30;

/// "month_3" -> 0.25, "year_10" -> 10; NaN for any other key.
double ycm_tenor(const QString& key) {
    bool ok = false;
    if (key.startsWith(QLatin1String("month_"))) {
        const int n = key.mid(6).toInt(&ok);
        return ok && n > 0 ? n / 12.0 : kNoYield;
    }
    if (key.startsWith(QLatin1String("year_"))) {
        const int n = key.mid(5).toInt(&ok);
        return ok && n > 0 ? double(n) : kNoYield;
    }
    return kNoYield;
}

double ycm_ms(const QDate& day) {
    return double(QDateTime(day, QTime(0, 0), QTimeZone::utc()).toMSecsSinceEpoch());
}

/// Share of `values` below `v`, ties counted half, in percent.
double ycm_rank(const QVector<double>& values, double v) {
    if (values.isEmpty())
        return kNoYield;
    double below = 0;
    for (const double x : values)
        below += x < v ? 1 : x == v ? 0.5 : 0;
    return 100 * below / double(values.size());
}

} // namespace

CurveHistory curve_history(const QJsonArray& rows) {
    CurveHistory h;
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
            const double t = ycm_tenor(it.key());
            if (std::isfinite(t) && !h.years.contains(t))
                h.years.append(t);
        }
        if (h.years.size() >= 20)
            break;
    }
    std::sort(h.years.begin(), h.years.end());
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        CurveDay d;
        d.date = QDate::fromString(o.value(QStringLiteral("date")).toString().left(10), Qt::ISODate);
        if (!d.date.isValid())
            continue;
        d.yields.fill(kNoYield, h.years.size());
        int known = 0;
        for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
            const double t = ycm_tenor(it.key());
            const qsizetype at = std::isfinite(t) ? h.years.indexOf(t) : -1;
            if (at < 0 || !it.value().isDouble())
                continue;
            d.yields[at] = it.value().toDouble();
            ++known;
        }
        if (known >= 2)
            h.days.append(d);
    }
    std::stable_sort(h.days.begin(), h.days.end(),
                     [](const CurveDay& a, const CurveDay& b) { return a.date < b.date; });
    return h;
}

int tenor_at(const CurveHistory& h, double years) {
    for (int i = 0; i < h.years.size(); ++i) {
        if (std::abs(h.years.at(i) - years) < 1e-6)
            return i;
    }
    return -1;
}

double yield_at(const CurveHistory& h, int day, double years) {
    const int t = tenor_at(h, years);
    return t >= 0 && day >= 0 && day < h.days.size() ? h.days.at(day).yields.at(t) : kNoYield;
}

int day_on_or_before(const CurveHistory& h, const QDate& date) {
    int found = -1;
    for (int i = 0; i < h.days.size() && h.days.at(i).date <= date; ++i)
        found = i;
    return found;
}

QVector<QPointF> curve_spread(const CurveHistory& h, double long_years, double short_years) {
    QVector<QPointF> out;
    out.reserve(h.days.size());
    for (int i = 0; i < h.days.size(); ++i) {
        const double bp = (yield_at(h, i, long_years) - yield_at(h, i, short_years)) * 100;
        if (std::isfinite(bp))
            out.append({ycm_ms(h.days.at(i).date), std::round(bp * 1e6) / 1e6});
    }
    return out;
}

SpreadReading read_spread(const QVector<QPointF>& spread) {
    SpreadReading r;
    r.days = static_cast<int>(spread.size());
    if (spread.isEmpty())
        return r;
    const auto day = [](const QPointF& p) {
        return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(p.x()), QTimeZone::utc()).date();
    };
    QVector<double> values;
    values.reserve(spread.size());
    r.now = spread.last().y();
    r.inverted = r.now < 0;
    for (const QPointF& p : spread) {
        values.append(p.y());
        r.inverted_days += p.y() < 0 ? 1 : 0;
        if (!(p.y() >= r.low)) {
            r.low = p.y();
            r.low_day = day(p);
        }
        if (!(p.y() <= r.high)) {
            r.high = p.y();
            r.high_day = day(p);
        }
    }
    r.rank = ycm_rank(values, r.now);
    for (qsizetype i = spread.size() - 1; i > 0; --i) {
        if ((spread.at(i - 1).y() < 0) != r.inverted) {
            r.since = day(spread.at(i));
            break;
        }
    }
    return r;
}

CurveMove curve_move(const CurveHistory& h, int from, int to) {
    CurveMove m;
    m.from = from;
    m.to = to;
    if (from < 0 || to < 0 || from >= h.days.size() || to >= h.days.size())
        return m;
    for (int t = 0; t < h.years.size(); ++t) {
        const double bp = (h.days.at(to).yields.at(t) - h.days.at(from).yields.at(t)) * 100;
        m.change.append(std::isfinite(bp) ? std::round(bp * 1e6) / 1e6 : kNoYield);
    }
    const int two = tenor_at(h, 2);
    const int ten = tenor_at(h, 10);
    if (two < 0 || ten < 0)
        return m;
    m.short_end = m.change.at(two);
    m.long_end = m.change.at(ten);
    if (!std::isfinite(m.short_end) || !std::isfinite(m.long_end))
        return m;
    const double s = m.short_end;
    const double l = m.long_end;
    using Kind = CurveMove::Kind;
    if (std::max(std::abs(s), std::abs(l)) < kYcmLittle)
        m.kind = Kind::Little;
    else if (std::abs(l - s) < kYcmLittle || (s * l > 0 && std::abs(l - s) < 0.25 * std::max(std::abs(s), std::abs(l))))
        m.kind = s + l > 0 ? Kind::Up : Kind::Down;
    else if (l > s)
        m.kind = s + l > 0 ? Kind::LongRoseMore : Kind::ShortFellMore;
    else
        m.kind = s + l > 0 ? Kind::ShortRoseMore : Kind::LongFellMore;
    return m;
}

QVector<CurveFact> curve_facts(const CurveHistory& h) {
    using Kind = CurveFact::Kind;
    QVector<CurveFact> out;
    if (!h.usable())
        return out;
    const auto add = [&out](Kind kind, double weight) -> CurveFact& {
        CurveFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    const int last = static_cast<int>(h.days.size()) - 1;

    const SpreadReading slope = read_spread(curve_spread(h, 10, 2));
    if (slope.days > 0) {
        CurveFact& f = add(slope.inverted ? Kind::Inverted : Kind::Upright, slope.inverted ? 60 : 50);
        f.a = slope.now;
        f.day = slope.since;
        f.n = slope.inverted_days;
        f.m = slope.days;
    }
    const SpreadReading bills = read_spread(curve_spread(h, 10, 0.25));
    if (bills.days > 0 && bills.inverted) {
        CurveFact& f = add(Kind::BillsPay, 52);
        f.a = bills.now;
        f.day = bills.since;
        f.n = bills.inverted_days;
        f.m = bills.days;
    }
    const CurveMove month = curve_move(h, day_on_or_before(h, h.days.at(last).date.addDays(-kYcmMonth)), last);
    if (month.kind != CurveMove::Kind::Unknown) {
        CurveFact& f = add(Kind::MonthMove, month.kind == CurveMove::Kind::Little ? 40 : 56);
        f.a = month.short_end;
        f.b = month.long_end;
        f.move = month.kind;
        f.day = h.days.at(month.from).date;
    }
    QVector<double> tens;
    for (int i = 0; i <= last; ++i) {
        const double y = yield_at(h, i, 10);
        if (std::isfinite(y))
            tens.append(y);
    }
    const double now = yield_at(h, last, 10);
    if (tens.size() >= 60 && std::isfinite(now)) {
        const double rank = ycm_rank(tens, now);
        if (rank >= 80 || rank <= 20) {
            CurveFact& f = add(rank >= 80 ? Kind::HighYield : Kind::LowYield, 45);
            f.a = now;
            f.b = rank;
            f.m = static_cast<int>(tens.size());
        }
    }
    int best = -1;
    for (int t = 0; t < h.years.size(); ++t) {
        const double y = h.days.at(last).yields.at(t);
        if (std::isfinite(y) && (best < 0 || y > h.days.at(last).yields.at(best)))
            best = t;
    }
    if (best >= 0) {
        CurveFact& f = add(Kind::BestTenor, 30);
        f.a = h.days.at(last).yields.at(best);
        f.n = best;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const CurveFact& x, const CurveFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics
