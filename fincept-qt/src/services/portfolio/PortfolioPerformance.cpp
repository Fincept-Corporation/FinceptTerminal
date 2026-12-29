// src/services/portfolio/PortfolioPerformance.cpp — see the header for the rules.
#include "services/portfolio/PortfolioPerformance.h"

#include <QCoreApplication>
#include <QHash>
#include <QMap>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::portfolio {

namespace portfolio_perf_detail {

bool perf_finite(double v) {
    return std::isfinite(v);
}

QDate perf_date(const QString& s) {
    return QDate::fromString(s.left(10), Qt::ISODate);
}

/// Level on or before `d` from ascending parallel vectors.
std::optional<double> perf_level_as_of(const QStringList& dates, const QVector<double>& levels, const QDate& d) {
    if (dates.isEmpty() || dates.size() != levels.size() || !d.isValid())
        return std::nullopt;
    const QString key = d.toString(Qt::ISODate);
    const auto it = std::upper_bound(dates.begin(), dates.end(), key);
    if (it == dates.begin())
        return std::nullopt;
    const qsizetype idx = std::distance(dates.begin(), it) - 1;
    const double v = levels[idx];
    if (!perf_finite(v) || v <= 0)
        return std::nullopt;
    // A level more than 7 days stale is no longer "as of" this date.
    const QDate ld = perf_date(dates[idx]);
    if (ld.isValid() && ld.daysTo(d) > 7)
        return std::nullopt;
    return v;
}

bool perf_weekday(const QDate& d) {
    return d.dayOfWeek() <= 5;
}

/// Amounts below this are rounding, in any currency.
constexpr double kMoneyEps = 1e-9;

/// Return on the book, not capital moving in or out of it.
bool perf_is_income(const QString& type) {
    return type == txn::kDividend || type == txn::kInterest || type == txn::kFee || type == txn::kTax;
}

/// External money of one date.
struct DayFlows {
    double in = 0;        // capital paid in
    double out = 0;       // capital taken out, positive
    double income = 0;    // dividends and interest paid out, less stand-alone fees and taxes
    double net = 0;       // Σ of the signed amounts (+ = into the book)
    bool traded = false;  // a BUY or SELL: the book had prices that day
    bool unknown = false; // an amount without an FX rate
};

QMap<QDate, DayFlows> perf_flows_by_day(const QVector<ExternalFlow>& flows) {
    QMap<QDate, DayFlows> by_day;
    for (const auto& f : flows) {
        if (!f.date.isValid())
            continue;
        DayFlows& d = by_day[f.date];
        d.traded = d.traded || f.type == txn::kBuy || f.type == txn::kSell;
        if (!perf_finite(f.amount_base)) {
            d.unknown = true;
            continue;
        }
        d.net += f.amount_base;
        if (perf_is_income(f.type))
            d.income -= f.amount_base;
        else if (f.amount_base >= 0)
            d.in += f.amount_base;
        else
            d.out -= f.amount_base;
    }
    return by_day;
}

/// One day of the period between two stored NAVs.
struct PeriodDay {
    QDate date;
    bool trading = false;
    double open = 0; // what was in the book when the day began
    double in = 0;
    double out = 0;
    double income = 0;
    /// Money at work that day when the period returned `ret`: a sale of the opening book
    /// brings in at most what it was worth (gain included), and pays for the purchases first.
    double capital(double ret) const {
        const double worth = open > 0 ? open * (1.0 + std::max(0.0, ret)) : 0.0;
        return open + in - std::min({in, out, worth});
    }
};

struct PeriodResult {
    std::optional<double> ret; // nullopt: undefined
    QDate from;
    int days = 0;
    int idle_days = 0;
    double net = 0;
    double unattributed = 0;
    bool unknown = false;
    bool estimate = false;
};

/// The return of (d0, d1] under the rules of the header.
PeriodResult perf_period(double v0, double v1, const QDate& d0, const QDate& d1, const QMap<QDate, DayFlows>& flows,
                         const TradingDayFn& trading_day) {
    PeriodResult out;
    QVector<PeriodDay> days;
    double open = std::max(0.0, v0);
    double carried_income = 0; // of dates that are not days of the period
    for (QDate d = d0.addDays(1); d <= d1; d = d.addDays(1)) {
        const DayFlows f = flows.value(d);
        out.net += f.net;
        out.unknown = out.unknown || f.unknown;
        PeriodDay day;
        day.trading = trading_day(d);
        if (day.trading || f.traded || d == d1) {
            day.date = d;
            day.open = open;
            day.in = f.in;
            day.out = f.out;
            day.income = f.income + carried_income;
            carried_income = 0;
            days.append(day);
        } else {
            carried_income += f.income;
        }
        open = std::max(0.0, open + f.in - f.out);
    }

    const double pnl = v1 - v0 - out.net;
    // The capital of a day with both sales and purchases depends on the return itself. Start
    // with the sales paying for all they can and iterate: it settles at once without such a
    // day, and after a few steps with one.
    double ret = std::numeric_limits<double>::infinity();
    double average = 0;
    for (int step = 0; step < 60; ++step) {
        double top = 0, low = 0;
        for (const auto& d : days)
            top = std::max(top, d.capital(ret));
        low = top;
        double sum = 0;
        int active = 0, idle = 0;
        QDate previous = d0;
        out.from = {};
        out.days = 0;
        out.unattributed = 0;
        bool thin = false;
        for (const auto& d : days) {
            const double c = d.capital(ret);
            if (top > kMoneyEps && c >= top * kPerfThinShare) {
                if (active == 0)
                    out.from = previous;
                ++active;
                sum += c;
                low = std::min(low, c);
                out.days += d.trading ? 1 : 0;
            } else if (c <= top * kPerfEmptyShare || top <= kMoneyEps) {
                out.unattributed += d.income;
                idle += d.trading ? 1 : 0;
            } else {
                thin = true;
            }
            previous = d.date;
        }
        out.idle_days = idle;
        out.estimate = active > 1 ? (thin || top - low > top * 0.01) : thin;
        if (active > 0) {
            average = sum / active;
        } else if (v0 > kMoneyEps) {
            // Everything was taken out before the first day of the period opened.
            average = v0;
            out.from = d0;
            out.unattributed = 0;
        }
        if (out.unknown) {
            out.idle_days = 0; // a flow of unknown size: what was invested is not known either
            out.unattributed = 0;
            return out;
        }
        if (average <= kMoneyEps || !perf_finite(pnl))
            return out;
        const double next = (pnl - out.unattributed) / average;
        const bool settled = std::abs(next - ret) < 1e-13 * std::max(1.0, std::abs(next));
        ret = next;
        if (settled)
            break;
    }
    // Losing more than the capital at work takes borrowed money: no return describes it.
    if (perf_finite(ret) && ret >= -1.0 - 1e-9)
        out.ret = std::max(-1.0, ret);
    return out;
}

/// Trading days in (from, to].
int perf_trading_days(const QDate& from, const QDate& to, const TradingDayFn& trading_day) {
    int n = 0;
    for (QDate d = from.addDays(1); d <= to; d = d.addDays(1))
        n += trading_day(d) ? 1 : 0;
    return n;
}

} // namespace portfolio_perf_detail

