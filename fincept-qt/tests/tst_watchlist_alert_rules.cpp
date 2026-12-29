// WatchlistAlertRules: when a watchlist alert goes off. Sessions are the exchange's: a move is
// told once for the session it belongs to, whatever day it is for the user, and a new session
// asks the question again.

#include "services/markets/WatchlistAlertRules.h"

#include <QTest>

using namespace fincept::services;
namespace rules = fincept::services::alert_rules;

namespace {

// 2026-12-18 is a Friday, the 21st the Monday after it. New York is UTC-5: open 14:30Z.
const QString kFriday = QStringLiteral("2026-12-18");
const QString kMonday = QStringLiteral("2026-12-21");
const QString kTuesday = QStringLiteral("2026-12-22");

QDateTime utc(const char* iso) {
    return QDateTime::fromString(QString::fromLatin1(iso), Qt::ISODate);
}

QuoteData quote(const QString& session, const QString& symbol = QStringLiteral("AAPL"),
                const QString& exchange = QStringLiteral("NMS"),
                const QString& zone = QStringLiteral("America/New_York")) {
    QuoteData q;
    q.symbol = symbol;
    q.price = 100;
    q.market_date = session;
    q.exchange = exchange;
    q.exchange_timezone = zone;
    return q;
}

// A repeating "up 5 % on the day" alert whose condition holds, judged for the first time in this run.
bool first_look(const QDateTime& last_fired, const QuoteData& q, const QDateTime& now) {
    return rules::goes_off(rules::Kind::Session, true, last_fired, {}, true, q, now);
}

} // namespace

class TstWatchlistAlertRules : public QObject {
    Q_OBJECT

  private slots:
    void kinds();

    void fridays_move_is_not_told_again_before_mondays_open_data();
    void fridays_move_is_not_told_again_before_mondays_open();
    void mondays_session_is_a_new_question();
    void a_session_across_midnight_is_one_session();
    void a_new_session_on_the_same_calendar_day_counts();
    void a_session_the_venue_table_does_not_have();
    void a_symbol_without_a_known_venue();
    void futures_evening_and_the_next_day_are_one_session();
    void a_quote_without_a_session_goes_by_the_calendar_day();

    void a_level_is_told_when_reached_and_again_after_clearing();
    void a_day_move_is_told_again_in_the_next_session();
    void a_cross_must_be_seen_to_happen();
    void a_one_shot_goes_off_at_first_sight();
    void the_cooldown_holds_back_only_repeating_alerts();
    void a_condition_that_does_not_hold_never_goes_off();

    void an_older_session_says_nothing_new();
    void the_day_of_an_old_price();
};

void TstWatchlistAlertRules::kinds() {
    QCOMPARE(rules::kind_of(QStringLiteral("price_above")), rules::Kind::Level);
    QCOMPARE(rules::kind_of(QStringLiteral("price_below")), rules::Kind::Level);
    QCOMPARE(rules::kind_of(QStringLiteral("change_up")), rules::Kind::Session);
    QCOMPARE(rules::kind_of(QStringLiteral("change_down")), rules::Kind::Session);
    QCOMPARE(rules::kind_of(QStringLiteral("volume_spike")), rules::Kind::Session);
    QCOMPARE(rules::kind_of(QStringLiteral("high_52w")), rules::Kind::Session);
    QCOMPARE(rules::kind_of(QStringLiteral("low_52w")), rules::Kind::Session);
    QCOMPARE(rules::kind_of(QStringLiteral("ma_cross_above")), rules::Kind::Cross);
    QCOMPARE(rules::kind_of(QStringLiteral("ma_cross_below")), rules::Kind::Cross);
}

void TstWatchlistAlertRules::fridays_move_is_not_told_again_before_mondays_open_data() {
    QTest::addColumn<QDateTime>("now");
    QTest::newRow("later on Friday") << utc("2026-12-18T19:00:00Z");
    QTest::newRow("Friday night") << utc("2026-12-19T02:00:00Z");
    QTest::newRow("Saturday") << utc("2026-12-19T15:00:00Z");
    QTest::newRow("Sunday") << utc("2026-12-20T15:00:00Z");
    QTest::newRow("Monday before the open") << utc("2026-12-21T13:00:00Z");
    QTest::newRow("Monday, delayed feed still on Friday") << utc("2026-12-21T14:40:00Z");
}

void TstWatchlistAlertRules::fridays_move_is_not_told_again_before_mondays_open() {
    QFETCH(QDateTime, now);
    QVERIFY(!first_look(utc("2026-12-18T16:00:00Z"), quote(kFriday), now));
    // The same alert, last told on Thursday: Friday's move is news whenever it is first seen.
    QVERIFY(first_look(utc("2026-12-17T16:00:00Z"), quote(kFriday), now));
}

