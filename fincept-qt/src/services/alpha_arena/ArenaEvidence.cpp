#include "services/alpha_arena/ArenaEvidence.h"

#include "services/analytics/SeriesStats.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace fincept::arena {

namespace {

namespace sst = fincept::services::analytics;

/// Rounds are joined into at most this many stretches. A round's prices and its settlement lie up to a
/// minute apart, which blurs a single round but not a longer stretch.
constexpr int kAevStretches = 60;

} // namespace

RoundMarket round_market(int seq, qint64 ts, const QString& snapshot_json) {
    RoundMarket r;
    r.seq = seq;
    r.ts = ts;
    const QJsonObject coins = QJsonDocument::fromJson(snapshot_json.toUtf8()).object();
    for (auto it = coins.begin(); it != coins.end(); ++it) {
        const QJsonObject c = it.value().toObject();
        const double mid = c.value(QStringLiteral("mid")).toDouble();
        if (!(mid > 0))
            continue;
        r.mid.insert(it.key(), mid);
        r.funding.insert(it.key(), c.value(QStringLiteral("funding")).toDouble());
    }
    return r;
}

HoldingCurve holding_curve(const QVector<RoundMarket>& rounds, const QStringList& coins, double capital,
                           const ArenaCosts& costs, qint64 max_gap_ms) {
    HoldingCurve h;
    if (coins.isEmpty() || !(capital > 0))
        return h;
    qsizetype first = 0;
    while (first < rounds.size() && !std::all_of(coins.cbegin(), coins.cend(), [&](const QString& c) {
               return rounds.at(first).mid.value(c, 0.0) > 0;
           }))
        ++first;
    if (first == rounds.size())
        return h;
    h.coins = coins;
    // What is left after the fee buys equal parts, at a price worse by the slippage.
    const double spent = capital / (1 + costs.taker_fee);
    QVector<double> qty;
    QVector<double> last;
    double worth = 0;
    for (const QString& c : coins) {
        const double mid = rounds.at(first).mid.value(c);
        qty.append(spent / double(coins.size()) / (mid * (1 + costs.slippage)));
        last.append(mid);
        worth += qty.last() * mid;
    }
    h.entry_cost = capital - worth;
    for (qsizetype i = first; i < rounds.size(); ++i) {
        const RoundMarket& r = rounds.at(i);
        const qint64 gap = i > first ? r.ts - rounds.at(i - 1).ts : 0;
        const double hours = gap > 0 && gap <= max_gap_ms ? double(gap) / 3'600'000.0 : 0;
        double equity = 0;
        for (qsizetype c = 0; c < coins.size(); ++c) {
            const double mid = r.mid.value(coins.at(c), 0.0);
            if (mid > 0)
                last[c] = mid;
            h.funding += r.funding.value(coins.at(c), 0.0) * qty.at(c) * last.at(c) * hours;
            equity += qty.at(c) * last.at(c);
        }
        h.seq.append(r.seq);
        h.ts.append(r.ts);
        h.equity.append(equity - h.funding);
    }
    return h;
}