namespace ppd = portfolio_perf_detail;

QString perf_window_key(PerfWindow w) {
    switch (w) {
        case PerfWindow::MTD:
            return QStringLiteral("MTD");
        case PerfWindow::QTD:
            return QStringLiteral("QTD");
        case PerfWindow::YTD:
            return QStringLiteral("YTD");
        case PerfWindow::Y1:
            return QStringLiteral("1Y");
        case PerfWindow::Y3:
            return QStringLiteral("3Y");
        case PerfWindow::Y5:
            return QStringLiteral("5Y");
        case PerfWindow::All:
            break;
    }
    return QStringLiteral("ALL");
}

PerfWindow perf_window_from_key(const QString& key) {
    const QString k = key.trimmed().toUpper();
    if (k == QLatin1String("MTD"))
        return PerfWindow::MTD;
    if (k == QLatin1String("QTD"))
        return PerfWindow::QTD;
    if (k == QLatin1String("YTD"))
        return PerfWindow::YTD;
    if (k == QLatin1String("1Y"))
        return PerfWindow::Y1;
    if (k == QLatin1String("3Y"))
        return PerfWindow::Y3;
    if (k == QLatin1String("5Y"))
        return PerfWindow::Y5;
    return PerfWindow::All;
}

QDate perf_window_base_date(PerfWindow w, const QDate& as_of) {
    if (!as_of.isValid())
        return {};
    switch (w) {
        case PerfWindow::MTD:
            return QDate(as_of.year(), as_of.month(), 1).addDays(-1);
        case PerfWindow::QTD: {
            const int q_first_month = ((as_of.month() - 1) / 3) * 3 + 1;
            return QDate(as_of.year(), q_first_month, 1).addDays(-1);
        }
        case PerfWindow::YTD:
            return QDate(as_of.year() - 1, 12, 31);
        case PerfWindow::Y1:
            return as_of.addYears(-1);
        case PerfWindow::Y3:
            return as_of.addYears(-3);
        case PerfWindow::Y5:
            return as_of.addYears(-5);
        case PerfWindow::All:
            break;
    }
    return {};
}

