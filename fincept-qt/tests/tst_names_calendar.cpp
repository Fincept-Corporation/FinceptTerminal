// Unit tests for the calendar of the user's names (services/equity): CompanyDates (the script's
// answer), NamesCalendar (which days, in which order), CalendarReminderRules (when to tell) and
// CalendarItem (CSV and iCalendar files).

#include "services/equity/CalendarItem.h"
#include "services/equity/CalendarReminderRules.h"
#include "services/equity/CompanyDates.h"
#include "services/equity/NamesCalendar.h"

#include <QJsonDocument>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::services::equity;

namespace {

const QDate kToday(2026, 12, 28); // a Monday

CompanyDates tnc_dates(const QString& symbol, const QDate& earnings = {}, const QDate& ex = {},
                       const QDate& paid = {}) {
    CompanyDates d;
    d.symbol = symbol;
    d.name = symbol + QStringLiteral(" Inc.");
    d.earnings = earnings;
    d.ex_dividend = ex;
    d.dividend_paid = paid;
    return d;
}

QStringList tnc_list(const QVector<NamesCalendarRow>& rows) {
    QStringList out;
    for (const auto& r : rows)
        out << QStringLiteral("%1 %2 %3").arg(r.day.toString(Qt::ISODate), r.name.symbol, r.kind);
    return out;
}

} // namespace

