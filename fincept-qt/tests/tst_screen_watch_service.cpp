// ScreenWatchService with the source of the screens, the database and the notification services
// replaced by stubs: what a run is compared with, what is told, and what an answer that cannot be
// compared does. When a run is due is tested in tst_screen_watch_rules.cpp.

#include "services/notifications/NotificationService.h"
#include "services/screener/ScreenWatchService.h"
#include "storage/repositories/ResearchDeskRepository.h"
#include "ui/notifications/NotificationService.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

using namespace fincept;
using namespace fincept::services;
using screen_watch::Matches;
using screen_watch::Mode;
using screen_watch::Schedule;

namespace {

ScreenWatchService& watch() {
    return ScreenWatchService::instance();
}
ScreenerService& source() {
    return ScreenerService::instance();
}
QHash<QString, ScreenWatchRow>& table() {
    return ResearchDeskRepository::instance().table;
}
QVector<notifications::NotificationRequest>& sent() {
    return notifications::NotificationService::instance().sent;
}

SavedScreen sws_screen(const QString& name, const QString& sector) {
    SavedScreen s;
    s.name = name;
    s.query.criteria = QJsonObject{{QStringLiteral("sector"), QJsonArray{sector}}};
    s.query.count = 50; // the page size of the screen; a check reads every page
    return s;
}

ScreenerResult sws_answer(int first, int count, int total) {
    ScreenerResult r;
    r.total = total;
    for (int i = first; i < first + count; ++i)
        r.rows.append({QStringLiteral("S%1").arg(i), QStringLiteral("Company %1").arg(i)});
    return r;
}

Matches sws_matches(int first, int count) {
    Matches out;
    for (const ScreenerRow& r : sws_answer(first, count, count).rows)
        out.append({r.symbol, r.name});
    return out;
}

/// A row an earlier session left: last run ten days ago, `minutes` apart from the others.
void sws_left_behind(const SavedScreen& s, const Matches& matches, int minutes) {
    ScreenWatchRow row;
    row.name = s.name;
    row.mode = QStringLiteral("daily");
    ScreenerQuery q = s.query;
    q.count = 250;
    row.query_key = q.cache_key();
    row.matches_json = row.seen_json = screen_watch::to_json(matches);
    row.matches_at = row.seen_at = row.last_run_at = QDateTime::currentSecsSinceEpoch() - 10 * 86400 + minutes * 60;
    table().insert(s.name, row);
}

void minute_passes() {
    QMetaObject::invokeMethod(watch().findChild<QTimer*>(), "timeout", Qt::DirectConnection);
}

} // namespace

class TstScreenWatchService : public QObject {
    Q_OBJECT

  private slots:
    /// A launch with screens an earlier session watched. The oldest run is caught up first.
    void initTestCase() {
        const SavedScreen paged = sws_screen(QStringLiteral("Paged"), QStringLiteral("Technology"));
        const SavedScreen crowd = sws_screen(QStringLiteral("Crowd"), QStringLiteral("Energy"));
        const SavedScreen down = sws_screen(QStringLiteral("Down"), QStringLiteral("Utilities"));
        const SavedScreen capped = sws_screen(QStringLiteral("Capped"), QStringLiteral("Healthcare"));
        source().saved = {paged, crowd, down, capped, sws_screen(QStringLiteral("New"), QStringLiteral("Industrials"))};
        sws_left_behind(paged, sws_matches(0, 300), 0);
        sws_left_behind(crowd, sws_matches(0, 5), 1);
        sws_left_behind(down, sws_matches(0, 5), 2);
        sws_left_behind(capped, sws_matches(0, 5), 3);
        watch().start();
        watch().start();
        QCoreApplication::processEvents();
        QVERIFY(source().asked.isEmpty()); // not in the first minute
        QVERIFY(watch().findChild<QTimer*>()->isActive());
    }

    void cleanup() { sent().clear(); }

    void every_page_is_compared_and_the_change_is_told() {
        minute_passes();
        QCOMPARE(source().asked.size(), 1);
        QCOMPARE(source().asked.last().count, 250);
        QCOMPARE(source().asked.last().offset, 0);
        QVERIFY(watch().status(QStringLiteral("Paged"))->running);
        minute_passes(); // one at a time
        QCOMPARE(source().asked.size(), 1);

        source().answer(sws_answer(1, 250, 300)); // S1 … S300 now: S0 is gone, S300 is new
        QCOMPARE(source().asked.size(), 2);
        QCOMPARE(source().asked.last().offset, 250);
        // Both pages are cut from one answer: none from before this check began.
        QVERIFY(source().asked_since.first().isValid());
        QCOMPARE(source().asked_since.last(), source().asked_since.first());
        QVERIFY(sent().isEmpty());
        source().answer(sws_answer(251, 50, 300));

        QCOMPARE(sent().size(), 1);
        QCOMPARE(sent().first().title, QStringLiteral("Screen \"Paged\": 1 new, 1 dropped out"));
        QVERIFY(sent().first().message.contains(QStringLiteral("New: S300 (Company 300)")));
        QVERIFY(sent().first().message.contains(QStringLiteral("Dropped out: S0 (Company 0)")));
        QCOMPARE(ui::ToastService::instance().posted.size(), 1);

        const auto s = watch().status(QStringLiteral("paged")); // names are compared as the list does
        QVERIFY(s && !s->running);
        QCOMPARE(s->matches, 300);
        QCOMPARE(s->since_seen.added.size(), 1);
        QVERIFY(s->next > QDateTime::currentDateTimeUtc());
        QCOMPARE(table().value(QStringLiteral("Paged")).matches_at, s->matches_at); // for the next start
        QVERIFY(source().all_forced);
    }

