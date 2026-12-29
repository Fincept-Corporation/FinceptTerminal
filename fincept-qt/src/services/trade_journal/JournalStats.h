#pragma once
// JournalStats — which trades are looked at, and what they add up to.
//
// A trade counts on the day it was closed. Open trades and trades without a result (an entry the
// journal never saw, a contract whose size is not known) are never part of a figure; callers say how
// many there are. Amounts in different currencies are never added: every function here takes trades
// of ONE currency, except filter(), currencies() and count_left_out().
//
// Pure (Qt Core); covered by tests/tst_journal_stats.cpp.

#include "services/trade_journal/JournalTypes.h"

#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services::journal {

// ── Which trades ─────────────────────────────────────────────────────────────

enum class Period { Today, Week, Month, Quarter, FinancialYear, Year, All, Custom };

/// The first and last day of the period `today` is in; invalid dates = no limit. A week starts on
/// Monday. The financial year is India's, April to March.
QPair<QDate, QDate> period_days(Period period, const QDate& today);

struct Filter {
    Period period = Period::All;
    QDate from; ///< Period::Custom
    QDate to;
    qint64 now_ms = 0; ///< tells what "today" is on each exchange's clock
    QString text;      ///< every word must be in the symbol, the setup or a tag ("#breakout")
    QString currency;  ///< empty = every one
};

/// Closed trades by the day they were closed; an open one belongs to every period since its entry.
QVector<Trade> filter(const QVector<Trade>& trades, const Filter& by);

/// The currencies there are, the one with the most trades first.
QStringList currencies(const QVector<Trade>& trades);

struct LeftOut {
    int open = 0;
    double open_booked = 0; ///< net result booked so far on the open ones
    int entry_missing = 0;
    int size_unknown = 0;
};
LeftOut count_left_out(const QVector<Trade>& trades);

// ── What they add up to ──────────────────────────────────────────────────────

/// With fewer trades than this a percentage says more about luck than about the trader.
inline constexpr int kFewTrades = 20;

struct Stats {
    int trades = 0;
    int wins = 0; ///< net result above zero
    int losses = 0;
    double gross = 0;
    double charges = 0;
    double net = 0;
    double won = 0;  ///< net results of the winners added up
    double lost = 0; ///< of the losers, below zero
    double largest_win = 0;
    double largest_loss = 0;
    int losing_run = 0; ///< most losses in a row, by the time they were closed
    /// The deepest fall of the running net result from its highest point (which is at least zero).
    double drawdown = 0; ///< zero or below
    qint64 drawdown_from_ms = 0;
    qint64 drawdown_to_ms = 0;
    double held_ms = 0; ///< added up over `held_known` trades
    int held_known = 0;
    double r_total = 0; ///< over `r_known` trades with a planned stop
    int r_known = 0;
    bool charges_estimated = false;
    int charges_missing = 0; ///< trades with a fill whose costs are not known

    bool few() const { return trades < kFewTrades; }
    double win_rate() const { return trades > 0 ? double(wins) / trades : kNoValue; } ///< 0..1
    double average_win() const { return wins > 0 ? won / wins : kNoValue; }
    double average_loss() const { return losses > 0 ? lost / losses : kNoValue; }
    double expectancy() const { return trades > 0 ? net / trades : kNoValue; }
    double profit_factor() const { return lost < 0 ? won / -lost : kNoValue; }
    double average_held_ms() const { return held_known > 0 ? held_ms / held_known : kNoValue; }
    double average_r() const { return r_known > 0 ? r_total / r_known : kNoValue; }
};

Stats statistics(const QVector<Trade>& trades);

enum class GroupBy { Setup, Symbol, Side, Weekday, Hour, Product, Account, Month };

struct Group {
    /// Setup: its name, "" = none. Symbol: what contracts are on, else the symbol. Side: "long" /
    /// "short". Weekday: "1" (Monday) .. "7", of the close. Hour: "09" of the entry on the exchange's
    /// clock, "" = not known. Product: product_type_str(), "" = none. Account: its id. Month: "2026-12"
    /// of the close.
    QString key;
    Stats stats;
};
/// Days, hours and months in their order, everything else by net result, best first.
QVector<Group> group_by(const QVector<Trade>& trades, GroupBy what);
QString group_key(const Trade& trade, GroupBy what);

struct CurvePoint {
    qint64 time_ms = 0;
    double net = 0;      ///< running
    double gross = 0;    ///< running, before charges
    double drawdown = 0; ///< zero or below
};
/// One point per closed trade, in the order they were closed.
QVector<CurvePoint> curve(const QVector<Trade>& trades);

struct DayResult {
    double net = 0;
    int trades = 0;
    int wins = 0;
};
QMap<QDate, DayResult> by_day(const QVector<Trade>& trades);

} // namespace fincept::services::journal
