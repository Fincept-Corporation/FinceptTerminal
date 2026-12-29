#pragma once
// ScreenWatchRules — what changed in a watched screen, and when it is to be run again.
//
// Pure (Qt Core + MarketSessions), so tests/tst_screen_watch_rules.cpp runs it against a clock of
// its own.

#include "core/market/MarketSessions.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>

namespace fincept::services::screen_watch {

// ── Matches ──────────────────────────────────────────────────────────────────

struct Match {
    QString symbol;
    QString name;
};
using Matches = QVector<Match>;

inline QString to_json(const Matches& matches) {
    QJsonArray a;
    for (const Match& m : matches)
        a.append(QJsonArray{m.symbol, m.name});
    return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
}

inline Matches from_json(const QString& json) {
    Matches out;
    for (const QJsonValue& v : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QJsonArray pair = v.toArray();
        if (const QString symbol = pair.at(0).toString(); !symbol.isEmpty())
            out.append({symbol, pair.at(1).toString()});
    }
    return out;
}

struct Change {
    Matches added;   ///< in the order of the screen
    Matches dropped; ///< in the order they had
    bool any() const { return !added.isEmpty() || !dropped.isEmpty(); }
};

inline Change compare(const Matches& before, const Matches& after) {
    const auto missing_from = [](const Matches& list, const Matches& other) {
        QSet<QString> known;
        for (const Match& m : other)
            known.insert(m.symbol);
        Matches out;
        for (const Match& m : list)
            if (!known.contains(m.symbol))
                out.append(m);
        return out;
    };
    return {missing_from(after, before), missing_from(before, after)};
}

// ── Schedule ─────────────────────────────────────────────────────────────────

enum class Mode { Off, Daily, Hours };

struct Schedule {
    Mode mode = Mode::Off;
    int hours = 0; ///< Mode::Hours

    bool operator==(const Schedule& o) const { return mode == o.mode && (mode != Mode::Hours || hours == o.hours); }
};

inline QString mode_key(Mode m) {
    return m == Mode::Daily   ? QStringLiteral("daily")
           : m == Mode::Hours ? QStringLiteral("hours")
                              : QStringLiteral("off");
}
inline Schedule schedule_of(const QString& mode, int hours) {
    if (mode == QLatin1String("daily"))
        return {Mode::Daily, 0};
    if (mode == QLatin1String("hours") && hours > 0)
        return {Mode::Hours, hours};
    return {};
}

/// From the close until the day's last prices have arrived: exchanges are delayed by up to 20
/// minutes, and the data source filters on a copy that lags them.
inline constexpr int kSettleMinutes = 45;

using Venues = QVector<const core::market::Venue*>;

/// The markets whose close a screen waits for (the two fields of a ScreenerQuery). A screen of the
/// whole world waits for New York, the last of the large ones. Empty = none of its markets has
/// known hours.
inline Venues venues_of(const QString& predefined_id, const QJsonObject& criteria) {
    QStringList regions;
    if (!predefined_id.isEmpty()) {
        // The regional movers are named after their region, every other one is a US screen.
        if (predefined_id.endsWith(QLatin1String("_europe")))
            regions = {QStringLiteral("GB"), QStringLiteral("DE"), QStringLiteral("FR")};
        else if (predefined_id.endsWith(QLatin1String("_asia")))
            regions = {QStringLiteral("JP"), QStringLiteral("HK"), QStringLiteral("CN"), QStringLiteral("IN")};
        else
            regions = {QStringLiteral("US")};
    } else {
        const QJsonValue region = criteria.value(QLatin1String("region"));
        if (region.isString())
            regions << region.toString();
        for (const QJsonValue& v : region.toArray())
            regions << v.toString();
        regions.removeAll(QString());
        if (regions.isEmpty())
            regions << QStringLiteral("US");
    }
    Venues out;
    for (const QString& r : regions)
        if (const auto* v = core::market::venue_by_code(r); v && !out.contains(v))
            out.append(v);
    return out;
}

/// The end of one day of trading, prices settled, and the market that closed last.
struct Settled {
    QDateTime at; ///< UTC; invalid = none within two weeks
    const core::market::Venue* venue = nullptr;
};

/// Of the calendar date `day`: a date means the same day for every venue.
inline Settled settled_on(const Venues& venues, const QDate& day) {
    Settled out;
    for (const auto* v : venues) {
        const auto s = core::market::day_schedule(*v, day);
        if (!s.trading)
            continue;
        const QDateTime at = s.close_utc.addSecs(kSettleMinutes * 60);
        if (!out.at.isValid() || at > out.at)
            out = {at, v};
    }
    return out;
}

inline Settled last_settled(const Venues& venues, const QDateTime& now) {
    for (int back = -1; back <= 14; ++back)
        if (const Settled s = settled_on(venues, now.toUTC().date().addDays(-back)); s.at.isValid() && s.at <= now)
            return s;
    return {};
}

inline Settled next_settled(const Venues& venues, const QDateTime& now) {
    for (int ahead = -1; ahead <= 14; ++ahead)
        if (const Settled s = settled_on(venues, now.toUTC().date().addDays(ahead)); s.at.isValid() && s.at > now)
            return s;
    return {};
}

/// The first moment after `since` at which one of the markets traded, or `since` itself while one
/// is open; invalid when none does within two weeks. A market without known hours always trades.
inline QDateTime traded_from(const Venues& venues, const QDateTime& since) {
    if (venues.isEmpty())
        return since;
    QDateTime first;
    for (const auto* v : venues)
        for (int d = -1; d <= 14; ++d) {
            const auto s = core::market::day_schedule(*v, since.toUTC().date().addDays(d));
            if (!s.trading || s.close_utc.addSecs(kSettleMinutes * 60) <= since)
                continue;
            const QDateTime at = std::max(s.open_utc, since);
            if (!first.isValid() || at < first)
                first = at;
            break;
        }
    return first;
}

/// When the screen is to be run next, given its last run (invalid = never): in the past = now.
/// Invalid when it is not watched.
inline QDateTime next_run(const Schedule& schedule, const Venues& venues, const QDateTime& last, const QDateTime& now) {
    if (schedule.mode == Mode::Off)
        return {};
    if (!last.isValid())
        return now; // the matches to compare with are fetched at once
    if (schedule.mode == Mode::Daily) {
        if (venues.isEmpty())
            return last.addDays(1);
        const Settled done = last_settled(venues, now);
        return done.at.isValid() && last < done.at ? done.at : next_settled(venues, now).at;
    }
    // Nothing can have changed while the markets were closed.
    const QDateTime traded = traded_from(venues, last);
    if (!traded.isValid())
        return {};
    return std::max(last.addSecs(schedule.hours * 3600LL), traded > last ? traded.addSecs(kSettleMinutes * 60) : last);
}

} // namespace fincept::services::screen_watch
