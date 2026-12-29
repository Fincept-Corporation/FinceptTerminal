// FiiDiiMath: NSE's daily FII / DII answer, and sums that do not hide missing days.

#include "services/options/FiiDiiMath.h"

#include <QJsonDocument>
#include <QTest>

#include <cmath>

using namespace fincept::services::options;

namespace {

QJsonArray json(const char* text) {
    return QJsonDocument::fromJson(text).array();
}

FiiDiiDay day(const char* iso, double fii, double dii) {
    FiiDiiDay d;
    d.date_iso = QString::fromLatin1(iso);
    d.fii_net = fii;
    d.dii_net = dii;
    return d;
}

/// NSE in December 2026: weekends and Christmas Day.
bool session(const QDate& d) {
    return d.dayOfWeek() < 6 && d != QDate(2026, 12, 25);
}

bool near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

} // namespace

class TstFiiDii : public QObject {
    Q_OBJECT

  private slots:
    void the_exchanges_answer() {
        // As received from NSE on 28 December 2026.
        const auto d = fii_dii_from_nse(json(
            R"([{"buyValue":"14492.91","category":"DII","date":"24-Dec-2026","netValue":"2211.2","sellValue":"12281.71"},
                {"buyValue":"7177.25","category":"FII/FPI","date":"24-Dec-2026","netValue":"-1855.15","sellValue":"9032.4"}])"));
        QVERIFY(d.has_value());
        QCOMPARE(d->date_iso, QStringLiteral("2026-12-24"));
        QVERIFY(near(d->fii_buy, 7177.25) && near(d->fii_sell, 9032.4) && near(d->fii_net, -1855.15));
        QVERIFY(near(d->dii_buy, 14492.91) && near(d->dii_sell, 12281.71) && near(d->dii_net, 2211.2));
        // Its older form: asterisks, group separators, numbers.
        QVERIFY(fii_dii_from_nse(json(
            R"([{"category":"DII **","date":"01-Jan-2027","buyValue":"1,14,492.91","sellValue":1,"netValue":"1,14,491.91"},
                {"category":"FII/FPI *","date":"01-Jan-2027","buyValue":0,"sellValue":0,"netValue":0}])")));
    }

    void half_an_answer_is_none() {
        QVERIFY(!fii_dii_from_nse({}));
        QVERIFY(!fii_dii_from_nse(
            json(R"([{"category":"DII","date":"24-Dec-2026","buyValue":"1","sellValue":"1","netValue":"0"}])")));
        const char* const two = R"([{"category":"DII","date":"%1","buyValue":"%2","sellValue":"1","netValue":"0"},
                                    {"category":"FII/FPI","date":"24-Dec-2026","buyValue":"1","sellValue":"1","netValue":"0"}])";
        const auto with = [two](const char* date, const char* buy) {
            return fii_dii_from_nse(
                json(QString::fromLatin1(two).arg(QLatin1String(date), QLatin1String(buy)).toUtf8()));
        };
        QVERIFY(with("24-Dec-2026", "1"));
        QVERIFY(!with("23-Dec-2026", "1")); // two days
        QVERIFY(!with("", "1") && !with("24-13-2026", "1"));
        QVERIFY(!with("24-Dec-2026", "-") && !with("24-Dec-2026", "") && !with("24-Dec-2026", "nan")); // not a zero
    }

    void sums_over_sessions() {
        const QVector<FiiDiiDay> rows = {day("2026-12-18", 1, 10), day("2026-12-21", 2, 20), day("2026-12-22", 3, 30),
                                         day("2026-12-23", 4, 40), day("2026-12-24", 5, 50), day("2026-12-28", 6, 60)};
        // Five sessions back from Monday the 28th, over Christmas and two weekends.
        FiiDiiSum s = fii_dii_sum(rows, QDate(2026, 1, 1), 5, session);
        QVERIFY(s.missing.isEmpty() && s.sessions == 5);
        QVERIFY(near(s.fii, 20) && near(s.dii, 200));
        s = fii_dii_sum(rows, QDate(2026, 12, 18), 0, session);
        QVERIFY(s.missing.isEmpty() && s.sessions == 6 && near(s.fii, 21));
        // Since the first of the month, thirteen sessions are not there.
        s = fii_dii_sum(rows, QDate(2026, 12, 1), 0, session);
        QCOMPARE(s.missing.size(), 13);
        QCOMPARE(s.missing.first(), QDate(2026, 12, 1));
        QCOMPARE(s.missing.last(), QDate(2026, 12, 17));
        QCOMPARE(s.sessions, 19);
    }

    void a_gap_is_named_and_a_special_session_counts() {
        QVector<FiiDiiDay> rows = {day("2026-12-24", 5, 50), day("2026-12-21", 2, 20), day("2026-12-28", 6, 60)};
        FiiDiiSum s = fii_dii_sum(rows, QDate(2026, 1, 1), 5, session);
        QCOMPARE(s.missing, (QVector<QDate>{QDate(2026, 12, 22), QDate(2026, 12, 23)}));
        // A Saturday session the calendar does not know: its row counts all the same.
        rows = {day("2026-12-25", 1, 1), day("2026-12-26", 2, 2)};
        s = fii_dii_sum(rows, QDate(2026, 1, 1), 2, session);
        QVERIFY(s.missing.isEmpty() && near(s.fii, 3));
        QVERIFY(fii_dii_sum({}, QDate(2026, 1, 1), 5, session).sessions == 0);
        QVERIFY(fii_dii_sum(rows, QDate(), 5, session).sessions == 0);
    }
};

QTEST_APPLESS_MAIN(TstFiiDii)
#include "tst_fii_dii.moc"