    void seen_is_the_users_word() {
        watch().mark_seen(QStringLiteral("Paged"));
        const auto s = watch().status(QStringLiteral("Paged"));
        QVERIFY(!s->since_seen.any());
        QCOMPARE(s->seen_at, s->matches_at);
        QCOMPARE(table().value(QStringLiteral("Paged")).seen_at, s->matches_at);
    }

    void too_many_matches_are_not_compared() {
        minute_passes();
        const qsizetype asked = source().asked.size();
        source().answer(sws_answer(0, 250, 501));
        const auto s = watch().status(QStringLiteral("Crowd"));
        QVERIFY(s->error.contains(QStringLiteral("501")));
        QCOMPARE(s->matches, 5); // as before
        QVERIFY(!s->since_seen.any());
        QVERIFY(s->next > QDateTime::currentDateTimeUtc()); // on schedule
        QVERIFY(sent().isEmpty());
        QCOMPARE(source().asked.size(), asked);
    }

    void a_source_that_does_not_answer_is_tried_again_later() {
        minute_passes();
        source().fail(QStringLiteral("No network"));
        auto s = watch().status(QStringLiteral("Down"));
        QCOMPARE(s->error, QStringLiteral("No network"));
        const qint64 wait = QDateTime::currentDateTimeUtc().secsTo(s->next);
        QVERIFY(wait > 14 * 60 && wait <= 15 * 60);

        // An answer of earlier is no answer. This is the next screen in line, not the failed one.
        const qsizetype asked = source().asked.size();
        minute_passes();
        QCOMPARE(source().asked.size(), asked + 1);
        auto old = sws_answer(0, 1, 1);
        old.stale = true;
        source().answer(old);
        s = watch().status(QStringLiteral("Capped"));
        QVERIFY(!s->error.isEmpty());
        QCOMPARE(s->matches, 5);
        minute_passes();
        QCOMPARE(source().asked.size(), asked + 1); // both wait
        QVERIFY(sent().isEmpty());
    }

    void the_first_run_is_what_later_ones_are_compared_with() {
        QSignalSpy changed(&watch(), &ScreenWatchService::changed);
        QVERIFY(!watch().status(QStringLiteral("New")));
        QVERIFY(watch().set_schedule(QStringLiteral("New"), {Mode::Hours, 4}).is_ok());
        QVERIFY(watch().status(QStringLiteral("New"))->running); // at once
        auto unchecked = sws_answer(0, 3, 3);
        unchecked.complete = false; // a cap of the technical filters
        unchecked.warnings = {QStringLiteral("Only the first 1,000 were checked.")};
        source().answer(unchecked);
        QVERIFY(watch().status(QStringLiteral("New"))->error.contains(QStringLiteral("first 1,000")));
        QCOMPARE(watch().status(QStringLiteral("New"))->matches_at, 0);

        // Its criteria are changed: checked again with the new ones, not on the old schedule.
        auto screens = source().saved;
        screens.last().query.criteria =
            QJsonObject{{QStringLiteral("sector"), QJsonArray{QStringLiteral("Real Estate")}}};
        QVERIFY(watch().set_schedule(QStringLiteral("New"), {Mode::Off, 0}).is_ok());
        source().set_saved(screens);
        QVERIFY(watch().set_schedule(QStringLiteral("New"), {Mode::Daily, 0}).is_ok());
        QVERIFY(watch().status(QStringLiteral("New"))->running);
        source().answer(sws_answer(0, 3, 3));
        QCOMPARE(watch().status(QStringLiteral("New"))->matches, 3);
        QVERIFY(sent().isEmpty());
        QVERIFY(changed.count() > 3);
    }

    void an_edited_screen_starts_over() {
        // "Paged" was compared above. With other criteria its matches say nothing about it.
        auto screens = source().saved;
        screens.first().query.criteria = QJsonObject{{QStringLiteral("sector"), QJsonArray{QStringLiteral("Energy")}}};
        source().set_saved(screens);
        QCOMPARE(watch().status(QStringLiteral("Paged"))->matches_at, 0);
        minute_passes();
        QVERIFY(watch().status(QStringLiteral("Paged"))->running);
        source().answer(sws_answer(500, 2, 2));
        const auto s = watch().status(QStringLiteral("Paged"));
        QCOMPARE(s->matches, 2);
        QVERIFY(!s->since_seen.any());
        QVERIFY(sent().isEmpty());
    }

    void a_deleted_screen_is_forgotten() {
        auto screens = source().saved;
        screens.removeFirst();
        source().set_saved(screens);
        QVERIFY(!watch().status(QStringLiteral("Paged")));
        QVERIFY(!table().contains(QStringLiteral("Paged")));
        QVERIFY(watch().set_schedule(QStringLiteral("Paged"), {Mode::Daily, 0}).is_err());
    }

    void switched_off_while_it_runs() {
        QVERIFY(watch().set_schedule(QStringLiteral("Down"), {Mode::Daily, 0}).is_ok()); // clears the wait
        QVERIFY(watch().status(QStringLiteral("Down"))->running);
        QVERIFY(watch().set_schedule(QStringLiteral("Down"), {Mode::Off, 0}).is_ok());
        source().answer(sws_answer(0, 9, 9));
        QCOMPARE(watch().status(QStringLiteral("Down"))->matches, 5);
        QVERIFY(!watch().status(QStringLiteral("Down"))->next.isValid());
        QVERIFY(sent().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstScreenWatchService)
#include "tst_screen_watch_service.moc"
