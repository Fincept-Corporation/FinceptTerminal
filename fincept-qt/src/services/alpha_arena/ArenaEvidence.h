#pragma once
// ArenaEvidence.h — did a model do better than simply holding the competition's coins? The same
// capital, bought in equal parts at the first round and left alone, with the costs and the funding
// the paper exchange charges the models.
//
// Pure (Qt Core): tested in tests/tst_arena_evidence.cpp. Units: money in USD; results, leads, errors
// and fees in PERCENT of the starting capital, turnover in multiples of it; probabilities 0..1;
// rates as fractions; times epoch ms; NaN = not known. One round, one value: the series are joined by
// the round's number.

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::arena {

inline constexpr double kArenaUnknown = std::numeric_limits<double>::quiet_NaN();

/// The market of one round, as the round stored it.
struct RoundMarket {
    int seq = 0;
    qint64 ts = 0;
    QHash<QString, double> mid;
    QHash<QString, double> funding; ///< per hour; longs pay a positive one
};
/// From arena_rounds.market_snapshot_json; without prices when the round failed.
RoundMarket round_market(int seq, qint64 ts, const QString& snapshot_json);

/// What the models are charged (PaperExchange.h).
struct ArenaCosts {
    double taker_fee = 0;
    double slippage = 0;
};

struct HoldingCurve {
    QStringList coins; ///< bought; empty = no round has a price for all of them yet
    QVector<int> seq;  ///< from the round of the purchase on
    QVector<qint64> ts;
    QVector<double> equity; ///< at the mid prices, as the models' accounts
    double entry_cost = 0;  ///< fee and slippage of the purchase
    double funding = 0;     ///< paid since; negative = received
};
/// Equal parts of `coins` for the whole `capital`, unlevered. A round without a price for a coin keeps
/// its last one. Funding runs between rounds up to `max_gap_ms` apart: a competition that was
/// paused charged the models nothing either.
HoldingCurve holding_curve(const QVector<RoundMarket>& rounds, const QStringList& coins, double capital,
                           const ArenaCosts& costs, qint64 max_gap_ms);

/// One model's record.
struct ArenaTrack {
    QString id{};
    QString name{};
    QString color_hex{};
    QVector<int> seq; ///< settled rounds, ascending
    QVector<double> equity;
    double fees = 0;   ///< paid, USD
    double traded = 0; ///< sum of the order values, USD
    int orders = 0;    ///< filled
};

struct AgainstHolding {
    QString id{};
    QString name{};
    QString color_hex{};
    int rounds = 0; ///< that both have
    double result = kArenaUnknown;
    double holding = kArenaUnknown; ///< over the same rounds
    double lead = kArenaUnknown;    ///< result − holding, percentage points
    /// Standard error of the lead: how much of it the ups and downs from one stretch of rounds to the
    /// next produce by themselves. From 20 stretches on.
    double error = kArenaUnknown;
    /// How often luck alone gives a lead this large when the model is in truth no better than holding,
    /// 0..1. It is not the chance that the model is better.
    double luck = kArenaUnknown;
    /// Its moves per 1 % move of the coins, and the share of its movement they explain.
    double beta = kArenaUnknown;
    double r2 = kArenaUnknown;
    double sharpe = kArenaUnknown; ///< per round, of its own results
    double sharpe_error = kArenaUnknown;
    double fees = 0;     ///< percent of the capital
    double turnover = 0; ///< multiples of the capital
    int orders = 0;
    QVector<qint64> ts; ///< of the lead's curve
    QVector<double> lead_curve;
};
AgainstHolding against_holding(const ArenaTrack& track, const HoldingCurve& holding, double capital);

struct ArenaFact {
    enum class Kind {
        TooEarly,     ///< n rounds, 20 needed
        Ahead,        ///< n of m models ahead of holding
        BeyondLuck,   ///< name; a = lead, b = luck
        NoneBeyond,   ///< name of the closest one; a = lead, b = luck; m models
        WorseForSure, ///< name; a = lead, b = how often bad luck alone does that
        FeesHeavy,    ///< name; a = fees percent, b = turnover
        MostlyMarket, ///< name; a = beta, b = r²
    };
    Kind kind = Kind::TooEarly;
    double weight = 0;
    QString name{};
    double a = kArenaUnknown;
    double b = kArenaUnknown;
    int n = 0;
    int m = 0;
};
/// `luck` must be below this for a lead to count as more than luck. With several models one looks
/// good by luck alone, so the limit falls with their number: 0.05 for one, 0.01 for five.
double luck_limit(int models);
/// Heaviest first.
QVector<ArenaFact> arena_facts(const QVector<AgainstHolding>& models);

} // namespace fincept::arena
