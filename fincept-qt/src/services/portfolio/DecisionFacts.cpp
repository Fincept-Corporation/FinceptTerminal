#include "services/portfolio/DecisionFacts.h"

#include "services/portfolio/PortfolioPerformance.h"

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

namespace {

namespace dfct_an = services::analytics;

constexpr int kDfctMaxGapDays = 7;       // a benchmark level this old still stands for a date
constexpr double kDfctNothing = 1e-9;    // what is left of a book that lost everything
constexpr double kDfctClearRatio = 0.1;  // a Sharpe ratio closer to zero than this has no direction
constexpr double kDfctNotable = -0.05;   // a fall worth a sentence
constexpr double kDfctRoundFall = -0.01; // closer to the high than this is "at the high"

/// The last level at or before `day` when it is not older than a week, else NaN.
double dfct_level(const QStringList& dates, const QVector<double>& levels, const QDate& day) {
    if (!day.isValid() || dates.size() != levels.size())
        return kNoAnswer;
    const auto it = std::upper_bound(dates.cbegin(), dates.cend(), day.toString(Qt::ISODate));
    if (it == dates.cbegin())
        return kNoAnswer;
    const qsizetype at = std::distance(dates.cbegin(), it) - 1;
    const double v = levels.at(at);
    const QDate found = QDate::fromString(dates.at(at).left(10), Qt::ISODate);
    return std::isfinite(v) && v > 0 && found.isValid() && found.daysTo(day) <= kDfctMaxGapDays ? v : kNoAnswer;
}

double dfct_change(const QStringList& dates, const QVector<double>& levels, const QDate& from, const QDate& to) {
    return dfct_level(dates, levels, to) / dfct_level(dates, levels, from) - 1; // NaN when one is missing
}

/// Evidence from returns over `days` trading days each. Every one is restated as a return over the
/// average span with the same surprise per √day; with one day each nothing changes.
dfct_an::SharpeEvidence dfct_evidence(const QVector<double>& excess, const QVector<int>& days,
                                      double periods_per_year) {
    const qsizetype n = excess.size();
    double sum = 0;
    double total = 0;
    for (qsizetype i = 0; i < n; ++i) {
        sum += excess.at(i);
        total += days.at(i);
    }
    if (n < 2 || !(total > 0))
        return {};
    const double daily = sum / total;
    const double span = total / n;
    QVector<double> surprise;
    surprise.reserve(n);
    for (qsizetype i = 0; i < n; ++i)
        surprise.append((excess.at(i) - days.at(i) * daily) / std::sqrt(double(days.at(i))));
    const double shift = dfct_an::mean(surprise);
    for (double& s : surprise)
        s = span * daily + std::sqrt(span) * (s - shift);
    return dfct_an::sharpe_evidence(surprise, periods_per_year / span);
}

} // namespace

// ── The benchmark ────────────────────────────────────────────────────────────

QVector<BenchmarkLeg> benchmark_legs(const QString& spec) {
    QVector<BenchmarkLeg> out;
    double total = 0;
    const QStringList parts = spec.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const QString text = part.trimmed();
        const qsizetype colon = text.lastIndexOf(QLatin1Char(':'));
        BenchmarkLeg leg;
        leg.symbol = (colon > 0 ? text.left(colon) : text).trimmed().toUpper();
        if (colon > 0) {
            bool ok = false;
            leg.share = text.mid(colon + 1).trimmed().toDouble(&ok);
            if (!ok || !std::isfinite(leg.share) || leg.share <= 0)
                return {};
        }
        if (leg.symbol.isEmpty())
            return {};
        total += leg.share;
        out.append(leg);
    }
    for (BenchmarkLeg& leg : out)
        leg.share /= total;
    return out;
}

