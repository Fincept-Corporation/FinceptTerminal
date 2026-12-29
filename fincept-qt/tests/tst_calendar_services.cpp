// CompanyDatesService and CalendarReminderService over the real hub, with Python, the database,
// the notification services and the user's names replaced by tests/calendar_stubs and
// tests/news_rule_stubs. Which day is due when is tested in tst_names_calendar.cpp.

#include "datahub/DataHub.h"
#include "python/PythonRunner.h"
#include "services/equity/CalendarReminderService.h"
#include "services/equity/CompanyDatesService.h"
#include "services/news/NewsSymbolDirectory.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/ResearchDeskRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/notifications/NotificationService.h"

#include <QCoreApplication>
#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QTimer>

#include <utility>

using namespace fincept;
using namespace fincept::services;
using namespace fincept::services::equity;

namespace {

datahub::DataHub& hub() {
    return datahub::DataHub::instance();
}
python::PythonRunner& runner() {
    return python::PythonRunner::instance();
}
CalendarReminderService& service() {
    return CalendarReminderService::instance();
}
ResearchDeskRepository& table() {
    return ResearchDeskRepository::instance();
}
QVector<notifications::NotificationRequest>& sent() {
    return notifications::NotificationService::instance().sent;
}

QJsonObject tcs_row(const QString& symbol, const QString& earnings = {},
                    const QString& dividends = QStringLiteral("none"), const QString& ex = {}) {
    return {{QStringLiteral("symbol"), symbol},
            {QStringLiteral("name"), symbol + QStringLiteral(" Inc.")},
            {QStringLiteral("earnings_date"), earnings},
            {QStringLiteral("dividends"), dividends},
            {QStringLiteral("ex_dividend_date"), ex}};
}

QString tcs_answer(const QJsonArray& rows, const QJsonArray& unknown = {}) {
    const QJsonObject o{{QStringLiteral("rows"), rows}, {QStringLiteral("unknown"), unknown}};
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

CompanyDates tcs_dates(const QString& symbol, const QDate& earnings, const QDate& ex = {}) {
    CompanyDates d;
    d.symbol = symbol;
    d.name = symbol + QStringLiteral(" Inc.");
    d.earnings = earnings;
    d.ex_dividend = ex;
    return d;
}

CalendarItem tcs_item(const QString& symbol, const QDate& day, const QString& kind = QStringLiteral("earnings")) {
    CalendarItem i;
    i.kind = kind;
    i.key = i.symbol = symbol;
    i.day = day;
    i.title = symbol + QStringLiteral(": ") + kind;
    return i;
}

QDate in(int days) {
    return QDate::currentDate().addDays(days);
}

} // namespace

class TestCalendarServices : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        auto& dates = CompanyDatesService::instance();
        dates.ensure_registered_with_hub();
        for (auto* t : dates.findChildren<QTimer*>())
            if (t->interval() >= 1000)
                t->setInterval(1000); // the pause between two runs, shortened
        service().start();
    }

    // ── CompanyDatesService ──────────────────────────────────────────────────

    void a_list_is_one_run_and_dividend_days_follow() {
        QObject owner;
        QHash<QString, CompanyDates> got;
        QStringList errors;
        for (const char* s : {"AAA", "BBB", "CCC", "NOPE"}) {
            const QString topic = company_dates_topic(QLatin1String(s));
            hub().subscribe<CompanyDates>(&owner, topic, [&got](const CompanyDates& d) { got.insert(d.symbol, d); });
            hub().subscribe_errors(&owner, topic, [&errors](const QString& e) { errors << e; });
        }
        QTRY_COMPARE(runner().calls.size(), 1);
        const auto first = runner().calls.takeFirst();
        QCOMPARE(first.args.value(0), QStringLiteral("equity_research_data.py"));
        QCOMPARE(first.args.value(1), QStringLiteral("dates"));
        QStringList asked = first.args.value(2).split(QLatin1Char(','));
        asked.sort();
        QCOMPARE(asked, (QStringList{QStringLiteral("AAA"), QStringLiteral("BBB"), QStringLiteral("CCC"),
                                     QStringLiteral("NOPE")}));
        first.done(
            {true,
             tcs_answer({tcs_row(QStringLiteral("AAA"), QStringLiteral("2027-01-28")),
                         tcs_row(QStringLiteral("BBB"), {}, QStringLiteral("pending")),
                         tcs_row(QStringLiteral("CCC"), {}, QStringLiteral("known"), QStringLiteral("2027-02-01"))},
                        {QStringLiteral("NOPE")}),
             {}});
        QTRY_COMPARE(got.size(), 3);
        QCOMPARE(got.value(QStringLiteral("AAA")).earnings, QDate(2027, 1, 28));
        QVERIFY(got.value(QStringLiteral("BBB")).dividends == CompanyDates::Dividends::Pending);
        QTRY_COMPARE(errors.size(), 1);
        QVERIFY(errors.first().contains(QStringLiteral("NOPE")));
        QVERIFY(runner().calls.isEmpty()); // the rest after a pause, not at once

        // The next run asks for what is still missing, and only for that.
        QTRY_COMPARE(runner().calls.size(), 1);
        const auto second = runner().calls.takeFirst();
        QCOMPARE(second.args.value(2), QStringLiteral("BBB"));
        second.done(
            {true,
             tcs_answer({tcs_row(QStringLiteral("BBB"), {}, QStringLiteral("known"), QStringLiteral("2027-03-01"))}),
             {}});
        QTRY_COMPARE(got.value(QStringLiteral("BBB")).ex_dividend, QDate(2027, 3, 1));
    }

    void a_failed_run_is_an_error_for_everyone_asked_for() {
        QObject owner;
        QStringList errors;
        for (const char* s : {"E1", "E2"}) {
            const QString topic = company_dates_topic(QLatin1String(s));
            hub().subscribe(&owner, topic, [](const QVariant&) {});
            hub().subscribe_errors(&owner, topic, [&errors](const QString& e) { errors << e; });
        }
        QTRY_COMPARE(runner().calls.size(), 1);
        runner().calls.takeFirst().done({true, QStringLiteral("{\"error\": \"Yahoo is resting\"}"), {}});
        QTRY_COMPARE(errors.size(), 2);
        QVERIFY(errors.first().contains(QStringLiteral("resting")));
        for (const char* s : {"E1", "E2"})
            hub().unsubscribe(&owner, company_dates_topic(QLatin1String(s)));
    }

    // ── CalendarReminderService ──────────────────────────────────────────────

    void init() {
        sent().clear();
        ui::ToastService::instance().posted.clear();
        table().fail = false;
    }

    void a_reminder_set_by_hand_is_told_once() {
        const auto soon = tcs_item(QStringLiteral("HAND"), in(1)), later = tcs_item(QStringLiteral("LATER"), in(9));
        QVERIFY(!service().reminder(soon));
        QVERIFY(service().set_reminder(soon, 2).is_ok()); // since yesterday morning
        QVERIFY(service().set_reminder(later, 3).is_ok());
        QCOMPARE(*service().reminder(soon), 2);
        service().look();
        QCOMPARE(sent().size(), 1);
        QVERIFY(sent().first().title.startsWith(QStringLiteral("HAND: earnings, tomorrow (")));
        QVERIFY(sent().first().trigger == notifications::NotifTrigger::PriceAlert);
        QCOMPARE(ui::ToastService::instance().posted.size(), 1);
        service().look();
        QCOMPARE(sent().size(), 1);
        QVERIFY(table().table.at(0).told_at > 0 && table().table.at(1).told_at == 0);
        QVERIFY(service().remove_reminder(later).is_ok());
        QVERIFY(!service().reminder(later));
        QCOMPARE(table().table.size(), 1);
    }

    void nothing_is_told_twice_when_the_database_fails() {
        const auto e = tcs_item(QStringLiteral("DISK"), in(0));
        QVERIFY(service().set_reminder(e, 1).is_ok());
        table().fail = true;
        service().look();
        service().look();
        QCOMPARE(sent().size(), 1);
        QVERIFY(service().set_reminder(tcs_item(QStringLiteral("NEW"), in(3)), 1).is_err());
        table().fail = false;
    }

    void events_of_one_day_come_together() {
        for (const char* s : {"G1", "G2", "G3"})
            QVERIFY(service().set_reminder(tcs_item(QLatin1String(s), in(1)), 2).is_ok());
        QVERIFY(
            service().set_reminder(tcs_item(QStringLiteral("G1"), in(1), QStringLiteral("ex_dividend")), 2).is_ok());
        service().look();
        QCOMPARE(sent().size(), 2);
        const auto& together = sent().at(0).title.contains(QLatin1Char('3')) ? sent().at(0) : sent().at(1);
        QCOMPARE(together.message.count(QLatin1Char('\n')), 2);
    }

    void the_reminder_moves_with_the_event() {
        const auto e = tcs_item(QStringLiteral("MOVE"), in(20));
        QVERIFY(service().set_reminder(e, 1).is_ok());
        hub().publish(company_dates_topic(QStringLiteral("MOVE")),
                      QVariant::fromValue(tcs_dates(QStringLiteral("MOVE"), in(25))));
        QTRY_VERIFY(service().reminder(tcs_item(QStringLiteral("MOVE"), in(25))).has_value());
        QVERIFY(!service().reminder(e));
        // No day known at the moment: the reminder stays where it is.
        hub().publish(company_dates_topic(QStringLiteral("MOVE")),
                      QVariant::fromValue(tcs_dates(QStringLiteral("MOVE"), {})));
        QCoreApplication::processEvents();
        QVERIFY(service().reminder(tcs_item(QStringLiteral("MOVE"), in(25))).has_value());
        QVERIFY(service().remove_reminder(tcs_item(QStringLiteral("MOVE"), in(25))).is_ok());
        QTRY_VERIFY(hub().subscribers(company_dates_topic(QStringLiteral("MOVE"))).isEmpty());
    }

    void the_standing_rule() {
        auto& names = NewsSymbolDirectory::instance();
        names.held = {QStringLiteral("HOLD")};
        names.names = {{QStringLiteral("w1"), QStringLiteral("Ideas")}};
        names.lists = {{QStringLiteral("w1"), {QStringLiteral("LIST")}}};
        reminders::Standing rule;
        rule.earnings = true;
        rule.earnings_days = 2;
        QVERIFY(service().set_standing(rule).is_ok());
        QCOMPARE(names.reloads, 1); // the names had not been read yet
        names.is_loaded = true;
        emit names.dictionary_changed();
        QString asked;
        const auto both_asked_for = [&asked]() {
            for (const auto& call : std::exchange(runner().calls, {})) {
                asked += call.args.value(2) + QLatin1Char(',');
                call.done({true, tcs_answer({}), {}}); // also what earlier cases have left
            }
            return asked.contains(QStringLiteral("HOLD")) && asked.contains(QStringLiteral("LIST"));
        };
        QTRY_VERIFY(both_asked_for());
        hub().publish(company_dates_topic(QStringLiteral("HOLD")),
                      QVariant::fromValue(tcs_dates(QStringLiteral("HOLD"), in(1), in(1))));
        hub().publish(company_dates_topic(QStringLiteral("LIST")),
                      QVariant::fromValue(tcs_dates(QStringLiteral("LIST"), in(9))));
        QCoreApplication::processEvents();
        service().look();
        QCOMPARE(sent().size(), 1); // the ex-dividend day was not asked for, the other report is far
        QVERIFY(sent().first().title.startsWith(QStringLiteral("HOLD Inc. (HOLD): earnings, tomorrow")));
        service().look();
        QCOMPARE(sent().size(), 1);

        // Only the watchlist: the holding is no longer followed.
        rule.scope = QStringLiteral("w1");
        QVERIFY(service().set_standing(rule).is_ok());
        QCOMPARE(hub().subscribers(company_dates_topic(QStringLiteral("HOLD"))).size(), 0);
        QCOMPARE(hub().subscribers(company_dates_topic(QStringLiteral("LIST"))).size(), 1);
        // Moved to tomorrow.
        hub().publish(company_dates_topic(QStringLiteral("LIST")),
                      QVariant::fromValue(tcs_dates(QStringLiteral("LIST"), in(1))));
        QCoreApplication::processEvents();
        service().look();
        QCOMPARE(sent().size(), 2);
        QVERIFY(service().set_standing({}).is_ok());
        QCOMPARE(hub().subscribers(company_dates_topic(QStringLiteral("LIST"))).size(), 0);
        QVERIFY(SettingsRepository::instance()
                    .get(QStringLiteral("calendar.reminders"))
                    .value()
                    .contains(QStringLiteral("\"earnings\":false")));
    }
};

QTEST_GUILESS_MAIN(TestCalendarServices)
#include "tst_calendar_services.moc"