class TestNamesCalendar : public QObject {
    Q_OBJECT
  private slots:
    void the_scripts_answer() {
        const auto a = parse_company_dates(QJsonDocument::fromJson(R"({"rows": [
            {"symbol": "AAPL", "name": "Apple Inc.", "type": "EQUITY", "earnings_date": "2027-01-28", "earnings_end": null,
             "earnings_estimated": true, "ex_dividend_date": "2027-02-09", "dividend_pay_date": null,
             "dividend_yield_pct": 0.31, "dividends": "known"},
            {"symbol": "BRK-B", "earnings_date": "2027-03-01", "earnings_end": "2027-03-03", "earnings_estimated": true,
             "dividend_yield_pct": null, "dividends": "none"},
            {"symbol": "SPY", "type": "ETF", "earnings_date": null, "dividends": "not_covered"},
            {"symbol": "KO", "dividends": "pending"}, {"symbol": "X", "dividends": "something new"}, {"name": "no symbol"}],
            "unknown": ["NOPE"], "pending": 1})")
                                               .object());
        QCOMPARE(a.rows.size(), 5);
        QCOMPARE(a.rows[0].earnings, QDate(2027, 1, 28));
        QVERIFY(!a.rows[0].earnings_end.isValid() && a.rows[0].earnings_estimated);
        QCOMPARE(a.rows[0].ex_dividend, QDate(2027, 2, 9));
        QCOMPARE(a.rows[0].dividend_yield_pct, 0.31);
        QCOMPARE(a.rows[1].earnings_end, QDate(2027, 3, 3));
        QVERIFY(std::isnan(a.rows[1].dividend_yield_pct));
        QVERIFY(a.rows[1].dividends == CompanyDates::Dividends::None);
        QVERIFY(a.rows[2].dividends == CompanyDates::Dividends::NotCovered && !a.rows[2].earnings.isValid());
        QVERIFY(a.rows[3].dividends == CompanyDates::Dividends::Pending);
        QVERIFY(a.rows[4].dividends == CompanyDates::Dividends::Failed); // an unknown state is not "no dividend"
        QCOMPARE(a.unknown, QStringList{QStringLiteral("NOPE")});
    }

    void names_from_holdings_and_lists() {
        const auto n = merge_names({QStringLiteral("AAPL"), QStringLiteral(" msft "), QString()},
                                   {{QStringLiteral("w1"), {QStringLiteral("MSFT"), QStringLiteral("KO")}},
                                    {QStringLiteral("w2"), {QStringLiteral("KO"), QStringLiteral("KO")}}});
        QCOMPARE(n.size(), 3);
        QVERIFY(n[0].held && n[0].list_ids.isEmpty());
        QVERIFY(n[1].symbol == QLatin1String("MSFT") && n[1].held &&
                n[1].list_ids == QStringList{QStringLiteral("w1")});
        QVERIFY(!n[2].held);
        QCOMPARE(n[2].list_ids, (QStringList{QStringLiteral("w1"), QStringLiteral("w2")}));
        QVERIFY(in_scope(n[2], {}) && !in_scope(n[2], QStringLiteral("held")) && in_scope(n[2], QStringLiteral("w2")));
    }

    void order_and_filters() {
        const auto names = merge_names({QStringLiteral("ZZZ")},
                                       {{QStringLiteral("w"), {QStringLiteral("AAA"), QStringLiteral("BBB")}}});
        const QHash<QString, CompanyDates> dates{
            {QStringLiteral("AAA"), tnc_dates(QStringLiteral("AAA"), QDate(2027, 1, 5), QDate(2026, 12, 28))},
            {QStringLiteral("BBB"),
             tnc_dates(QStringLiteral("BBB"), QDate(2027, 3, 1), QDate(2026, 12, 27), QDate(2027, 1, 5))},
            {QStringLiteral("ZZZ"), tnc_dates(QStringLiteral("ZZZ"), QDate(2027, 1, 5))}};
        NamesFilter f;
        QCOMPARE(tnc_list(names_calendar(names, dates, f, kToday)),
                 (QStringList{QStringLiteral("2026-12-28 AAA ex_dividend"), QStringLiteral("2027-01-05 ZZZ earnings"),
                              QStringLiteral("2027-01-05 AAA earnings"), QStringLiteral("2027-01-05 BBB dividend")}));
        f.days = 0; // every day known, not the ones that have passed
        QCOMPARE(names_calendar(names, dates, f, kToday).size(), 5);
        f.days = 7;
        QCOMPARE(names_calendar(names, dates, f, kToday).size(), 1);
        f.days = 8;
        QCOMPARE(names_calendar(names, dates, f, kToday).size(), 4);
        f.scope = QStringLiteral("held");
        QCOMPARE(tnc_list(names_calendar(names, dates, f, kToday)),
                 QStringList{QStringLiteral("2027-01-05 ZZZ earnings")});
        f.scope = QStringLiteral("w");
        f.earnings = f.dividend_paid = false;
        QCOMPARE(names_calendar(names, dates, f, kToday).size(), 1);
        QVERIFY(names_calendar(names, {}, {}, kToday).isEmpty());
    }

    void a_window_counts_until_its_last_day() {
        const auto names = merge_names({QStringLiteral("A")}, {});
        auto d = tnc_dates(QStringLiteral("A"), QDate(2026, 12, 21));
        d.earnings_end = QDate(2026, 12, 28);
        QCOMPARE(names_calendar(names, {{QStringLiteral("A"), d}}, {}, kToday).size(), 1);
        QCOMPARE(names_calendar(names, {{QStringLiteral("A"), d}}, {}, kToday.addDays(1)).size(), 0);
        const auto item = calendar_item(names_calendar(names, {{QStringLiteral("A"), d}}, {}, kToday).first());
        QCOMPARE(item.last_day, d.earnings_end);
        QVERIFY(item.details.contains(QStringLiteral("not named the day")));
    }

    void when_a_reminder_is_told() {
        const QDate day(2027, 1, 28);
        const auto at = [](int y, int m, int d, int h, int min = 0) {
            return QDateTime(QDate(y, m, d), QTime(h, min));
        };
        QVERIFY(!reminders::is_due(day, {}, 1, at(2027, 1, 27, 7, 59)));
        QVERIFY(reminders::is_due(day, {}, 1, at(2027, 1, 27, 8)));
        QVERIFY(reminders::is_due(day, {}, 1, at(2027, 1, 28, 23, 59))); // the terminal was closed the day before
        QVERIFY(!reminders::is_due(day, {}, 1, at(2027, 1, 29, 0)));     // over: old news
        QVERIFY(!reminders::is_due(day, {}, 0, at(2027, 1, 27, 23)));
        QVERIFY(reminders::is_due(day, {}, 30, at(2026, 12, 29, 9)));
        QVERIFY(!reminders::is_due({}, {}, 1, at(2027, 1, 27, 9)));
        // An event of the early morning is told an hour before, not after it.
        const QDateTime early = at(2027, 1, 28, 5, 30);
        QVERIFY(!reminders::is_due(day, early, 0, at(2027, 1, 28, 4, 29)));
        QVERIFY(reminders::is_due(day, early, 0, at(2027, 1, 28, 4, 30)));
        QVERIFY(!reminders::is_due(day, early, 0, at(2027, 1, 28, 5, 30)));
        QVERIFY(!reminders::is_due(day, at(2027, 1, 28, 16), 0, at(2027, 1, 28, 7)));
        QVERIFY(reminders::is_due(day, at(2027, 1, 28, 16), 0, at(2027, 1, 28, 8)));
        // The same moment given in UTC.
        QCOMPARE(reminders::told_from(day, early.toUTC(), 0), early.addSecs(-3600));
    }

    void words() {
        QCOMPARE(reminders::when_text(kToday, kToday), QStringLiteral("today"));
        QCOMPARE(reminders::when_text(kToday.addDays(1), kToday), QStringLiteral("tomorrow"));
        QCOMPARE(reminders::when_text(kToday.addDays(12), kToday), QStringLiteral("in 12 days"));
        QCOMPARE(reminders::when_text(kToday.addDays(-2), kToday), QStringLiteral("2 days ago"));
        QCOMPARE(reminders::before_text(0), QStringLiteral("On the day"));
        QCOMPARE(reminders::before_text(7), QStringLiteral("7 days before"));
    }

    void standing_rule() {
        const auto names = merge_names({QStringLiteral("HELD")}, {{QStringLiteral("w"), {QStringLiteral("SEEN")}}});
        const QHash<QString, CompanyDates> dates{
            {QStringLiteral("HELD"),
             tnc_dates(QStringLiteral("HELD"), QDate(2026, 12, 31), QDate(2026, 12, 29), QDate(2026, 12, 29))},
            {QStringLiteral("SEEN"), tnc_dates(QStringLiteral("SEEN"), QDate(2026, 12, 29))}};
        const QDateTime now(kToday, QTime(9, 0));
        reminders::Standing rule;
        QVERIFY(!rule.any());
        QVERIFY(reminders::due_by_rule(rule, names, dates, now).isEmpty()); // off by default
        rule.earnings = true;
        auto due = reminders::due_by_rule(rule, names, dates, now);
        QCOMPARE(due.size(), 1);
        QCOMPARE(due.first().symbol, QStringLiteral("SEEN"));
        rule.earnings_days = 3;
        rule.ex_dividend = true;
        QCOMPARE(reminders::due_by_rule(rule, names, dates, now).size(), 3); // a payment is no reason to act
        rule.scope = QStringLiteral("held");
        QCOMPARE(reminders::due_by_rule(rule, names, dates, now).size(), 2);

        const auto back = reminders::standing_from(reminders::to_json(rule));
        QVERIFY(back.earnings && back.ex_dividend && back.earnings_days == 3 && back.ex_dividend_days == 1);
        QCOMPARE(back.scope, QStringLiteral("held"));
        QVERIFY(!reminders::standing_from({}).any());
        QCOMPARE(reminders::standing_from({{QStringLiteral("earnings_days"), 400}}).earnings_days, 30);
    }

    void spreadsheet_file() {
        CalendarItem i;
        i.kind = QStringLiteral("earnings");
        i.day = QDate(2027, 1, 28);
        i.symbol = QStringLiteral("A");
        i.title = QStringLiteral("Say \"hi\", Inc.: earnings");
        i.details = QStringLiteral("=1+1");
        CalendarItem e;
        e.kind = QStringLiteral("economic");
        e.day = QDate(2027, 1, 5);
        e.at = QDateTime(QDate(2027, 1, 5), QTime(19, 0), QTimeZone::fromSecondsAheadOfUtc(19800));
        e.title = QStringLiteral("CPI");
        const QByteArray csv = calendar_csv({i, e});
        QVERIFY(csv.startsWith("\xEF\xBB\xBF"
                               "Date,"));
        QVERIFY(csv.contains("\r\n2027-01-28,,,Earnings,A,\"Say \"\"hi\"\", Inc.: earnings\",'=1+1\r\n"));
        QVERIFY(csv.contains("\r\n2027-01-05,,2027-01-05 13:30,Economic event,,CPI,\r\n"));
    }

    void calendar_file() {
        const QDateTime now(QDate(2026, 12, 28), QTime(10, 0), QTimeZone::UTC);
        CalendarItem day;
        day.kind = QStringLiteral("ex_dividend");
        day.key = QStringLiteral("KO");
        day.day = QDate(2026, 12, 31);
        day.title = QStringLiteral("Coca-Cola; Inc, \\ (KO)");
        day.details = QStringLiteral("one\ntwo");
        CalendarItem window = day;
        window.kind = QStringLiteral("earnings");
        window.last_day = QDate(2027, 1, 4);
        CalendarItem moment = day;
        moment.kind = QStringLiteral("economic");
        moment.at = QDateTime(QDate(2027, 1, 5), QTime(13, 30), QTimeZone::UTC);
        moment.title = QString(60, QChar(0x4E2D)); // three bytes each
        const QByteArray ics = calendar_ics({day, window, moment}, now);
        QVERIFY(ics.startsWith("BEGIN:VCALENDAR\r\nVERSION:2.0\r\n") && ics.endsWith("END:VCALENDAR\r\n"));
        QCOMPARE(ics.count("BEGIN:VEVENT"), 3);
        QVERIFY(ics.contains("DTSTART;VALUE=DATE:20261231\r\nDTEND;VALUE=DATE:20270101\r\n"));
        QVERIFY(ics.contains("DTSTART;VALUE=DATE:20261231\r\nDTEND;VALUE=DATE:20270105\r\n"));
        QVERIFY(ics.contains("DTSTART:20270105T133000Z\r\nDTEND:20270105T140000Z\r\n"));
        QVERIFY(ics.contains("SUMMARY:Coca-Cola\\; Inc\\, \\\\ (KO)\r\n"));
        QVERIFY(ics.contains("DESCRIPTION:one\\ntwo\r\n"));
        QVERIFY(ics.contains("DTSTAMP:20261228T100000Z\r\n"));
        QSet<QByteArray> ids;
        for (const QByteArray& line : ics.split('\n')) {
            QVERIFY(line.size() <= 76);                        // 75 and the carriage return
            QVERIFY(QString::fromUtf8(line).toUtf8() == line); // no character cut in two
            if (line.startsWith("UID:"))
                ids.insert(line);
        }
        QCOMPARE(ids.size(), 3);
        QVERIFY(QByteArray(ics).replace("\r\n ", "").contains(QString(60, QChar(0x4E2D)).toUtf8()));
        QCOMPARE(calendar_ics({day}, now), calendar_ics({day}, now));
        QVERIFY(calendar_ics({CalendarItem{}}, now).indexOf("VEVENT") < 0);
    }
};

QTEST_GUILESS_MAIN(TestNamesCalendar)
#include "tst_names_calendar.moc"
