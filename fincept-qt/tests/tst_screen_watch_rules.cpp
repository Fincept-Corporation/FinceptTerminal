// Unit tests for src/services/screener/ScreenWatchRules.h: what changed in a watched screen, and
// when it is run again. The clock is the test's own; closing times are the exchanges' published
// ones (New York 16:00, London 16:30, Tokyo 15:30), worked out in UTC beside each case.

#include "services/screener/ScreenWatchRules.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using namespace fincept::services::screen_watch;

namespace {

Matches swr_matches(const QStringList& symbols) {
    Matches out;
    for (const QString& s : symbols)
        out.append({s, s + QStringLiteral(" Inc")});
    return out;
}

QStringList swr_symbols(const Matches& list) {
    QStringList out;
    for (const Match& m : list)
        out << m.symbol;
    return out;
}

QDateTime swr_utc(const char* iso) {
    QDateTime t = QDateTime::fromString(QString::fromLatin1(iso), QStringLiteral("yyyy-MM-dd HH:mm"));
    t.setTimeZone(QTimeZone::UTC);
    return t;
}

Venues swr_venues(const QStringList& regions) {
    return venues_of({}, QJsonObject{{QStringLiteral("region"), QJsonArray::fromStringList(regions)}});
}

const Schedule kDaily{Mode::Daily, 0};

} // namespace

class TestScreenWatchRules : public QObject {
    Q_OBJECT
  private slots:
    void what_is_new_and_what_dropped_out() {
        const Change c = compare(swr_matches({"A", "B", "C"}), swr_matches({"D", "C", "A", "E"}));
        QCOMPARE(swr_symbols(c.added), QStringList({"D", "E"}));
        QCOMPARE(swr_symbols(c.dropped), QStringList({"B"}));
        QVERIFY(c.any());
        QVERIFY(!compare(swr_matches({"A", "B"}), swr_matches({"B", "A"})).any()); // another order is no change
        QCOMPARE(swr_symbols(compare({}, swr_matches({"A"})).added), QStringList({"A"}));
        QCOMPARE(swr_symbols(compare(swr_matches({"A"}), {}).dropped), QStringList({"A"}));
    }

    void matches_survive_storage() {
        const Matches list = {{QStringLiteral("7203.T"), QString::fromUtf8("トヨタ \"自動車\"")},
                              {QStringLiteral("BRK-B"), {}}};
        const Matches back = from_json(to_json(list));
        QCOMPARE(back.size(), 2);
        QCOMPARE(back[0].symbol, list[0].symbol);
        QCOMPARE(back[0].name, list[0].name);
        QCOMPARE(back[1].symbol, list[1].symbol);
        QVERIFY(from_json(QStringLiteral("not json")).isEmpty());
        QVERIFY(from_json(QStringLiteral("[[\"\",\"no symbol\"],7]")).isEmpty());
    }

    void schedules_survive_storage() {
        QVERIFY(schedule_of(mode_key(Mode::Daily), 0) == kDaily);
        QVERIFY(schedule_of(mode_key(Mode::Hours), 4) == (Schedule{Mode::Hours, 4}));
        QVERIFY(schedule_of(QStringLiteral("hours"), 0) == Schedule());
        QVERIFY(schedule_of(QStringLiteral("weekly"), 3) == Schedule());
    }

    void which_markets_a_screen_waits_for() {
        QCOMPARE(swr_venues({"us", "gb"}).size(), 2);
        QCOMPARE(swr_venues({}).size(), 1);
        QCOMPARE(swr_venues({}).first()->country, QStringLiteral("US"));
        QCOMPARE(venues_of({}, QJsonObject{{QStringLiteral("region"), QStringLiteral("jp")}}).first()->country,
                 QStringLiteral("JP"));
        QCOMPARE(venues_of(QStringLiteral("day_gainers"), {}).first()->country, QStringLiteral("US"));
        QCOMPARE(venues_of(QStringLiteral("day_gainers_asia"), {}).size(), 4);
        QVERIFY(swr_venues({"ve"}).isEmpty()); // no hours known for Caracas
    }

