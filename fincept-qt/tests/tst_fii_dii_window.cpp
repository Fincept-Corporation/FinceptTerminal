// src/screens/dashboard/widgets/FiiDiiWindow.h: the sessions the FII / DII tile shows and adds up.
#include "screens/dashboard/widgets/FiiDiiWindow.h"

#include <QtTest>

#include <cmath>

using fincept::screens::widgets::fii_dii_window;
using fincept::screens::widgets::FiiDiiWindow;
using fincept::services::options::FiiDiiDay;

namespace {

/// Weekdays of December 2026 but Christmas Day.
bool session(const QDate& d) {
    return d.dayOfWeek() < 6 && d != QDate(2026, 12, 25);
}

QVector<FiiDiiDay> stored(const QVector<int>& december_days) {
    QVector<FiiDiiDay> rows;
    for (const int d : december_days) {
        FiiDiiDay day;
        day.date_iso = QDate(2026, 12, d).toString(Qt::ISODate);
        day.fii_net = d;
        day.dii_net = -d;
        rows.append(day);
    }
    return rows;
}

/// "18 21 -- 23": the days shown, two dashes for one that is not stored.
QString shown(const FiiDiiWindow& w) {
    QStringList out;
    for (const FiiDiiDay& d : w.days)
        out << (std::isfinite(d.fii_net) ? d.date_iso.right(2) : QStringLiteral("--"));
    return out.join(QLatin1Char(' '));
}

} // namespace

class TstFiiDiiWindow : public QObject {
    Q_OBJECT

  private slots:
    void every_session_is_there() {
        // Over a weekend and a holiday, which are no sessions.
        const FiiDiiWindow w = fii_dii_window(stored({17, 18, 21, 22, 23, 24, 28}), 5, session);
        QCOMPARE(shown(w), QStringLiteral("21 22 23 24 28"));
        QVERIFY(w.missing.isEmpty());
        QCOMPARE(w.summed, 5);
        QCOMPARE(w.fii, 118.0);
        QCOMPARE(w.dii, -118.0);
    }

    void a_total_never_reaches_across_a_gap() {
        const FiiDiiWindow w = fii_dii_window(stored({18, 21, 23, 24, 28}), 6, session);
        QCOMPARE(shown(w), QStringLiteral("18 21 -- 23 24 28"));
        QCOMPARE(w.missing, QVector<QDate>{QDate(2026, 12, 22)});
        QCOMPARE(w.summed, 3); // the sessions since
        QCOMPARE(w.fii, 75.0);
    }

    void the_session_before_the_last_is_missing() {
        const FiiDiiWindow w = fii_dii_window(stored({22, 23, 28}), 5, session);
        QCOMPARE(shown(w), QStringLiteral("22 23 -- 28"));
        QCOMPARE(w.missing, (QVector<QDate>{QDate(2026, 12, 21), QDate(2026, 12, 24)}));
        QCOMPARE(w.summed, 1);
        QCOMPARE(w.fii, 28.0);
    }

    void a_terminal_that_has_just_begun() {
        const FiiDiiWindow w = fii_dii_window(stored({28}), 10, session);
        QCOMPARE(shown(w), QStringLiteral("28"));
        QCOMPARE(w.missing.size(), 9);
        QCOMPARE(w.summed, 1);
        QCOMPARE(w.fii, 28.0);
    }

    void days_of_earlier_weeks_are_not_among_the_last_sessions() {
        const FiiDiiWindow w = fii_dii_window(stored({1, 8, 15, 22, 28}), 5, session);
        QCOMPARE(shown(w), QStringLiteral("22 -- -- 28"));
        QCOMPARE(w.missing.size(), 3);
        QCOMPARE(w.summed, 1);
    }

    void a_session_on_a_saturday_counts() {
        const FiiDiiWindow w = fii_dii_window(stored({23, 24, 26, 28}), 4, session);
        QCOMPARE(shown(w), QStringLiteral("23 24 26 28"));
        QVERIFY(w.missing.isEmpty());
        QCOMPARE(w.summed, 4);
    }

    void thirty_sessions_fit() {
        QVector<FiiDiiDay> rows;
        for (QDate d(2026, 11, 2); d <= QDate(2026, 12, 28); d = d.addDays(1)) {
            if (!session(d))
                continue;
            FiiDiiDay day;
            day.date_iso = d.toString(Qt::ISODate);
            day.fii_net = 1;
            rows.append(day);
        }
        QVERIFY(rows.size() > 30);
        const FiiDiiWindow w = fii_dii_window(rows, 30, session);
        QCOMPARE(w.days.size(), 30);
        QCOMPARE(w.summed, 30);
        QCOMPARE(w.fii, 30.0);
        QVERIFY(w.missing.isEmpty());
    }

    void nothing_stored() {
        for (const FiiDiiWindow& w : {fii_dii_window({}, 10, session), fii_dii_window(stored({28}), 0, session)}) {
            QVERIFY(w.days.isEmpty() && w.missing.isEmpty());
            QCOMPARE(w.summed, 0);
        }
    }
};

QTEST_APPLESS_MAIN(TstFiiDiiWindow)
#include "tst_fii_dii_window.moc"
