#include "services/equity/ReturnSources.h"

#include "services/equity/GrowthSplit.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr int kRsrcYears[] = {1, 3, 5, 10};
constexpr qint64 kRsrcDay = 86400;
constexpr int kRsrcLateStart = 10;    ///< days: a history that starts later does not cover the window
constexpr double kRsrcNearZero = 8;   ///< earnings that changed by more than this factor
constexpr double kRsrcNotable = 0.02; ///< parts below two points explain nothing worth a sentence

struct RsrcReport {
    QDate day{};
    double eps = 0;
};

bool rsrc_ok(double v) {
    return std::isfinite(v) && v > 0;
}

QVector<RsrcReport> rsrc_reports(const QVector<EarningsEvent>& events) {
    QVector<RsrcReport> out;
    for (const EarningsEvent& e : events) {
        if (e.report_date.isValid() && std::isfinite(e.eps_actual))
            out.append({e.report_date, e.eps_actual});
    }
    std::stable_sort(out.begin(), out.end(), [](const RsrcReport& a, const RsrcReport& b) { return a.day < b.day; });
    // The same report from two sources.
    out.erase(std::unique(out.begin(), out.end(),
                          [](const RsrcReport& a, const RsrcReport& b) { return a.day.daysTo(b.day) < 10; }),
              out.end());
    return out;
}

/// Days between two reports, as a rule: 91, 182 or 365. 0 with fewer than two reports.
int rsrc_pace(const QVector<RsrcReport>& r) {
    QVector<qint64> gaps;
    for (int i = 1; i < r.size(); ++i)
        gaps.append(r.at(i - 1).day.daysTo(r.at(i).day));
    if (gaps.isEmpty())
        return 0;
    std::sort(gaps.begin(), gaps.end());
    const qint64 usual = gaps.at(gaps.size() / 2);
    return usual < 135 ? 91 : usual < 270 ? 182 : 365;
}

double rsrc_trailing(const QVector<RsrcReport>& r, int pace, const QDate& day) {
    if (pace == 0)
        return std::nan("");
    const auto after =
        std::upper_bound(r.cbegin(), r.cend(), day, [](const QDate& d, const RsrcReport& x) { return d < x.day; });
    const int known = static_cast<int>(after - r.cbegin());
    const int needed = 365 / pace; // 4, 2 or 1
    if (known < needed || r.at(known - 1).day.daysTo(day) > pace + 50)
        return std::nan("");
    const qint64 span = r.at(known - needed).day.daysTo(r.at(known - 1).day);
    if (std::abs(span - qint64(needed - 1) * pace) > 50) // a report in between is missing
        return std::nan("");
    double sum = 0;
    for (int i = known - needed; i < known; ++i)
        sum += r.at(i).eps;
    return sum;
}

/// A split the earnings do not know: they jump by its ratio from the report before to the one after.
bool rsrc_breaks_at_split(const QVector<RsrcReport>& r, const QVector<SplitEvent>& splits) {
    for (const SplitEvent& s : splits) {
        if (!rsrc_ok(s.ratio) || std::abs(s.ratio - 1) < 0.2)
            continue;
        for (int i = 1; i < r.size(); ++i) {
            if (!(r.at(i - 1).day < s.date && r.at(i).day >= s.date) || !rsrc_ok(r.at(i - 1).eps) ||
                !rsrc_ok(r.at(i).eps))
                continue;
            const double jump = r.at(i - 1).eps / r.at(i).eps / s.ratio;
            if (jump > 0.7 && jump < 1.4)
                return true;
        }
    }
    return false;
}

double rsrc_a_year(double growth, int years) {
    return growth > -1 ? std::pow(1 + growth, 1.0 / years) - 1 : -1;
}

} // namespace

double trailing_earnings(const QVector<EarningsEvent>& reports, const QDate& day) {
    const QVector<RsrcReport> r = rsrc_reports(reports);
    return rsrc_trailing(r, rsrc_pace(r), day);
}