QVector<TwrPoint> build_twr(const QVector<PortfolioSnapshot>& snapshots, const QVector<ExternalFlow>& flows,
                            const TradingDayFn& is_trading_day) {
    const TradingDayFn trading_day = is_trading_day ? is_trading_day : TradingDayFn(ppd::perf_weekday);
    // One snapshot per date, ascending (last write for a date wins).
    QMap<QDate, double> nav;
    for (const auto& s : snapshots) {
        const QDate d = ppd::perf_date(s.snapshot_date);
        if (d.isValid() && ppd::perf_finite(s.total_value))
            nav.insert(d, s.total_value);
    }
    const QMap<QDate, ppd::DayFlows> by_day = ppd::perf_flows_by_day(flows);

    QVector<TwrPoint> out;
    out.reserve(nav.size());
    double cum = 0.0;
    QDate prev;
    double prev_nav = 0;
    for (auto it = nav.constBegin(); it != nav.constEnd(); ++it) {
        TwrPoint p;
        p.date = it.key().toString(Qt::ISODate);
        p.nav = it.value();
        if (!prev.isValid()) {
            p.valid = false; // the base point carries no return
            out.append(p);
            prev = it.key();
            prev_nav = it.value();
            continue;
        }
        const ppd::PeriodResult r = ppd::perf_period(prev_nav, p.nav, prev, it.key(), by_day, trading_day);
        p.net_flow = r.net;
        p.idle_days = r.idle_days;
        p.unattributed = r.unattributed;
        p.flow_unknown = r.unknown;
        p.valid = r.ret.has_value();
        if (r.ret) {
            p.period_return = *r.ret;
            p.from = r.from;
            p.days = r.days;
            p.estimate = r.estimate;
            p.suspect = std::abs(*r.ret) > kPerfSuspectReturn * std::sqrt(std::max(1, r.days));
            cum = (1.0 + cum) * (1.0 + *r.ret) - 1.0;
        }
        p.cumulative = cum;
        out.append(p);
        prev = it.key();
        prev_nav = p.nav;
    }
    return out;
}

QVector<PortfolioSnapshot> nav_from_inception(const QVector<PortfolioSnapshot>& snapshots,
                                              const QVector<ExternalFlow>& flows, const TradingDayFn& is_trading_day) {
    QDate first;
    for (const auto& f : flows) {
        const bool pays_in = !ppd::perf_is_income(f.type) && !(ppd::perf_finite(f.amount_base) && f.amount_base <= 0);
        if (pays_in && f.date.isValid() && (!first.isValid() || f.date < first))
            first = f.date;
    }
    if (!first.isValid())
        return snapshots;
    QDate base = first.addDays(-1);
    for (int i = 0; i < 10 && !(is_trading_day ? is_trading_day(base) : ppd::perf_weekday(base)); ++i)
        base = base.addDays(-1);
    QVector<PortfolioSnapshot> out;
    out.reserve(snapshots.size() + 1);
    PortfolioSnapshot empty_book;
    empty_book.snapshot_date = base.toString(Qt::ISODate);
    if (!snapshots.isEmpty())
        empty_book.portfolio_id = snapshots.first().portfolio_id;
    out.append(empty_book);
    for (const auto& s : snapshots) {
        if (ppd::perf_date(s.snapshot_date) >= first)
            out.append(s);
    }
    return out;
}