AgainstHolding against_holding(const ArenaTrack& track, const HoldingCurve& holding, double capital) {
    AgainstHolding a;
    a.id = track.id;
    a.name = track.name;
    a.color_hex = track.color_hex;
    a.orders = track.orders;
    if (!(capital > 0))
        return a;
    a.fees = track.fees / capital * 100;
    a.turnover = track.traded / capital;

    // Both in percent of the capital, at the rounds both have.
    QVector<double> model;
    QVector<double> hold;
    qsizetype j = 0;
    const qsizetype n = std::min(track.seq.size(), track.equity.size());
    for (qsizetype i = 0; i < n; ++i) {
        while (j < holding.seq.size() && holding.seq.at(j) < track.seq.at(i))
            ++j;
        if (j == holding.seq.size())
            break;
        if (holding.seq.at(j) != track.seq.at(i) || !std::isfinite(track.equity.at(i)))
            continue;
        model.append((track.equity.at(i) / capital - 1) * 100);
        hold.append((holding.equity.at(j) / capital - 1) * 100);
        a.ts.append(holding.ts.at(j));
        a.lead_curve.append(model.last() - hold.last());
    }
    a.rounds = static_cast<int>(model.size());
    if (a.rounds == 0)
        return a;
    a.result = model.last();
    a.holding = hold.last();
    a.lead = a.result - a.holding;

    // Changes from stretch to stretch; both start from the untouched capital.
    const int step = std::max(1, (a.rounds + kAevStretches - 1) / kAevStretches);
    QVector<double> dm;
    QVector<double> dh;
    QVector<double> dl;
    double m0 = 0;
    double h0 = 0;
    // Counted from the end, so that the last stretch is a whole one.
    for (int i = (a.rounds - 1) % step; i < a.rounds; i += step) {
        dm.append(model.at(i) - m0);
        dh.append(hold.at(i) - h0);
        dl.append(dm.last() - dh.last());
        m0 = model.at(i);
        h0 = hold.at(i);
    }
    const sst::SharpeEvidence lead = sst::sharpe_evidence(dl, 1.0);
    if (lead.n > 0) {
        a.error = sst::stdev(dl) * std::sqrt(double(dl.size()));
        a.luck = 1 - lead.above_zero;
    }
    const sst::LineFit fit = sst::line_fit(dh, dm);
    if (fit.n >= 20) {
        a.beta = fit.slope;
        a.r2 = fit.r2;
    }
    QVector<double> own;
    for (qsizetype i = 1; i < model.size(); ++i)
        own.append((100 + model.at(i)) / (100 + model.at(i - 1)) - 1);
    const sst::SharpeEvidence s = sst::sharpe_evidence(own, 1.0);
    a.sharpe = s.sharpe;
    a.sharpe_error = s.error;
    return a;
}

double luck_limit(int models) {
    return 0.05 / std::max(1, models);
}

QVector<ArenaFact> arena_facts(const QVector<AgainstHolding>& models) {
    using Kind = ArenaFact::Kind;
    QVector<ArenaFact> out;
    const auto say = [&out](Kind kind, double weight, const QString& name, double a, double b, int n, int m) {
        out.append(ArenaFact{kind, weight, name, a, b, n, m});
    };
    int measured = 0;
    int ahead = 0;
    int rounds = 0;
    const AgainstHolding* best = nullptr;
    const AgainstHolding* worst = nullptr;
    const AgainstHolding* dearest = nullptr;
    for (const AgainstHolding& a : models) {
        if (!std::isfinite(a.lead))
            continue;
        ++measured;
        ahead += a.lead > 0 ? 1 : 0;
        rounds = std::max(rounds, a.rounds);
        if (std::isfinite(a.luck) && (!best || a.luck < best->luck))
            best = &a;
        if (std::isfinite(a.luck) && (!worst || a.luck > worst->luck))
            worst = &a;
        if (!dearest || a.fees > dearest->fees)
            dearest = &a;
    }
    if (measured == 0)
        return out;
    say(Kind::Ahead, 10, QString(), kArenaUnknown, kArenaUnknown, ahead, measured);
    if (!best) {
        say(Kind::TooEarly, 9, QString(), kArenaUnknown, kArenaUnknown, rounds, measured);
    } else {
        const double limit = luck_limit(measured);
        say(best->luck <= limit ? Kind::BeyondLuck : Kind::NoneBeyond, 9, best->name, best->lead, best->luck, 0,
            measured);
        if (worst != best && 1 - worst->luck <= limit)
            say(Kind::WorseForSure, 7, worst->name, worst->lead, 1 - worst->luck, 0, measured);
    }
    if (dearest->fees >= 1)
        say(Kind::FeesHeavy, 6 + std::min(2.5, dearest->fees / 10), dearest->name, dearest->fees, dearest->turnover, 0,
            0);
    // The model that looks most like the coins themselves: its result is their result.
    const AgainstHolding* like = nullptr;
    for (const AgainstHolding& a : models) {
        if (a.r2 >= 0.6 && a.beta > 0 && (!like || a.r2 > like->r2))
            like = &a;
    }
    if (like)
        say(Kind::MostlyMarket, 5, like->name, like->beta, like->r2, 0, 0);
    std::stable_sort(out.begin(), out.end(),
                     [](const ArenaFact& x, const ArenaFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::arena