void TstWatchlistAlertRules::mondays_session_is_a_new_question() {
    QVERIFY(first_look(utc("2026-12-18T16:00:00Z"), quote(kMonday), utc("2026-12-21T15:00:00Z")));
    // Told on Monday morning about Friday (the terminal was off till then): Monday's own move still counts.
    QVERIFY(first_look(utc("2026-12-21T13:00:00Z"), quote(kMonday), utc("2026-12-21T15:00:00Z")));
    // Told in Monday's session, restarted later in it.
    QVERIFY(!first_look(utc("2026-12-21T14:31:00Z"), quote(kMonday), utc("2026-12-21T20:00:00Z")));
}

void TstWatchlistAlertRules::a_session_across_midnight_is_one_session() {
    // New York's Monday session ends at 02:30 on Tuesday in Mumbai. Told at 23:00 there, restarted at 00:30.
    QVERIFY(!first_look(utc("2026-12-21T17:30:00Z"), quote(kMonday), utc("2026-12-21T19:00:00Z")));
}

void TstWatchlistAlertRules::a_new_session_on_the_same_calendar_day_counts() {
    // Told at 01:00 on Tuesday in Mumbai (Monday's session); at 21:00 the same day it is Tuesday's session.
    QVERIFY(first_look(utc("2026-12-21T19:30:00Z"), quote(kTuesday), utc("2026-12-22T15:30:00Z")));
}

void TstWatchlistAlertRules::a_session_the_venue_table_does_not_have() {
    // A special Saturday session: no opening time known, so the exchange's own day decides.
    const QuoteData q = quote(QStringLiteral("2026-12-19"), QStringLiteral("RELIANCE.NS"), QStringLiteral("NSI"),
                              QStringLiteral("Asia/Kolkata"));
    QCOMPARE(rules::session_start(q), utc("2026-12-18T18:30:00Z"));
    QVERIFY(!first_look(utc("2026-12-19T05:00:00Z"), q, utc("2026-12-19T07:00:00Z")));
    QVERIFY(first_look(utc("2026-12-18T09:00:00Z"), q, utc("2026-12-19T07:00:00Z")));
}

void TstWatchlistAlertRules::a_symbol_without_a_known_venue() {
    const QuoteData q =
        quote(kMonday, QStringLiteral("ABC.ZZZ"), QStringLiteral("ZZZ"), QStringLiteral("Asia/Colombo"));
    QCOMPARE(rules::session_start(q), utc("2026-12-20T18:30:00Z"));
    // No time zone either: midnight of that date where the user is.
    const QuoteData bare = quote(kMonday, QStringLiteral("ABC.ZZZ"), QStringLiteral("ZZZ"), QString());
    QCOMPARE(rules::session_start(bare), QDate(2026, 12, 21).startOfDay().toUTC());
}

void TstWatchlistAlertRules::futures_evening_and_the_next_day_are_one_session() {
    // CME opens Monday's session on Sunday evening; Yahoo dates those prices Sunday until midnight.
    const QuoteData q = quote(kMonday, QStringLiteral("ES=F"), QStringLiteral("CME"));
    QVERIFY(!first_look(utc("2026-12-21T01:00:00Z"), q, utc("2026-12-21T05:05:00Z")));
}

void TstWatchlistAlertRules::a_quote_without_a_session_goes_by_the_calendar_day() {
    const QuoteData q = quote(QString());
    const QDateTime noon(QDate(2026, 12, 21), QTime(12, 0)); // the user's clock
    QVERIFY(!first_look(noon.addSecs(-3 * 3600).toUTC(), q, noon.toUTC()));
    QVERIFY(first_look(noon.addDays(-1).toUTC(), q, noon.toUTC()));
}

void TstWatchlistAlertRules::a_level_is_told_when_reached_and_again_after_clearing() {
    const QuoteData q = quote(kMonday);
    const QDateTime now = utc("2026-12-21T18:00:00Z");
    const QDateTime fired = utc("2026-12-21T15:00:00Z");
    const auto level = [&](bool seen_met, const QString& seen_session) {
        return rules::goes_off(rules::Kind::Level, true, fired, {true, seen_met, seen_session}, true, q, now);
    };
    QVERIFY(!level(true, kMonday)); // has stayed above
    QVERIFY(level(false, kMonday)); // was below in between
    QVERIFY(!level(true, kFriday)); // above on Friday, above on Monday: nothing was reached
    QVERIFY(level(false, kFriday));
}