PerfMoments perf_moments(const PerfObservation* obs, int n, double floor_per_day) {
    PerfMoments m;
    if (n <= 0)
        return m;
    double sum = 0, days = 0;
    for (int i = 0; i < n; ++i) {
        sum += obs[i].ret;
        days += std::max(1, obs[i].days);
    }
    m.mean = sum / days;
    double ss = 0, below = 0;
    for (int i = 0; i < n; ++i) {
        const double k = std::max(1, obs[i].days);
        const double dev = obs[i].ret - k * m.mean;
        const double shortfall = std::min(obs[i].ret - k * floor_per_day, 0.0);
        ss += dev * dev / k;
        below += shortfall * shortfall / k;
    }
    m.sd = n > 1 ? std::sqrt(ss / (n - 1)) : 0.0;
    m.downside = std::sqrt(below / n);
    return m;
}

std::optional<LevelStats> level_stats(const QStringList& dates, const QVector<double>& levels, const QDate& from,
                                      double risk_free, double periods_per_year) {
    LevelStats out;
    double first = 0, last = 0, peak = 0;
    QVector<double> rets;
    const qsizetype n = std::min(dates.size(), levels.size());
    for (qsizetype i = 0; i < n; ++i) {
        const QDate d = ppd::perf_date(dates[i]);
        const double v = levels[i];
        if (!d.isValid() || !ppd::perf_finite(v) || v <= 0 || (from.isValid() && d < from))
            continue;
        if (!out.start.isValid()) {
            out.start = d;
            first = peak = v;
        } else {
            rets.append(v / last - 1.0);
            peak = std::max(peak, v);
            out.max_drawdown = std::min(out.max_drawdown, v / peak - 1.0);
        }
        last = v;
        out.end = d;
    }
    if (rets.size() < 2 || !(periods_per_year > 0))
        return std::nullopt;
    out.total_return = last / first - 1.0;
    const qint64 span = out.start.daysTo(out.end);
    if (span >= kLevelMinCagrDays)
        out.cagr = std::pow(last / first, 365.25 / static_cast<double>(span)) - 1.0;
    double mean = 0, ss = 0;
    for (const double r : rets)
        mean += r;
    mean /= static_cast<double>(rets.size());
    for (const double r : rets)
        ss += (r - mean) * (r - mean);
    const double sd = std::sqrt(ss / static_cast<double>(rets.size() - 1));
    out.volatility = sd * std::sqrt(periods_per_year);
    if (sd > 1e-12)
        out.sharpe =
            (mean - (std::pow(1.0 + risk_free, 1.0 / periods_per_year) - 1.0)) / sd * std::sqrt(periods_per_year);
    return out;
}

std::optional<double> perf_beta(const PerfObservation* obs, const double* benchmark, int n, int min_pairs) {
    double sum_p = 0, sum_b = 0, days = 0;
    int pairs = 0;
    for (int i = 0; i < n; ++i) {
        if (!ppd::perf_finite(benchmark[i]))
            continue;
        sum_p += obs[i].ret;
        sum_b += benchmark[i];
        days += std::max(1, obs[i].days);
        ++pairs;
    }
    if (pairs < std::max(2, min_pairs))
        return std::nullopt;
    double cov = 0, var = 0;
    for (int i = 0; i < n; ++i) {
        if (!ppd::perf_finite(benchmark[i]))
            continue;
        const double k = std::max(1, obs[i].days);
        const double p = obs[i].ret - k * sum_p / days;
        const double b = benchmark[i] - k * sum_b / days;
        cov += p * b / k;
        var += b * b / k;
    }
    if (var <= 1e-14)
        return std::nullopt;
    return cov / var;
}

