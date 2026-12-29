#pragma once
// InstrumentListAge — is a stored broker instrument list still the current one?
// Header-only, Qt Core only; covered by tests/tst_broker_listing.cpp.

#include <QDateTime>
#include <QTime>
#include <QTimeZone>

namespace fincept::trading {

/// Brokers have the day's list out by 08:30 in India on every trading day: new listings and
/// weekly options, changed lot sizes. True when one newer than `stored_utc` should be out by
/// `now_utc`.
inline bool instrument_list_outdated(const QDateTime& stored_utc, const QDateTime& now_utc) {
    if (!stored_utc.isValid())
        return true;
    QDateTime published(now_utc.toUTC().date(), QTime(3, 0), QTimeZone::UTC); // 08:30 IST
    if (published > now_utc)
        published = published.addDays(-1);
    while (published.date().dayOfWeek() > Qt::Friday)
        published = published.addDays(-1);
    return stored_utc < published;
}

} // namespace fincept::trading
