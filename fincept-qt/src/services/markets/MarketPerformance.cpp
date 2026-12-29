#include "services/markets/MarketPerformance.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace fincept::services {

namespace {

// Unity builds batch this file with others: every helper carries the mperf_ prefix.

struct MperfBar {
    QDate date;
    double close = 0; // dividends included: for changes and volatility
    double price = 0; // this and the range as traded: levels to compare a quote with
    double high = 0;
    double low = 0;
};

// A daily bar is stamped at the session's local midnight. Shifting by 13 h
// before taking the UTC calendar day lands inside the session's own date for
// every UTC offset in (-11 h, +13 h] — Tokyo's 15:00Z-the-day-before and New
// Zealand's summer time included (as equity::tmath::daily_utc_midnight()).
QDate mperf_session_date(qint64 ts) {
    constexpr qint64 kDay = 86'400;
    const qint64 shifted = ts + 13 * 3'600;
    qint64 days = shifted / kDay;
    if (shifted % kDay < 0)
        --days; // floor division for pre-1970 stamps
    return QDate(1970, 1, 1).addDays(days);
}

// Close of the last bar dated on/before `anchor`. When the series starts after
// the anchor, its first bar if that is within `tolerance_days`; else NaN.
double mperf_base_close(const QVector<MperfBar>& bars, const QDate& anchor, int tolerance_days) {
    auto it = std::upper_bound(bars.cbegin(), bars.cend(), anchor,
                               [](const QDate& d, const MperfBar& b) { return d < b.date; });
    if (it != bars.cbegin())
        return std::prev(it)->close;
    if (!bars.isEmpty() && tolerance_days > 0 && bars.first().date <= anchor.addDays(tolerance_days))
        return bars.first().close;
    return kMarketDataAbsent;
}

double mperf_pct(double last, double base) {
    if (!std::isfinite(last) || !std::isfinite(base) || base <= 0)
        return kMarketDataAbsent;
    return (last / base - 1.0) * 100.0;
}

} // namespace

PerformanceStats compute_performance(const QVector<HistoryPoint>& daily, double live_price, int periods_per_year) {
    PerformanceStats s;

    QVector<MperfBar> bars;
    bars.reserve(daily.size());
    for (const HistoryPoint& p : daily) {
        if (p.timestamp <= 0 || !std::isfinite(p.close) || p.close <= 0)
            continue;
        const HistoryPoint traded = p.as_traded();
        MperfBar b;
        b.date = mperf_session_date(p.timestamp);
        b.close = p.close;
        b.price = traded.close;
        b.high = (std::isfinite(traded.high) && traded.high > 0) ? traded.high : traded.close;
        b.low = (std::isfinite(traded.low) && traded.low > 0) ? traded.low : traded.close;
        bars.append(b);
    }
    if (bars.isEmpty())
        return s;
    // Sorted by date; for duplicate dates (a re-stamped partial bar) the later
    // one in the input wins.
    std::stable_sort(bars.begin(), bars.end(), [](const MperfBar& a, const MperfBar& b) { return a.date < b.date; });
    QVector<MperfBar> uniq;
    uniq.reserve(bars.size());
    for (const MperfBar& b : bars) {
        if (!uniq.isEmpty() && uniq.last().date == b.date)
            uniq.last() = b;
        else
            uniq.append(b);
    }
    bars = std::move(uniq);

    s.as_of = bars.last().date;
    const bool live = std::isfinite(live_price) && live_price > 0;
    s.last = live ? live_price : bars.last().price;
    // Where the changes run to, on the same basis as the closes they start from.
    const double to = live ? live_price : bars.last().close;

    constexpr int kBoundaryToleranceDays = 4;
    s.change_1w_pct = mperf_pct(to, mperf_base_close(bars, s.as_of.addDays(-7), 0));
    s.change_1m_pct = mperf_pct(to, mperf_base_close(bars, s.as_of.addMonths(-1), 0));
    s.change_3m_pct = mperf_pct(to, mperf_base_close(bars, s.as_of.addMonths(-3), 0));
    s.change_6m_pct = mperf_pct(to, mperf_base_close(bars, s.as_of.addMonths(-6), 0));
    s.change_ytd_pct = mperf_pct(to, mperf_base_close(bars, QDate(s.as_of.year() - 1, 12, 31), kBoundaryToleranceDays));
    s.change_1y_pct = mperf_pct(to, mperf_base_close(bars, s.as_of.addYears(-1), kBoundaryToleranceDays));

    // 52-week range: bars dated after the one-year anchor, plus the live price.
    const QDate year_ago = s.as_of.addYears(-1);
    double hi = -1;
    double lo = -1;
    for (const MperfBar& b : bars) {
        if (b.date <= year_ago)
            continue;
        hi = (hi < 0) ? b.high : std::max(hi, b.high);
        lo = (lo < 0) ? b.low : std::min(lo, b.low);
    }
    if (live && hi > 0) {
        hi = std::max(hi, live_price);
        lo = std::min(lo, live_price);
    }
    if (hi > 0 && lo > 0) {
        s.high_52w = hi;
        s.low_52w = lo;
        s.from_52w_high_pct = mperf_pct(s.last, hi);
        s.from_52w_low_pct = mperf_pct(s.last, lo);
    }

    // 20-day realised volatility from the last 21 closes.
    constexpr int kVolReturns = 20;
    if (bars.size() > kVolReturns && periods_per_year > 0) {
        double rets[kVolReturns];
        double mean = 0;
        const int first = static_cast<int>(bars.size()) - (kVolReturns + 1);
        for (int i = 0; i < kVolReturns; ++i) {
            rets[i] = std::log(bars.at(first + i + 1).close / bars.at(first + i).close);
            mean += rets[i];
        }
        mean /= kVolReturns;
        double ss = 0;
        for (double r : rets)
            ss += (r - mean) * (r - mean);
        const double sd = std::sqrt(ss / (kVolReturns - 1));
        s.volatility_20d_pct = sd * std::sqrt(static_cast<double>(periods_per_year)) * 100.0;
    }
    return s;
}

bool rose_since(const QVector<double>& xs, const QVector<double>& ys, double from_ms) {
    const qsizetype n = std::min(xs.size(), ys.size());
    if (n == 0)
        return true;
    const qsizetype first = std::lower_bound(xs.cbegin(), xs.cbegin() + n, from_ms) - xs.cbegin();
    return ys.at(n - 1) >= ys.at(std::min(first, n - 1));
}

} // namespace fincept::services
