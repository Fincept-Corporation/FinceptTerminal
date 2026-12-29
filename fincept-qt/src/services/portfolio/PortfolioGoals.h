// src/services/portfolio/PortfolioGoals.h
//
// Savings goals: an amount to have on a date. What is stored is the date, so the time left shrinks
// by itself, and the return the goal was planned with, so its projection does not move with other
// inputs. Pure logic (Qt Core only, no clock), tested by tests/tst_portfolio_goals.cpp.
#pragma once

#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::portfolio {

struct SavingsGoal {
    QString name;
    double target = 0;
    QDate due;
    double monthly = 0;                  ///< paid in at the end of every month
    double alloc_pct = 0;                ///< % of the portfolio earmarked for it
    std::optional<double> annual_return; ///< percent; nullopt: saved before goals kept theirs
};

/// Monthly rate that compounds to the effective `annual` rate over twelve months (annual / 12
/// would overstate it: 8 % becomes 8.30 % a year).
inline double monthly_rate_for(double annual) {
    return std::pow(1.0 + std::max(annual, -0.99), 1.0 / 12.0) - 1.0;
}

/// Future value of 1 per period for `n` periods at rate `r` (end-of-period deposits), negative
/// rates included.
inline double annuity_factor(double r, int n) {
    if (n <= 0)
        return 0.0;
    return std::abs(r) > 1e-12 ? (std::pow(1.0 + r, n) - 1.0) / r : static_cast<double>(n);
}

/// Whole months from `from` to `to`; 0 when `to` is not later.
inline int months_between(const QDate& from, const QDate& to) {
    if (!from.isValid() || !to.isValid() || to <= from)
        return 0;
    int n = (to.year() - from.year()) * 12 + to.month() - from.month();
    if (from.addMonths(n) > to)
        --n;
    return n;
}

struct GoalProjection {
    int months = 0;                         ///< left until the date
    double start = 0;                       ///< the earmarked part of the portfolio
    double projected = 0;                   ///< on the date, with the monthly savings
    std::optional<double> required_monthly; ///< to reach the target on the date; nullopt: no month left
    double funded_pct = 0;                  ///< start / target
    double projected_pct = 0;               ///< projected / target
};

inline GoalProjection project_goal(const SavingsGoal& g, double portfolio_value, double annual_return_pct,
                                   const QDate& today) {
    GoalProjection p;
    p.months = months_between(today, g.due);
    p.start = std::isfinite(portfolio_value) ? portfolio_value * g.alloc_pct / 100.0 : 0.0;
    const double rate = monthly_rate_for(annual_return_pct / 100.0);
    const double grown = p.start * std::pow(1.0 + rate, p.months), per_month = annuity_factor(rate, p.months);
    p.projected = grown + g.monthly * per_month;
    if (p.months > 0)
        p.required_monthly = std::max(0.0, g.target - grown) / per_month;
    if (g.target > 1e-6) {
        p.funded_pct = p.start / g.target * 100.0;
        p.projected_pct = p.projected / g.target * 100.0;
    }
    return p;
}

// ── Storage ──────────────────────────────────────────────────────────────────

inline QString goals_to_json(const QVector<SavingsGoal>& goals, const QDate& today) {
    QJsonArray out;
    for (const auto& g : goals) {
        QJsonObject o{{"name", g.name},
                      {"target", g.target},
                      {"due", g.due.toString(Qt::ISODate)},
                      // For earlier versions, which know only this.
                      {"years", std::max(1, (months_between(today, g.due) + 6) / 12)},
                      {"monthly", g.monthly},
                      {"alloc", g.alloc_pct}};
        if (g.annual_return)
            o["return"] = *g.annual_return;
        out.append(o);
    }
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

/// `saved_on`: when `json` was written. Earlier versions stored only the number of years, which
/// counts from then. `dated`: set when such goals got their date and should be stored again.
inline QVector<SavingsGoal> goals_from_json(const QString& json, const QDate& saved_on, bool* dated = nullptr) {
    QVector<SavingsGoal> out;
    if (dated)
        *dated = false;
    for (const auto& v : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QJsonObject o = v.toObject();
        SavingsGoal g;
        g.name = o["name"].toString();
        g.target = o["target"].toDouble();
        g.monthly = o["monthly"].toDouble();
        g.alloc_pct = o["alloc"].toDouble();
        if (o["return"].isDouble())
            g.annual_return = o["return"].toDouble();
        g.due = QDate::fromString(o["due"].toString(), Qt::ISODate);
        if (!g.due.isValid()) {
            g.due = saved_on.addYears(o["years"].toInt());
            if (dated)
                *dated = true;
        }
        out.append(g);
    }
    return out;
}

} // namespace fincept::portfolio