namespace portfolio_perf_detail {

/// Rate at which the flows discount to 0, compounding once per `unit_days` calendar days.
std::optional<double> perf_irr(const QVector<QPair<QDate, double>>& flows_in, double unit_days) {
    QVector<QPair<QDate, double>> flows;
    for (const auto& f : flows_in)
        if (f.first.isValid() && ppd::perf_finite(f.second) && std::abs(f.second) > 0)
            flows.append(f);
    if (flows.size() < 2)
        return std::nullopt;
    bool pos = false, neg = false;
    for (const auto& f : flows) {
        pos = pos || f.second > 0;
        neg = neg || f.second < 0;
    }
    if (!pos || !neg)
        return std::nullopt;
    QDate t0 = flows.first().first;
    for (const auto& f : flows)
        t0 = std::min(t0, f.first);
    auto npv = [&](double r) {
        double s = 0;
        for (const auto& f : flows)
            s += f.second / std::pow(1.0 + r, t0.daysTo(f.first) / unit_days);
        return s;
    };
    auto dnpv = [&](double r) {
        double s = 0;
        for (const auto& f : flows) {
            const double t = t0.daysTo(f.first) / unit_days;
            s += -t * f.second / std::pow(1.0 + r, t + 1.0);
        }
        return s;
    };
    // Newton from 10 %, then bisection as the safety net.
    double r = 0.1;
    for (int i = 0; i < 60; ++i) {
        const double f = npv(r), d = dnpv(r);
        if (!ppd::perf_finite(f) || !ppd::perf_finite(d) || std::abs(d) < 1e-14)
            break;
        const double nr = r - f / d;
        if (!ppd::perf_finite(nr) || nr <= -0.9999)
            break;
        if (std::abs(nr - r) < 1e-10) {
            if (std::abs(npv(nr)) < 1e-6 * std::max(1.0, std::abs(flows.first().second)))
                return nr;
            break;
        }
        r = nr;
    }
    double lo = -0.9999, hi = 10.0;
    double flo = npv(lo), fhi = npv(hi);
    while (ppd::perf_finite(fhi) && flo * fhi > 0 && hi < 1e4) {
        hi *= 4.0;
        fhi = npv(hi);
    }
    if (!ppd::perf_finite(flo) || !ppd::perf_finite(fhi) || flo * fhi > 0)
        return std::nullopt;
    for (int i = 0; i < 300; ++i) {
        const double mid = 0.5 * (lo + hi);
        const double fm = npv(mid);
        if (!ppd::perf_finite(fm))
            return std::nullopt;
        if ((fm > 0) == (flo > 0)) {
            lo = mid;
            flo = fm;
        } else {
            hi = mid;
        }
        if (hi - lo < 1e-12)
            break;
    }
    return 0.5 * (lo + hi);
}

} // namespace portfolio_perf_detail

std::optional<double> xirr(const QVector<QPair<QDate, double>>& flows) {
    return ppd::perf_irr(flows, 365.25);
}

