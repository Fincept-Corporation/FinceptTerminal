#include "services/algo_trading/DeploymentCheck.h"

#include "services/algo_trading/AlgoRoundTrips.h"
#include "services/analytics/SeriesStats.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::services::algo::check {

namespace {

namespace sst = fincept::services::analytics;

constexpr double kDchZ95 = 1.959963984540054;

/// Central 95 % range of a count with probabilities pmf(0), pmf(1), … and how often it is as far out as
/// `seen`: twice the smaller tail.
struct DchCount {
    int low = 0;
    int high = 0;
    double luck = 1;
};
DchCount dch_count(const std::function<double(int)>& pmf, int most, int seen) {
    double sum = 0;
    double up_to = 0; // P(N <= seen)
    double below = 0; // P(N < seen)
    int low = -1;
    int high = -1;
    for (int k = 0; k <= most; ++k) {
        const double p = pmf(k);
        sum += p;
        below += k < seen ? p : 0;
        up_to += k <= seen ? p : 0;
        if (low < 0 && sum > 0.025)
            low = k;
        if (high < 0 && sum >= 0.975)
            high = k;
    }
    return {std::max(low, 0), high < 0 ? most : high, std::clamp(2 * std::min(up_to, 1 - below), 0.0, 1.0)};
}

Measure dch_normal(double now, double expected, double error) {
    Measure m;
    m.now = now;
    m.expected = expected;
    if (!std::isfinite(now) || !std::isfinite(expected) || !(error > 0))
        return m;
    m.low = expected - kDchZ95 * error;
    m.high = expected + kDchZ95 * error;
    m.luck = 2 * (1 - sst::normal_cdf(std::abs(now - expected) / error));
    return m;
}

} // namespace

QVector<ClosedTrade> closed_trades(const QVector<AlgoTradeRow>& fills, bool flat) {
    QVector<ClosedTrade> out = algo::round_trips(fills, flat);
    out.removeIf([](const ClosedTrade& t) { return t.entry_ms == 0; });
    return out;
}