    void daily_runs_after_the_close() {
        const Venues us = swr_venues({"us"});
        // Friday 9 January 2026: New York closes at 21:00 UTC, settled at 21:45.
        const QDateTime thursday_run = swr_utc("2026-01-08 21:50");
        QCOMPARE(next_run(kDaily, us, thursday_run, swr_utc("2026-01-09 15:00")), swr_utc("2026-01-09 21:45"));
        QVERIFY(next_run(kDaily, us, thursday_run, swr_utc("2026-01-09 21:44")) > swr_utc("2026-01-09 21:44"));
        QVERIFY(next_run(kDaily, us, thursday_run, swr_utc("2026-01-09 21:45")) <= swr_utc("2026-01-09 21:45"));
        // The terminal was closed on Friday evening: Friday's close is looked at on Saturday.
        QVERIFY(next_run(kDaily, us, thursday_run, swr_utc("2026-01-10 09:00")) <= swr_utc("2026-01-10 09:00"));
        // Then nothing until Monday's close.
        QCOMPARE(next_run(kDaily, us, swr_utc("2026-01-10 09:00"), swr_utc("2026-01-10 09:01")),
                 swr_utc("2026-01-12 21:45"));
    }

    void daily_knows_holidays_and_summer_time() {
        const Venues us = swr_venues({"us"});
        // Monday 19 January 2026 is Martin Luther King Day.
        QCOMPARE(next_run(kDaily, us, swr_utc("2026-01-16 22:00"), swr_utc("2026-01-19 22:00")),
                 swr_utc("2026-01-20 21:45"));
        // In July New York closes at 20:00 UTC.
        QCOMPARE(next_run(kDaily, us, swr_utc("2026-07-06 21:00"), swr_utc("2026-07-07 12:00")),
                 swr_utc("2026-07-07 20:45"));
    }

    void several_markets_wait_for_the_last_one() {
        // London 16:30, New York 21:00 UTC.
        QCOMPARE(next_run(kDaily, swr_venues({"gb", "us"}), swr_utc("2026-01-08 22:00"), swr_utc("2026-01-09 17:00")),
                 swr_utc("2026-01-09 21:45"));
        // Tokyo closes at 06:30 UTC, London of the same date at 16:30.
        QCOMPARE(next_run(kDaily, swr_venues({"jp", "gb"}), swr_utc("2026-01-13 18:00"), swr_utc("2026-01-14 07:30")),
                 swr_utc("2026-01-14 17:15"));
        // Tokyo is a day ahead in the evening: its Wednesday close is Wednesday morning in UTC.
        QCOMPARE(next_run(kDaily, swr_venues({"jp"}), swr_utc("2026-01-13 08:00"), swr_utc("2026-01-13 23:00")),
                 swr_utc("2026-01-14 07:15"));
    }

    void every_few_hours_rests_while_nothing_trades() {
        const Venues us = swr_venues({"us"});
        const Schedule four{Mode::Hours, 4};
        // During the session (14:30 to 21:00 UTC): four hours later.
        QCOMPARE(next_run(four, us, swr_utc("2026-01-09 15:00"), swr_utc("2026-01-09 15:01")),
                 swr_utc("2026-01-09 19:00"));
        // The last run before the close is followed by one after it.
        QCOMPARE(next_run(four, us, swr_utc("2026-01-09 19:00"), swr_utc("2026-01-09 19:01")),
                 swr_utc("2026-01-09 23:00"));
        // After that nothing changes until Monday's session (14:30) has had its first prices.
        QCOMPARE(next_run(four, us, swr_utc("2026-01-09 23:00"), swr_utc("2026-01-10 12:00")),
                 swr_utc("2026-01-12 15:15"));
    }

    void first_run_is_at_once_and_off_is_never() {
        const Venues us = swr_venues({"us"});
        const QDateTime now = swr_utc("2026-01-10 12:00");
        QCOMPARE(next_run(kDaily, us, {}, now), now);
        QCOMPARE(next_run({Mode::Hours, 2}, us, {}, now), now);
        QVERIFY(!next_run({}, us, {}, now).isValid());
    }

    void a_market_without_known_hours() {
        const Venues none = swr_venues({"ve"});
        const QDateTime last = swr_utc("2026-01-09 12:00");
        QCOMPARE(next_run(kDaily, none, last, last), last.addDays(1));
        QCOMPARE(next_run({Mode::Hours, 2}, none, last, last), last.addSecs(7200));
    }
};

QTEST_GUILESS_MAIN(TestScreenWatchRules)
#include "tst_screen_watch_rules.moc"
