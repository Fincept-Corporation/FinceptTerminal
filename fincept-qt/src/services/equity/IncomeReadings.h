// src/services/equity/IncomeReadings.h
//
// What an income statement allows to be said where the line a ratio wants is missing. Yahoo names no
// total revenue for banks, only an operating revenue that leaves one-off gains out (JPMorgan 2024: 169.4
// of the 177.6 billion it reported). A bank's running costs come as lines without a total, as a total
// without its lines, or in part only. A provision for credit losses is seldom named, and then its sign
// says nothing sure. Pure (Qt Core); unit-tested in tests/tst_income_readings.cpp.
#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace fincept::services::equity::income {

inline constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

namespace detail {

/// The first of these lines the statement has.
inline double line(const QJsonObject& statement, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        const QJsonValue v = statement.value(QLatin1String(name));
        if (v.isDouble() && std::isfinite(v.toDouble()))
            return v.toDouble();
    }
    return kUnknown;
}

inline double or_zero(double v) {
    return std::isfinite(v) ? v : 0.0;
}

} // namespace detail

enum class RevenueKind {
    Missing,
    Total,
    Operating, ///< without one-off gains
    Parts,     ///< net interest income and non-interest income, added up here
};

struct Revenue {
    double amount = kUnknown;
    RevenueKind kind = RevenueKind::Missing;
};

inline Revenue revenue(const QJsonObject& statement) {
    if (const double v = detail::line(statement, {"Total Revenue"}); std::isfinite(v))
        return {v, RevenueKind::Total};
    if (const double v = detail::line(statement, {"Operating Revenue"}); std::isfinite(v))
        return {v, RevenueKind::Operating};
    const double parts =
        detail::line(statement, {"Net Interest Income"}) + detail::line(statement, {"Non Interest Income"});
    return std::isfinite(parts) ? Revenue{parts, RevenueKind::Parts} : Revenue{};
}

/// What running a bank costs, without interest and credit losses. Unknown when only some of the lines are
/// there: HSBC names its administration (12.0 billion) and a total (33.1), but no staff costs, and the
/// administration alone made it the most efficient bank there is.
inline double bank_costs(const QJsonObject& statement) {
    using detail::line;
    using detail::or_zero;
    if (const double total = line(statement, {"Non Interest Expense"}); std::isfinite(total))
        return total;
    const double admin = line(statement, {"Selling General And Administration"});
    const double premises = line(statement, {"Occupancy And Equipment"});
    const double outside = line(statement, {"Professional Expense And Contract Services Expense"});
    const double other = line(statement, {"Other Non Interest Expense"});
    const double lines = or_zero(admin) + or_zero(premises) + or_zero(outside) + or_zero(other);
    if (const double total = line(statement, {"Operating Expense"}); std::isfinite(total) && total >= lines) {
        // One that leaves clearly less than the pretax income holds more than the running costs.
        const double earned = revenue(statement).amount;
        if (!(total > earned * 1.1 - line(statement, {"Pretax Income"})))
            return total;
    }
    // Without a total the lines will do when they are those of a bank; the staff is in the administration then.
    const bool by_line = std::isfinite(premises) || std::isfinite(outside) || std::isfinite(other) ||
                         std::isfinite(line(statement, {"Salaries And Wages"}));
    return std::isfinite(admin) && by_line ? lines : kUnknown;
}

struct CreditLosses {
    double cost = kUnknown; ///< > 0 charged, < 0 released; unknown = not filed, or not clear which
    bool filed = false;
};

/// Whether a filed provision was charged or released is read from the statement itself: between revenue,
/// running costs and pretax income that much is missing, or too much is there. One-off items can be in the
/// costs already (Bank of America 2023) or beside them (JPMorgan 2024), so either will do. Not clear when
/// neither direction explains the difference, or both do.
inline CreditLosses credit_losses(const QJsonObject& statement) {
    CreditLosses out;
    const double amount =
        std::fabs(detail::line(statement, {"Credit Losses Provision", "Provision For Doubtful Accounts"}));
    out.filed = std::isfinite(amount);
    if (!out.filed)
        return out;
    if (amount == 0.0) {
        out.cost = 0.0;
        return out;
    }
    const double missing =
        revenue(statement).amount - bank_costs(statement) - detail::line(statement, {"Pretax Income"});
    const double one_off = detail::or_zero(detail::line(statement, {"Special Income Charges"}));
    const auto explains = [&](double cost) { // an unknown difference explains nothing
        return std::min(std::fabs(missing - cost), std::fabs(missing + one_off - cost)) <= amount / 2.0;
    };
    const bool charged = explains(amount), released = explains(-amount);
    if (charged != released)
        out.cost = charged ? amount : -amount;
    return out;
}

} // namespace fincept::services::equity::income
