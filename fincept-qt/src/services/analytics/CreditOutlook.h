#pragma once
// CreditOutlook — how long a credit balance lasts at the pace of the past weeks, and what is left when
// it expires.
//
// Pure (Qt Core only), unit-tested by tests/tst_credit_outlook.cpp.

#include <QDate>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::analytics {

struct CreditDay {
    QDate day{};
    double credits = 0;
};

struct CreditUse {
    QString name{};
    double credits = 0;
};

struct CreditOutlook {
    int days = 0;      ///< the pace rests on these: from the first day with use, at most the window, to today
    int used_days = 0; ///< with any use
    double total = 0;
    double per_day = std::numeric_limits<double>::quiet_NaN(); ///< days without use included; NaN = too little to say
    double days_left = std::numeric_limits<double>::quiet_NaN();
    double week_per_day = std::numeric_limits<double>::quiet_NaN(); ///< of the last seven days
    double week_days_left = std::numeric_limits<double>::quiet_NaN();
    int days_to_expiry = -1;                                    ///< -1 = none known, or past
    double expiring = std::numeric_limits<double>::quiet_NaN(); ///< left on the day of expiry at this pace
    CreditDay busiest{};
    double busiest_share = std::numeric_limits<double>::quiet_NaN();
    CreditUse largest{};
    double largest_share = std::numeric_limits<double>::quiet_NaN(); ///< of what the services add up to
};

/// Days needed before a pace is one.
constexpr int kMinPaceDays = 5;

/// `used`: one entry per day with use, in any order. `expires` may be invalid.
CreditOutlook credit_outlook(const QVector<CreditDay>& used, int window_days, double balance, const QDate& today,
                             const QDate& expires, const QVector<CreditUse>& services);

} // namespace fincept::services::analytics
