// Unit tests for src/services/screener/ScreenerService: when a kept answer will do, when Yahoo is
// asked again, and what an answer says about its age. The script is replaced; the test answers.

#include "python/PythonRunner.h"
#include "services/screener/ScreenerService.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>

using namespace fincept;
using namespace fincept::services;

namespace {

ScreenerService& tss_service() {
    return ScreenerService::instance();
}

QVector<python::PythonRunner::Call>& tss_calls() {
    return python::PythonRunner::instance().calls;
}

ScreenerQuery tss_query(const char* id) {
    ScreenerQuery q;
    q.predefined_id = QLatin1String(id);
    return q;
}

qint64 tss_now() {
    return QDateTime::currentSecsSinceEpoch();
}

/// The script's answer to its latest call: one company, from `seconds_ago`.
void tss_answer(qint64 seconds_ago, const char* symbol = "AAPL") {
    const auto call = tss_calls().last();
    const QJsonObject doc{{"title", "Test"},
                          {"total", 1},
                          {"fetched_at", static_cast<double>(tss_now() - seconds_ago)},
                          {"rows", QJsonArray{QJsonObject{{"symbol", QLatin1String(symbol)}, {"currency", "GBp"}}}}};
    call.done({true, QString::fromUtf8(QJsonDocument(doc).toJson()), {}, 0});
}

ScreenerResult tss_result(const QSignalSpy& spy, int i) {
    return spy.at(i).at(0).value<ScreenerResult>();
}

} // namespace

class TstScreenerService : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() { qRegisterMetaType<ScreenerResult>(); }

    void an_answer_has_the_time_yahoo_was_asked() {
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        (void)tss_service().run(tss_query("age"));
        QCOMPARE(tss_calls().last().args, (QStringList{"predefined", "age", "100", "0"})); // what is kept will do
        tss_answer(540); // the script had it from nine minutes ago
        QCOMPARE(ready.size(), 1);
        QVERIFY(tss_result(ready, 0).kept);
        QVERIFY(std::abs(tss_result(ready, 0).fetched_at.secsTo(QDateTime::currentDateTimeUtc()) - 540) <= 1);

        // Asked again within the minute: from memory, still with its own time.
        const auto asked = tss_calls().size();
        (void)tss_service().run(tss_query("age"));
        QTRY_COMPARE(ready.size(), 2);
        QCOMPARE(tss_calls().size(), asked);
        QVERIFY(tss_result(ready, 1).kept);
        QCOMPARE(tss_result(ready, 1).fetched_at, tss_result(ready, 0).fetched_at);
    }

    void a_refresh_asks_yahoo_again() {
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        (void)tss_service().run(tss_query("refresh"));
        tss_answer(0);
        QVERIFY(!tss_result(ready, 0).kept);
        const auto asked = tss_calls().size();
        (void)tss_service().run(tss_query("refresh"), true);
        QCOMPARE(tss_calls().size(), asked + 1);
        const auto args = tss_calls().last().args;
        QCOMPARE(args.size(), 5);
        QVERIFY(std::abs(args.last().toLongLong() - tss_now()) <= 1); // nothing from before this moment
        tss_answer(0);
        QCOMPARE(ready.size(), 2);
        QVERIFY(!tss_result(ready, 1).kept);
    }

    void criteria_carry_the_moment_but_are_the_same_screen() {
        ScreenerQuery q;
        q.criteria = {{"region", QJsonArray{"gb"}}};
        const QDateTime since = QDateTime::currentDateTimeUtc().addSecs(-90);
        const QString key = tss_service().run(q, true, since);
        QCOMPARE(key, q.cache_key());
        const QJsonObject doc = QJsonDocument::fromJson(tss_calls().last().input).object();
        QCOMPARE(static_cast<qint64>(doc.value("fresh_since").toDouble()), since.toSecsSinceEpoch());
        QVERIFY(!key.contains(QStringLiteral("fresh_since")));
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        tss_answer(60); // another page of the same check
        QCOMPARE(ready.size(), 1);
        QVERIFY(tss_result(ready, 0).kept);
    }

    void the_pages_of_a_run_are_not_older_than_the_run() {
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        ScreenerQuery page = tss_query("pages");
        page.offset = 100;
        (void)tss_service().run(page); // seen before the refresh
        tss_answer(30);
        const auto asked = tss_calls().size();
        const QDateTime since = QDateTime::currentDateTimeUtc().addSecs(-10);
        (void)tss_service().run(page, true, since);
        QCOMPARE(tss_calls().size(), asked + 1);
        tss_answer(2);
        (void)tss_service().run(page, true, since); // back to it: what came since will do
        QTRY_COMPARE(ready.size(), 3);
        QCOMPARE(tss_calls().size(), asked + 1);
    }

    void a_refresh_during_a_run_gets_no_old_answer() {
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        const QString key = tss_service().run(tss_query("both"));
        const auto asked = tss_calls().size();
        QCOMPARE(tss_service().run(tss_query("both"), true), key);
        QCOMPARE(tss_calls().size(), asked); // one process at a time
        tss_answer(300, "OLD");
        QCOMPARE(ready.size(), 0);
        QCOMPARE(tss_calls().size(), asked + 1); // it was from before the refresh: Yahoo is asked
        QCOMPARE(tss_calls().last().args.size(), 5);
        tss_answer(0, "NEW");
        QCOMPARE(ready.size(), 1);
        QCOMPARE(tss_result(ready, 0).key, key);
        QCOMPARE(tss_result(ready, 0).rows.first().symbol, QStringLiteral("NEW"));
        QCOMPARE(tss_calls().size(), asked + 1);
    }

    void an_answer_newer_than_the_refresh_will_do() {
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        (void)tss_service().run(tss_query("newer"));
        (void)tss_service().run(tss_query("newer"), true);
        const auto asked = tss_calls().size();
        tss_answer(-1);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(tss_calls().size(), asked);
    }

    void a_failure_answers_everybody() {
        QSignalSpy failed(&tss_service(), &ScreenerService::run_failed);
        (void)tss_service().run(tss_query("down"));
        (void)tss_service().run(tss_query("down"), true);
        const auto asked = tss_calls().size();
        tss_calls().last().done({false, {}, QStringLiteral("No network"), 1});
        QCOMPARE(failed.size(), 1);
        QCOMPARE(tss_calls().size(), asked);
    }

    void an_old_answer_to_a_refresh_is_not_asked_for_twice() {
        // Yahoo does not answer: the script sends what it kept, marked as old.
        QSignalSpy ready(&tss_service(), &ScreenerService::results_ready);
        (void)tss_service().run(tss_query("stale"), true);
        const auto asked = tss_calls().size();
        tss_answer(3000);
        QCOMPARE(ready.size(), 1);
        QVERIFY(tss_result(ready, 0).kept);
        QCOMPARE(tss_calls().size(), asked);
    }
};

QTEST_GUILESS_MAIN(TstScreenerService)
#include "tst_screener_service.moc"