bool is_price_index(const QString& spec) {
    // Yahoo's "^" symbols are price indices, except these, which reinvest dividends.
    static const QStringList gross{QStringLiteral("^NZ50"),   QStringLiteral("^GDAXI"),  QStringLiteral("^MDAXI"),
                                   QStringLiteral("^SDAXI"),  QStringLiteral("^TECDAX"), QStringLiteral("^BVSP"),
                                   QStringLiteral("^SP500TR")};
    static const QStringList price{QStringLiteral("XU100.IS"), QStringLiteral("TA35.TA")};
    const QVector<BenchmarkLeg> legs = benchmark_legs(spec);
    return std::any_of(legs.cbegin(), legs.cend(), [](const BenchmarkLeg& leg) {
        return leg.symbol.startsWith(QLatin1Char('^')) ? !gross.contains(leg.symbol) : price.contains(leg.symbol);
    });
}

QVector<double> benchmark_returns(const QVector<PerfObservation>& observations, const QStringList& dates,
                                  const QVector<double>& levels) {
    QVector<double> out;
    out.reserve(observations.size());
    for (const PerfObservation& o : observations)
        out.append(dfct_change(dates, levels, o.start, o.end));
    return out;
}

// ── Skill or luck ────────────────────────────────────────────────────────────

dfct_an::SharpeEvidence evidence_over_cash(const QVector<PerfObservation>& observations, double risk_free,
                                           double periods_per_year) {
    if (!(periods_per_year > 0) || !(risk_free > -1))
        return {};
    const double daily = std::pow(1 + risk_free, 1 / periods_per_year) - 1;
    QVector<double> excess;
    QVector<int> days;
    for (const PerfObservation& o : observations) {
        if (!std::isfinite(o.ret))
            continue;
        days.append(std::max(1, o.days));
        excess.append(o.ret - days.last() * daily);
    }
    return dfct_evidence(excess, days, periods_per_year);
}

dfct_an::SharpeEvidence evidence_over_benchmark(const QVector<PerfObservation>& observations,
                                                const QVector<double>& benchmark, double periods_per_year) {
    if (!(periods_per_year > 0))
        return {};
    QVector<double> excess;
    QVector<int> days;
    const qsizetype n = std::min(observations.size(), benchmark.size());
    for (qsizetype i = 0; i < n; ++i) {
        const double active =
            std::log(std::max(1 + observations.at(i).ret, kDfctNothing)) - std::log(1 + benchmark.at(i));
        if (!std::isfinite(active))
            continue;
        days.append(std::max(1, observations.at(i).days));
        excess.append(active);
    }
    return dfct_evidence(excess, days, periods_per_year);
}

// ── The falls ────────────────────────────────────────────────────────────────

FallRecord fall_record(const QVector<PerfObservation>& observations, const QStringList& dates,
                       const QVector<double>& levels, double min_depth) {
    FallRecord r;
    if (observations.size() < kPerfMinDrawdownObservations)
        return r;
    QVector<double> level{1.0};
    QVector<QDate> day{observations.first().start};
    double value = 1;
    double high = 1;
    int high_at = 0;
    for (const PerfObservation& o : observations) {
        if (!std::isfinite(o.ret))
            continue;
        // A total loss stays on the record as a fall: a level of zero would be read as a gap.
        value = std::max(value * (1 + o.ret), kDfctNothing);
        level.append(value);
        day.append(o.end);
        if (value >= high) {
            high = value;
            high_at = static_cast<int>(level.size()) - 1;
        }
    }
    r.observations = static_cast<int>(level.size()) - 1;
    r.below_high = value / high - 1;
    r.high_on = day.at(high_at);
    r.last = day.last();
    const QVector<dfct_an::DrawdownEpisode> episodes = dfct_an::drawdown_episodes(level, min_depth);
    for (const dfct_an::DrawdownEpisode& e : episodes) {
        BookFall f;
        f.high = day.at(e.peak);
        f.low = day.at(e.trough);
        if (!e.open())
            f.back = day.at(e.recovery);
        f.depth = e.depth;
        f.days_down = static_cast<int>(f.high.daysTo(f.low));
        f.days_total = static_cast<int>(f.high.daysTo(e.open() ? r.last : f.back));
        f.benchmark = dfct_change(dates, levels, f.high, f.low);
        r.falls.append(f);
    }
    std::stable_sort(r.falls.begin(), r.falls.end(),
                     [](const BookFall& a, const BookFall& b) { return a.depth < b.depth; });
    return r;
}