Slippage slippage(const QVector<AlgoTradeRow>& fills) {
    QVector<double> bps;
    for (const AlgoTradeRow& f : fills) {
        if (!(f.ref_price > 0) || !(f.price > 0))
            continue;
        const QString side = f.side.trimmed().toUpper();
        const double sign = side.startsWith(QLatin1Char('B')) ? 1.0 : side.startsWith(QLatin1Char('S')) ? -1.0 : 0.0;
        if (sign != 0)
            bps.append((f.price / f.ref_price - 1) * 10'000 * sign);
    }
    Slippage s;
    s.fills = static_cast<int>(bps.size());
    s.average = sst::mean(bps);
    if (s.fills >= 2)
        s.error = sst::stdev(bps) / std::sqrt(double(s.fills));
    return s;
}

Measure check_wins(int wins, int trades, int backtest_wins, int backtest_trades) {
    Measure m;
    if (trades <= 0)
        return m;
    m.now = double(wins) / trades;
    if (backtest_trades <= 0 || backtest_wins < 0 || backtest_wins > backtest_trades)
        return m;
    m.expected = double(backtest_wins) / backtest_trades;
    if (trades < kEnoughTrades)
        return m;
    // The true rate is not known, only what the backtest's trades say about it (Beta), and the wins
    // still to come are drawn from that: a beta-binomial count.
    const double a = backtest_wins + 0.5;
    const double b = backtest_trades - backtest_wins + 0.5;
    const double whole = analytics::log_gamma(a + b) - analytics::log_gamma(a) - analytics::log_gamma(b);
    const auto pmf = [=](int k) {
        return std::exp(analytics::log_gamma(trades + 1.0) - analytics::log_gamma(k + 1.0) -
                        analytics::log_gamma(trades - k + 1.0) + whole + analytics::log_gamma(k + a) +
                        analytics::log_gamma(trades - k + b) - analytics::log_gamma(trades + a + b));
    };
    const DchCount c = dch_count(pmf, trades, wins);
    m.low = double(c.low) / trades;
    m.high = double(c.high) / trades;
    m.luck = c.luck;
    return m;
}

Measure check_average(double average, int trades, const BacktestRecord& backtest) {
    if (trades < kEnoughTrades || backtest.trades < kEnoughTrades) {
        Measure m;
        m.now = average;
        m.expected = backtest.average;
        return m;
    }
    return dch_normal(average, backtest.average, backtest.sd * std::sqrt(1.0 / trades + 1.0 / backtest.trades));
}

Measure check_pace(int trades, double days, const BacktestRecord& backtest) {
    Measure m;
    m.now = trades;
    if (!(days > 0) || !(backtest.days > 0) || backtest.trades <= 0)
        return m;
    m.expected = backtest.trades / backtest.days * days;
    if (m.expected < 1 && trades == 0)
        return m; // nothing was due yet
    // Trades arrive at a rate the backtest gives only roughly (Gamma): a negative binomial count.
    const double r = backtest.trades + 0.5;
    const double p = backtest.days / (backtest.days + days);
    const auto pmf = [=](int k) {
        return std::exp(analytics::log_gamma(k + r) - analytics::log_gamma(k + 1.0) - analytics::log_gamma(r) +
                        r * std::log(p) + k * std::log(1 - p));
    };
    const int most = std::max(trades, static_cast<int>(m.expected * 4)) + 60;
    const DchCount c = dch_count(pmf, most, trades);
    m.low = c.low;
    m.high = c.high;
    m.luck = c.luck;
    return m;
}

Measure check_slippage(const Slippage& slip, double assumed) {
    if (slip.fills < kEnoughTrades) {
        Measure m;
        m.now = slip.average;
        m.expected = assumed;
        return m;
    }
    return dch_normal(slip.average, assumed, slip.error);
}

double cone_width(int k, const BacktestRecord& backtest) {
    if (k <= 0)
        return 0;
    return backtest.sd * std::sqrt(k + double(k) * k / std::max(1, backtest.trades));
}

DeploymentCheck check_deployment(const CheckInput& in) {
    using Kind = CheckFact::Kind;
    DeploymentCheck d;
    d.trips = closed_trades(in.fills, in.flat);
    QVector<double> percents;
    for (const ClosedTrade& t : std::as_const(d.trips)) {
        d.wins += t.net_pnl > 0 ? 1 : 0;
        percents.append(t.ret_pct);
    }
    d.average = sst::mean(percents);
    d.slip = slippage(in.fills);
    const int n = static_cast<int>(d.trips.size());

    const auto say = [&d](Kind kind, double weight, const Measure& m = {}, int count = 0) {
        d.facts.append(CheckFact{kind, weight, m.now, m.expected, m.luck, count});
    };
    if (in.backtest.trades <= 0) {
        say(Kind::NoBacktest, 10);
        return d;
    }
    d.win_rate = check_wins(d.wins, n, in.backtest.wins, in.backtest.trades);
    d.pace = check_pace(n, in.days, in.backtest);
    if (in.same_instrument)
        d.average_trade = check_average(d.average, n, in.backtest);
    if (!in.paper)
        d.slippage_cost = check_slippage(d.slip, in.assumed_slippage);
    for (const Measure* m : {&d.win_rate, &d.average_trade, &d.pace, &d.slippage_cost})
        d.measures += m->known() ? 1 : 0;
    d.limit = 0.05 / std::max(1, d.measures);

    int off = 0;
    const auto odd = [&d, &off](const Measure& m) {
        const bool yes = m.known() && m.luck <= d.limit;
        off += yes ? 1 : 0;
        return yes;
    };
    if (odd(d.average_trade))
        say(Kind::AverageOff, 9, d.average_trade, d.average_trade.now > d.average_trade.expected ? 1 : -1);
    if (odd(d.win_rate))
        say(Kind::WinsOff, 8, d.win_rate, d.win_rate.now > d.win_rate.expected ? 1 : -1);
    if (odd(d.pace))
        say(Kind::PaceOff, 7, d.pace, d.pace.now > d.pace.expected ? 1 : -1);
    if (odd(d.slippage_cost) && d.slippage_cost.now > d.slippage_cost.expected)
        say(Kind::SlippageWorse, 8.5, d.slippage_cost);
    if (n < kEnoughTrades)
        say(Kind::TooFew, 6, {}, n);
    else if (off == 0 && d.measures > 0)
        say(Kind::InLine, 10, {}, d.measures);
    if (!in.same_instrument)
        say(Kind::OtherInstrument, 3);
    else if (in.backtest.trades < kEnoughTrades)
        say(Kind::ThinBacktest, 5, {}, in.backtest.trades);
    else if (!std::isfinite(in.backtest.average))
        say(Kind::AverageMissing, 4);
    if (in.paper && n > 0)
        say(Kind::PaperFills, 2);
    std::stable_sort(d.facts.begin(), d.facts.end(),
                     [](const CheckFact& x, const CheckFact& y) { return x.weight > y.weight; });
    return d;
}

} // namespace fincept::services::algo::check
