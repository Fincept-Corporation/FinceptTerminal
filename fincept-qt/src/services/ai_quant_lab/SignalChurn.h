// src/services/ai_quant_lab/SignalChurn.h
//
// How much a ranking signal churns: how many of its best names are still among the best a day or a
// week later, what trading that costs, and where every name stood on every day.
//
// From the scores a prediction run returns. Pure (Qt Core only), unit-tested by
// tests/tst_signal_churn.cpp. Shares and costs are fractions, NaN = not known.
#pragma once

#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::quant {

inline constexpr double kNoChurn = std::numeric_limits<double>::quiet_NaN();
/// What a purchase or a sale is taken to cost, as a share of its value (0.10 %): a rule of thumb.
inline constexpr double kTradeCost = 0.001;
inline constexpr int kTradingDays = 252;

struct SignalScore {
    QDate date{};
    QString name{};
    double score = kNoChurn;
};

/// One name through the days.
struct NameHistory {
    QString name{};
    QVector<double> place; ///< per date: 1 = best of that day, 0 = last; NaN = no score that day
    int days_in = 0;       ///< days in the top group
};

/// The top group seen again `days` dates later.
struct GroupAfter {
    int days = 0;
    int samples = 0;        ///< pairs of dates compared
    double kept = kNoChurn; ///< share of its names that are still (or again) in it
    /// Cost of a year when the group is only brought up to date every `days` dates: what left is sold
    /// and replaced, at kTradeCost each way, all names in equal parts.
    double yearly_cost = kNoChurn;
};

struct SignalChurn {
    QVector<QDate> dates;         ///< those with a ranking
    int names = 0;                ///< scored at least once
    int top = 0;                  ///< size of the top group
    double by_chance = kNoChurn;  ///< share a ranking at random keeps
    double stay = kNoChurn;       ///< dates a name stays in the group on average; infinite = nobody left
    QVector<GroupAfter> after;    ///< 1, 2, 5, 10 and 20 dates, as far as the record goes
    QVector<NameHistory> history; ///< most days in the top group first
    QStringList entered;          ///< on the last date, best first
    QStringList left;
    int flat_dates = 0; ///< dates left out: every name had the same score, so there is no order

    bool valid() const { return !after.isEmpty(); }
    double kept() const { return valid() ? after.first().kept : kNoChurn; } ///< from one date to the next
};
/// `top` = 0 takes a fifth of the names, at least one. `cut`: the list is the end of a longer one, so
/// its first date may be incomplete and is left out. Needs three names and three dates.
SignalChurn signal_churn(const QVector<SignalScore>& scores, bool cut = false, int top = 0);

/// A fact about the signal, ready to be put into words. `weight` orders them, highest first.
struct ChurnFact {
    enum class Kind {
        Keeps,    ///< a = share kept from one date to the next, b = by chance, c = dates a name stays
        Lottery,  ///< same: no better than chance
        Unclear,  ///< same figures; no more than chance explains, on too few dates to call it a lottery
        Frozen,   ///< same: 98 % and more
        Costs,    ///< a = yearly cost when traded every date, b = the same every c dates, where that saves something
        Entered,  ///< names = new in the group on the last date, more = those that left
        Regulars, ///< names in the group on at least nine of ten dates, n = dates
        NoOrder,  ///< n dates without an order
    };
    Kind kind = Kind::Keeps;
    double weight = 0;
    double a = kNoChurn;
    double b = kNoChurn;
    double c = kNoChurn;
    int n = 0;
    QStringList names{};
    QStringList more{};
};
QVector<ChurnFact> churn_facts(const SignalChurn& s);

} // namespace fincept::services::quant