// ── What is worth saying ─────────────────────────────────────────────────────

QVector<DecisionFact> decision_facts(const DecisionInput& in) {
    using Kind = DecisionFact::Kind;
    QVector<DecisionFact> out;
    const auto add = [&out](Kind kind, double weight) -> DecisionFact& {
        DecisionFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };

    // The same money in the benchmark.
    const BenchmarkMirror& mirror = in.mirror;
    int side = 0; // 1 = clearly ahead in money, −1 = clearly behind
    if (mirror.valid()) {
        const MirrorPoint& end = mirror.points.last();
        const double gap = mirror.value_added();
        if (std::abs(gap) >= 0.01 * std::max(end.book, end.mirror))
            side = gap > 0 ? 1 : gap < 0 ? -1 : 0;
        DecisionFact& f = add(side > 0 ? Kind::Ahead : side < 0 ? Kind::Behind : Kind::Level, 100);
        f.a = gap;
        f.b = end.book;
        f.c = end.mirror;
        f.n = mirror.flows;
        f.from = mirror.points.first().date;
        f.to = end.date;
        if (mirror.stop != BenchmarkMirror::Stop::None) {
            DecisionFact& stop = add(Kind::ComparisonEnds, 92);
            stop.n = static_cast<int>(mirror.stop);
            stop.from = mirror.stopped_on;
        }
        // The missing dividends flatter the book: that matters most when it is ahead.
        if (is_price_index(in.benchmark))
            add(Kind::PriceIndex, side > 0 ? 88 : 30);
    }
    const bool early = in.observations < kEarlyRecord;
    if (early && in.observations > 0)
        add(Kind::EarlyDays, 95).n = in.observations;
    if (in.suspect > 0) {
        DecisionFact& f = add(Kind::Suspect, 94);
        f.n = in.suspect;
        f.from = in.suspect_on;
    }

    // Skill or luck: against the benchmark when there is one, for a rising market lifts every book.
    const bool versus = in.over_benchmark.n > 0;
    const dfct_an::SharpeEvidence& e = versus ? in.over_benchmark : in.over_cash;
    if (e.n > 0 && !early) {
        const double by_luck = 1 - e.above_zero;
        Kind kind = by_luck <= 0.05  ? Kind::LeadBeyondLuck
                    : by_luck <= 0.5 ? Kind::LeadMaybeLuck
                    : by_luck < 0.95 ? Kind::NoLead
                                     : Kind::LagBeyondLuck;
        // Money and return can only be held against each other over the same time.
        if (versus && mirror.stop == BenchmarkMirror::Stop::None) {
            if (side > 0 && e.sharpe <= -kDfctClearRatio && mirror.flows > 0)
                kind = Kind::AheadByTiming;
            else if (side < 0 && e.sharpe >= kDfctClearRatio && mirror.flows > 0)
                kind = Kind::BehindByTiming;
            else if (side < 0 && by_luck <= 0.5)
                kind = Kind::NoLead; // no better by the day, and behind in money
        }
        DecisionFact& f = add(kind, 84);
        f.a = kind == Kind::LagBeyondLuck ? e.above_zero : by_luck;
        f.b = e.years;
        f.c = e.years_needed;
        f.n = versus ? 1 : 0;
    }

    // The falls: where the book stands today, then the worst it went through.
    if (in.falls.valid()) {
        const double now = in.falls.below_high;
        const bool below = now <= kDfctNotable;
        if (below) {
            QVector<double> took;
            for (const BookFall& past : in.falls.falls) {
                if (!past.open() && past.depth <= now)
                    took.append(past.days_total);
            }
            DecisionFact& f = add(Kind::BelowHigh, 60 + std::min(25.0, -100 * now));
            f.a = now;
            f.b = in.falls.needed();
            f.c = dfct_an::median(took);
            f.n = static_cast<int>(took.size());
            f.from = in.falls.high_on;
        } else if (now >= kDfctRoundFall) {
            add(Kind::AtHigh, 18).from = in.falls.high_on;
        }
        if (!in.falls.falls.isEmpty()) {
            const BookFall& worst = in.falls.falls.first();
            if (worst.depth <= kDfctNotable && !(worst.open() && below)) {
                DecisionFact& f = add(Kind::DeepestFall, 50);
                f.a = worst.depth;
                f.b = worst.benchmark;
                f.n = worst.open() ? -1 : worst.days_total;
                f.from = worst.high;
                f.to = worst.low;
            }
        }
    }

    // Where the risk sits.
    if (!in.trims.isEmpty()) {
        const TrimEffect& first = in.trims.first();
        if (first.intensity() >= 1.25 && first.risk_share - first.weight >= 0.03) {
            DecisionFact& f = add(Kind::TrimFirst, 62 + std::min(20.0, 50 * (first.risk_share - first.weight)));
            f.name = first.symbol;
            f.a = first.weight;
            f.b = first.risk_share;
            f.c = first.into_others;
        } else {
            add(Kind::EvenRisk, 16).n = static_cast<int>(in.trims.size());
        }
        const auto hedge =
            std::min_element(in.trims.cbegin(), in.trims.cend(),
                             [](const TrimEffect& a, const TrimEffect& b) { return a.risk_share < b.risk_share; });
        if (hedge->risk_share <= -0.005) {
            DecisionFact& f = add(Kind::Hedge, 34);
            f.name = hedge->symbol;
            f.a = hedge->weight;
            f.b = hedge->risk_share;
        }
        if (in.coverage < 0.9)
            add(Kind::RiskCoverage, 40).a = in.coverage;
    }

    // Closed positions.
    const SaleRecord& s = in.sales;
    const int decided = s.wins + s.losses; // a sale at cost neither won nor lost
    if (s.count() > 0 && decided < kHabitSales) {
        add(Kind::FewSales, 28).n = s.count();
    } else if (decided >= kHabitSales) {
        if (s.losses == 0 || s.wins == 0) {
            add(s.losses == 0 ? Kind::AllWon : Kind::AllLost, 54).n = decided;
        } else {
            const double rate = double(s.wins) / decided;
            const bool enough = rate >= s.break_even_rate();
            DecisionFact& f = add(enough ? Kind::WinnersSuffice : Kind::WinnersFallShort, enough ? 52 : 68);
            f.a = rate;
            f.b = s.break_even_rate();
            f.n = s.wins;
            f.m = decided;
        }
        const bool winners_longer =
            s.wins >= 5 && s.losses >= 5 && s.median_days_won > 1.5 * s.median_days_lost && s.median_days_won > 5;
        if (s.holds_losers_longer() || winners_longer) {
            DecisionFact& f =
                add(winners_longer ? Kind::WinnersKeptLonger : Kind::LosersKeptLonger, winners_longer ? 36 : 72);
            f.a = s.median_days_lost;
            f.b = s.median_days_won;
            f.n = s.losses;
            f.m = s.wins;
        }
        const auto best = std::max_element(s.sales.cbegin(), s.sales.cend(),
                                           [](const ClosedSale& a, const ClosedSale& b) { return a.gain < b.gain; });
        if (s.net > 0 && s.net - best->gain <= 0) {
            DecisionFact& f = add(Kind::OneSale, 64);
            f.name = best->symbol;
            f.a = best->gain;
            f.b = s.net;
        }
    }
    if (s.unknown > 0)
        add(Kind::SalesLeftOut, 25).n = s.unknown;

    std::stable_sort(out.begin(), out.end(),
                     [](const DecisionFact& a, const DecisionFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::portfolio