void TstWatchlistAlertRules::a_day_move_is_told_again_in_the_next_session() {
    // The laptop slept from Friday afternoon to Monday: both looks find "up 5 % on the day".
    const rules::Seen friday{true, true, kFriday};
    const QDateTime fired = utc("2026-12-18T16:00:00Z");
    QVERIFY(
        rules::goes_off(rules::Kind::Session, true, fired, friday, true, quote(kMonday), utc("2026-12-21T15:00:00Z")));
    QVERIFY(
        !rules::goes_off(rules::Kind::Session, true, fired, friday, true, quote(kFriday), utc("2026-12-21T13:00:00Z")));
    // Told in Monday's session already, by another copy of the state: not twice.
    QVERIFY(!rules::goes_off(rules::Kind::Session, true, utc("2026-12-21T14:35:00Z"), friday, true, quote(kMonday),
                             utc("2026-12-21T15:00:00Z")));
    // A quote that does not say its session is no new session.
    QVERIFY(!rules::goes_off(rules::Kind::Session, true, fired, friday, true, quote(QString()),
                             utc("2026-12-21T15:00:00Z")));
}

void TstWatchlistAlertRules::a_cross_must_be_seen_to_happen() {
    const QuoteData q = quote(kMonday);
    const QDateTime now = utc("2026-12-21T15:00:00Z");
    const auto cross = [&](const rules::Seen& seen) {
        return rules::goes_off(rules::Kind::Cross, false, {}, seen, true, q, now);
    };
    QVERIFY(!cross({}));                    // first look: already above
    QVERIFY(cross({true, false, kMonday})); // below, now above
    QVERIFY(cross({true, false, kFriday})); // gapped over it
    QVERIFY(!cross({true, true, kFriday})); // above on Friday, above on Monday
}

void TstWatchlistAlertRules::a_one_shot_goes_off_at_first_sight() {
    // Switched on again by the user on the day it fired: that is a new request.
    QVERIFY(rules::goes_off(rules::Kind::Level, false, utc("2026-12-21T14:59:00Z"), {}, true, quote(kMonday),
                            utc("2026-12-21T15:00:00Z")));
}

void TstWatchlistAlertRules::the_cooldown_holds_back_only_repeating_alerts() {
    const QuoteData q = quote(kMonday);
    const QDateTime now = utc("2026-12-21T15:00:00Z");
    const rules::Seen cleared{true, false, kMonday};
    const auto level = [&](bool repeat, qint64 seconds_ago) {
        return rules::goes_off(rules::Kind::Level, repeat, now.addSecs(-seconds_ago), cleared, true, q, now);
    };
    QVERIFY(!level(true, 0));
    QVERIFY(!level(true, rules::kCooldownS - 1));
    QVERIFY(level(true, rules::kCooldownS));
    QVERIFY(level(false, 10));
    // The clock was set back since: "fired in the future" must not silence it.
    QVERIFY(level(true, -3600));
}

void TstWatchlistAlertRules::a_condition_that_does_not_hold_never_goes_off() {
    for (const auto kind : {rules::Kind::Level, rules::Kind::Session, rules::Kind::Cross})
        for (const bool repeat : {false, true})
            for (const rules::Seen& seen :
                 {rules::Seen{}, rules::Seen{true, false, kFriday}, rules::Seen{true, true, kFriday}})
                QVERIFY(!rules::goes_off(kind, repeat, {}, seen, false, quote(kMonday), utc("2026-12-21T15:00:00Z")));
}

void TstWatchlistAlertRules::an_older_session_says_nothing_new() {
    const rules::Seen monday{true, true, kMonday};
    QVERIFY(rules::from_earlier_session(monday, quote(kFriday)));
    QVERIFY(!rules::from_earlier_session(monday, quote(kMonday)));
    QVERIFY(!rules::from_earlier_session(monday, quote(kTuesday)));
    QVERIFY(!rules::from_earlier_session(monday, quote(QString())));
    QVERIFY(!rules::from_earlier_session({}, quote(kFriday)));
}

void TstWatchlistAlertRules::the_day_of_an_old_price() {
    const QDate friday(2026, 12, 18);
    QCOMPARE(rules::past_session_day(quote(kFriday), utc("2026-12-18T16:00:00Z")), QDate());
    QCOMPARE(rules::past_session_day(quote(kFriday), utc("2026-12-19T04:59:00Z")), QDate()); // 23:59 in New York
    QCOMPARE(rules::past_session_day(quote(kFriday), utc("2026-12-19T05:01:00Z")), friday);
    QCOMPARE(rules::past_session_day(quote(kFriday), utc("2026-12-21T13:00:00Z")), friday);
    QCOMPARE(rules::past_session_day(quote(kMonday), utc("2026-12-21T15:00:00Z")), QDate());
    QCOMPARE(rules::past_session_day(quote(QString()), utc("2026-12-21T15:00:00Z")), QDate());
}

QTEST_APPLESS_MAIN(TstWatchlistAlertRules)
#include "tst_watchlist_alert_rules.moc"