QVector<ReturnWindow> return_windows(const ReturnInputs& in) {
    using Split = ReturnWindow::Split;
    QVector<ReturnWindow> out;
    QVector<const Candle*> bars;
    bars.reserve(in.daily.size());
    for (const Candle& c : in.daily) {
        if (rsrc_ok(c.close))
            bars.append(&c);
    }
    if (bars.size() < 2)
        return out;
    const auto day_of = [](const Candle* c) {
        return QDateTime::fromSecsSinceEpoch(c->timestamp, QTimeZone::UTC).date();
    };
    const Candle* now = bars.last();
    const QDate today = day_of(now);
    const QVector<RsrcReport> reports = rsrc_reports(in.reports);
    const int pace = rsrc_pace(reports);
    const double eps_now = rsrc_trailing(reports, pace, today);
    const bool breaks = rsrc_breaks_at_split(reports, in.splits);

    for (const int years : kRsrcYears) {
        const QDate start = today.addYears(-years);
        const qint64 end_of_day = QDateTime(start, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch() + kRsrcDay;
        const auto later = std::lower_bound(bars.cbegin(), bars.cend(), end_of_day,
                                            [](const Candle* c, qint64 t) { return c->timestamp < t; });
        const Candle* then = later == bars.cbegin() ? *later : *(later - 1);
        if (std::abs(day_of(then).daysTo(start)) > kRsrcLateStart)
            continue; // not that long a history, or a hole in it
        ReturnWindow w;
        w.years = years;
        w.from = then->timestamp;
        w.to = now->timestamp;
        w.close_then = then->close;
        w.close_now = now->close;
        w.price = now->close / then->close - 1;
        w.price_year = rsrc_a_year(w.price, years);
        if (rsrc_ok(now->adj_close) && rsrc_ok(then->adj_close)) {
            const double total = now->adj_close / then->adj_close - 1;
            // A source without the adjustment repeats the plain close: dividends were paid, but none show.
            const bool paid = std::any_of(in.dividends.cbegin(), in.dividends.cend(), [&](const DividendEvent& d) {
                return d.amount > 0 && d.date > day_of(then) && d.date <= today;
            });
            if (!paid || std::abs(total - w.price) > 1e-6) {
                w.total = total;
                w.total_year = rsrc_a_year(total, years);
                w.dividends = total - w.price;
            }
        }

        w.eps_now = eps_now;
        w.eps_then = rsrc_trailing(reports, pace, day_of(then));
        if (!std::isfinite(w.eps_now) || !std::isfinite(w.eps_then))
            w.split = Split::NotOnFile;
        else if (!in.earnings_in_currency)
            w.split = Split::Currency;
        else if (breaks)
            w.split = Split::BeforeSplit;
        else if (w.eps_now <= 0)
            w.split = Split::LossNow;
        else if (w.eps_then <= 0)
            w.split = Split::LossThen;
        else if (w.eps_now > kRsrcNearZero * w.eps_then || w.eps_then > kRsrcNearZero * w.eps_now)
            w.split = Split::NearZero;
        else {
            w.pe_now = now->close * in.unit / w.eps_now;
            w.pe_then = then->close * in.unit / w.eps_then;
            const QVector<double> parts = split_growth({w.eps_now / w.eps_then, w.pe_now / w.pe_then});
            if (parts.size() == 2) {
                w.split = Split::Ok;
                w.from_earnings = parts.at(0);
                w.from_multiple = parts.at(1);
            }
        }
        out.append(w);
    }
    return out;
}

QVector<ReturnFact> return_facts(const QVector<ReturnWindow>& windows) {
    using Kind = ReturnFact::Kind;
    QVector<ReturnFact> out;
    const auto why = [&windows](int i) {
        const ReturnWindow& w = windows.at(i);
        const bool more_earned = w.from_earnings > 0;
        const bool dearer = w.from_multiple > 0;
        ReturnFact f;
        f.window = i;
        f.a = w.from_earnings;
        f.b = w.from_multiple;
        f.kind = w.price >= 0 ? (more_earned && dearer ? Kind::BothUp
                                 : more_earned         ? Kind::EarningsUp
                                                       : Kind::MultipleUp)
                              : (!more_earned && !dearer ? Kind::BothDown
                                 : more_earned           ? Kind::MultipleDown
                                                         : Kind::EarningsDown);
        return f;
    };
    int longest = -1;
    int shortest = -1;
    int with_dividends = -1;
    for (int i = 0; i < windows.size(); ++i) {
        const ReturnWindow& w = windows.at(i);
        if (w.split == ReturnWindow::Split::Ok &&
            std::max(std::abs(w.from_earnings), std::abs(w.from_multiple)) >= kRsrcNotable) {
            shortest = shortest < 0 ? i : shortest;
            longest = i;
        }
        if (w.dividends > 0 && w.total_year - w.price_year >= 0.0005)
            with_dividends = i;
    }
    if (longest >= 0) {
        ReturnFact f = why(longest);
        f.weight = 90;
        out.append(f);
    }
    if (shortest >= 0 && shortest != longest) {
        ReturnFact f = why(shortest);
        f.weight = 80;
        out.append(f);
    }
    if (with_dividends >= 0) {
        ReturnFact f;
        f.kind = Kind::Dividends;
        f.weight = 70;
        f.window = with_dividends;
        f.a = windows.at(with_dividends).total_year;
        f.b = windows.at(with_dividends).price_year;
        out.append(f);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ReturnFact& x, const ReturnFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::equity