void compute_realised_metrics(const PerfInputs& in, ComputedMetrics& m) {
    m.window = perf_window_key(in.window);
    m.periods_per_year = in.periods_per_year > 0 ? in.periods_per_year : 252.0;
    m.calendar = in.calendar_id;
    const double ppy = m.periods_per_year;
    // The calendar is asked about the same dates over and over: remember its answers.
    QHash<QDate, bool> known_days;
    const TradingDayFn is_obs_day = [&in, &known_days](const QDate& d) {
        const auto it = known_days.constFind(d);
        if (it != known_days.constEnd())
            return *it;
        const bool trading = in.is_trading_day ? in.is_trading_day(d) : ppd::perf_weekday(d);
        known_days.insert(d, trading);
        return trading;
    };

    const QVector<TwrPoint> all =
        build_twr(in.from_inception ? nav_from_inception(in.snapshots, in.flows, is_obs_day) : in.snapshots, in.flows,
                  is_obs_day);
    if (all.isEmpty())
        return;
    const QDate last_date = ppd::perf_date(all.last().date);
    const QDate as_of = in.as_of.isValid() ? std::min(in.as_of, last_date) : last_date;
    const QDate base_date = perf_window_base_date(in.window, as_of);

    // Base point: last stored day on/before base_date; otherwise the first one.
    int base_idx = 0;
    if (base_date.isValid()) {
        int found = -1;
        for (int i = 0; i < all.size(); ++i) {
            if (ppd::perf_date(all[i].date) <= base_date)
                found = i;
            else
                break;
        }
        if (found < 0) {
            m.notes << QCoreApplication::translate("PortfolioPerformance",
                                                   "History starts %1: shorter than the %2 window")
                           .arg(all.first().date, m.window);
        } else {
            base_idx = found;
            // A base point well before the window's start would count older returns into it: take
            // the stored day nearest to the start, and say so. An empty book has no such gap.
            const int early = all[found].nav > ppd::kMoneyEps
                                  ? ppd::perf_trading_days(ppd::perf_date(all[found].date), base_date, is_obs_day)
                                  : 0;
            if (early > kPerfMaxBaseDrift) {
                if (found + 1 < all.size() &&
                    ppd::perf_trading_days(base_date, ppd::perf_date(all[found + 1].date), is_obs_day) < early)
                    base_idx = found + 1;
                m.notes << QCoreApplication::translate("PortfolioPerformance",
                                                       "No value is stored for %1, the start of the %2 window: it is "
                                                       "measured from %3")
                               .arg(base_date.toString(Qt::ISODate), m.window, all[base_idx].date);
            }
        }
    }
    int end_idx = static_cast<int>(all.size()) - 1;
    while (end_idx > base_idx && ppd::perf_date(all[end_idx].date) > as_of)
        --end_idx;

    // Window series, cumulative rebased to the base point.
    QVector<TwrPoint> win;
    double cum = 0, unattributed = 0;
    int unknown_fx = 0, unmeasured = 0, estimates = 0;
    qint64 invested_days = 0; // calendar days with money at work, for annualising
    QDate start;              // close the first return of the window is measured from
    QString lost_on;
    for (int i = base_idx; i <= end_idx; ++i) {
        TwrPoint p = all[i];
        if (i == base_idx) {
            TwrPoint base; // carries no return, whatever came before the window
            base.date = p.date;
            base.nav = p.nav;
            base.valid = false;
            win.append(base);
            continue;
        }
        if (p.valid) {
            cum = (1.0 + cum) * (1.0 + p.period_return) - 1.0;
            if (!start.isValid())
                start = p.from;
            invested_days += p.from.daysTo(ppd::perf_date(p.date));
            m.perf_suspect += p.suspect ? 1 : 0;
            estimates += p.estimate ? 1 : 0;
            if (p.period_return <= -1.0 && lost_on.isEmpty())
                lost_on = p.date;
        } else {
            ++m.perf_excluded;
            if (p.flow_unknown)
                ++unknown_fx;
            else if (p.nav > ppd::kMoneyEps || win.last().nav > ppd::kMoneyEps)
                ++unmeasured;
        }
        m.perf_idle_days += p.idle_days;
        unattributed += p.unattributed;
        p.cumulative = cum;
        win.append(p);
    }
    m.twr_series = win;
    const QDate d0 = ppd::perf_date(win.first().date);
    const QDate d1 = ppd::perf_date(win.last().date);
    m.perf_start = (start.isValid() ? start : d0).toString(Qt::ISODate);
    m.perf_end = win.last().date;

    // ── Compound the periods onto the calendar's trading days ────────────────
    QVector<PerfObservation> obs;
    int longest = 1;
    {
        auto next_obs_day = [&is_obs_day](QDate d) {
            for (int k = 0; k < 10 && !is_obs_day(d); ++k)
                d = d.addDays(1);
            return d;
        };
        for (int i = 1; i < win.size(); ++i) {
            const TwrPoint& p = win[i];
            if (!p.valid)
                continue;
            const QDate od = next_obs_day(ppd::perf_date(p.date));
            if (!obs.isEmpty() && obs.last().end == od) {
                PerfObservation& o = obs.last();
                o.ret = (1.0 + o.ret) * (1.0 + p.period_return) - 1.0;
                o.days += p.days;
            } else {
                PerfObservation o;
                o.start = p.from;
                o.end = od;
                o.ret = p.period_return;
                o.days = p.days;
                obs.append(o);
            }
        }
        for (auto& o : obs) {
            o.days = std::max(1, o.days);
            m.perf_multi_day += o.days > 1 ? 1 : 0;
            longest = std::max(longest, o.days);
        }
    }
    const int n = static_cast<int>(obs.size());
    m.observations = obs;
    m.perf_observations = n;

    // ── What the reader must know about the figures ──────────────────────────
    if (!lost_on.isEmpty())
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "The book lost its whole value on %1: the time-weighted return is "
                                               "-100 % from then on. The money-weighted return and windows that start "
                                               "later show what came after.")
                       .arg(lost_on);
    if (m.perf_suspect > 0)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "%n period(s) moved more than 25 % a day: kept, but check for "
                                               "unrecorded deposits, withdrawals or bad prices",
                                               nullptr, m.perf_suspect);
    if (unknown_fx > 0)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "%n period(s) contain a flow without an FX rate: their return is not "
                                               "known and is left out",
                                               nullptr, unknown_fx);
    if (unmeasured > 0)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "%n period(s) have no measurable return (value without a recorded "
                                               "purchase, or a loss larger than the money invested) and are left out",
                                               nullptr, unmeasured);
    if (m.perf_idle_days > 0)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "Nothing was invested on %n trading day(s) of the window: they are left "
                                               "out, and annualised figures cover the invested time only",
                                               nullptr, m.perf_idle_days);
    if (estimates > 0)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "%n period(s) span several trading days in which money moved in or out: "
                                               "their return is an estimate, no value is stored for those days",
                                               nullptr, estimates);
    if (longest > 5 || m.perf_multi_day * 10 > n)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "%1 of %2 observations cover several trading days (up to %3) because no "
                                               "value is stored in between: volatility, Sharpe and beta allow for it, "
                                               "falls inside those spans are not seen")
                       .arg(m.perf_multi_day)
                       .arg(n)
                       .arg(longest);
    if (std::abs(unattributed) >= 0.005)
        m.notes << QCoreApplication::translate("PortfolioPerformance",
                                               "Income or costs of %1 fell on days with nothing invested: they are in "
                                               "the money-weighted return, not in the time-weighted one")
                       .arg(QString::number(unattributed, 'f', 2));

    // ── Total and annualised return ──────────────────────────────────────────
    if (start.isValid()) {
        m.total_return = cum * 100.0;
        if (invested_days >= kPerfMinAnnualiseDays)
            m.annualized_return = (std::pow(1.0 + cum, 365.25 / static_cast<double>(invested_days)) - 1.0) * 100.0;
    }

    if (n >= kPerfMinDrawdownObservations) {
        double idx = 1.0, peak = 1.0, mdd = 0.0;
        int single = 0, wins = 0;
        double best = 0, worst = 0;
        for (const auto& o : obs) {
            idx *= (1.0 + o.ret);
            peak = std::max(peak, idx);
            mdd = std::min(mdd, idx / peak - 1.0);
            if (o.days > 1)
                continue; // "best" / "worst" / "share of days up" compare single days
            best = single == 0 ? o.ret : std::max(best, o.ret);
            worst = single == 0 ? o.ret : std::min(worst, o.ret);
            wins += o.ret > 0.0 ? 1 : 0;
            ++single;
        }
        m.max_drawdown = mdd * 100.0;
        m.current_drawdown = (idx / peak - 1.0) * 100.0;
        if (single >= kPerfMinDrawdownObservations) {
            m.win_rate = 100.0 * wins / single;
            m.best_period = best * 100.0;
            m.worst_period = worst * 100.0;
        }
    }

    const double rf_p = std::pow(1.0 + in.risk_free, 1.0 / ppy) - 1.0;
    if (n >= kPerfMinObservations) {
        const PerfMoments pm = perf_moments(obs.constData(), n, rf_p);
        m.realised_volatility = pm.sd * std::sqrt(ppy) * 100.0;
        if (pm.sd > 1e-12)
            m.sharpe = (pm.mean - rf_p) / pm.sd * std::sqrt(ppy);
        if (pm.downside > 1e-12)
            m.sortino = (pm.mean - rf_p) / pm.downside * std::sqrt(ppy);
        if (m.annualized_return && m.max_drawdown && *m.max_drawdown < -0.1)
            m.calmar = *m.annualized_return / std::abs(*m.max_drawdown);
    }

    // ── Benchmark-relative, same observations ─────────────────────────────────
    if (n >= 2 && in.benchmark_dates.size() >= 2 && in.benchmark_dates.size() == in.benchmark_levels.size()) {
        QVector<PerfObservation> po;
        QVector<double> br;
        double sum_p = 0, sum_b = 0, days = 0;
        for (const auto& o : obs) {
            const auto b0 = ppd::perf_level_as_of(in.benchmark_dates, in.benchmark_levels, o.start);
            const auto b1 = ppd::perf_level_as_of(in.benchmark_dates, in.benchmark_levels, o.end);
            if (!b0 || !b1)
                continue;
            po.append(o);
            br.append(*b1 / *b0 - 1.0);
            sum_p += o.ret;
            sum_b += br.last();
            days += o.days;
        }
        const int mc = static_cast<int>(po.size());
        if (mc >= 2) {
            double grow_p = 1.0, grow_b = 1.0;
            for (int i = 0; i < mc; ++i) {
                grow_p *= 1.0 + po[i].ret;
                grow_b *= 1.0 + br[i];
            }
            m.benchmark_return = (grow_b - 1.0) * 100.0;
            m.excess_return = (grow_p - grow_b) * 100.0;
            if (mc < n)
                m.notes << QCoreApplication::translate("PortfolioPerformance",
                                                       "Benchmark figures cover %1 of %2 observations: there is no "
                                                       "benchmark price for the others")
                               .arg(mc)
                               .arg(n);
        }
        if (mc >= kPerfMinObservations) {
            const double pm = sum_p / days, bm = sum_b / days; // per trading day
            double cov = 0, var_b = 0, var_p = 0, active = 0;
            for (int i = 0; i < mc; ++i) {
                const double k = po[i].days;
                const double dp = po[i].ret - k * pm;
                const double db = br[i] - k * bm;
                cov += dp * db / k;
                var_b += db * db / k;
                var_p += dp * dp / k;
                active += (dp - db) * (dp - db) / k;
            }
            if (var_b > 1e-14) {
                const double beta = cov / var_b;
                m.realised_beta = beta;
                m.alpha = ((pm - rf_p) - beta * (bm - rf_p)) * ppy * 100.0;
                if (var_p > 1e-14)
                    m.r_squared = (cov * cov) / (var_b * var_p);
                if (std::abs(beta) > 0.1)
                    m.treynor = (pm - rf_p) * ppy / beta * 100.0;
            }
            const double te = std::sqrt(active / (mc - 1)) * std::sqrt(ppy);
            if (te > 1e-9) {
                m.tracking_error = te * 100.0;
                m.information_ratio = (pm - bm) * ppy / te;
            }
            // Capture ratios on the geometric mean per trading day of the benchmark's up / down periods.
            auto capture = [&](bool up) -> std::optional<double> {
                double gp = 1.0, gb = 1.0, span = 0;
                int count = 0;
                for (int i = 0; i < mc; ++i) {
                    if ((up && br[i] > 0) || (!up && br[i] < 0)) {
                        gp *= 1.0 + po[i].ret;
                        gb *= 1.0 + br[i];
                        span += po[i].days;
                        ++count;
                    }
                }
                if (count < 3 || gp <= 0 || gb <= 0)
                    return std::nullopt;
                const double mp = std::pow(gp, 1.0 / span) - 1.0;
                const double mb = std::pow(gb, 1.0 / span) - 1.0;
                if (std::abs(mb) < 1e-12)
                    return std::nullopt;
                return mp / mb * 100.0;
            };
            m.up_capture = capture(true);
            m.down_capture = capture(false);
        }
    }

    // ── Money-weighted return over the window ─────────────────────────────────
    {
        QVector<QPair<QDate, double>> cf;
        if (win.first().nav > 0)
            cf.append({d0, -win.first().nav});
        bool unknown = false;
        for (const auto& f : in.flows) {
            if (!f.date.isValid() || f.date <= d0 || f.date > d1)
                continue;
            if (!ppd::perf_finite(f.amount_base)) {
                unknown = true;
                break;
            }
            cf.append({f.date, -f.amount_base});
        }
        cf.append({d1, win.last().nav});
        // Calendar days the money was in the book. The rate below is earned only while it is:
        // compounding it over the empty weeks as well would turn 2 % made in a day into 100 %.
        qint64 money_days = 0;
        for (int i = 1; i < win.size(); ++i) {
            const QDate from = ppd::perf_date(win[i - 1].date), to = ppd::perf_date(win[i].date);
            if (win[i - 1].nav > ppd::kMoneyEps) {
                money_days += from.daysTo(to);
                continue;
            }
            QDate paid_in;
            for (const auto& f : in.flows)
                if (f.date > from && f.date <= to && f.amount_base > 0 && (!paid_in.isValid() || f.date < paid_in))
                    paid_in = f.date;
            if (paid_in.isValid())
                money_days += paid_in.daysTo(to);
        }
        if (!unknown && money_days > 0) {
            if (const auto r = ppd::perf_irr(cf, static_cast<double>(money_days))) {
                m.mwr_period = *r * 100.0;
                if (money_days >= kPerfMinAnnualiseDays)
                    m.mwr = (std::pow(1.0 + *r, 365.25 / static_cast<double>(money_days)) - 1.0) * 100.0;
            }
        }
        if (unknown)
            m.notes << QCoreApplication::translate("PortfolioPerformance",
                                                   "Money-weighted return not computed: a flow in the window has no FX "
                                                   "rate");
    }
}

} // namespace fincept::portfolio
