// Unit tests for src/services/equity/FilingCompare.h: the filing of a year before.

#include "services/equity/FilingCompare.h"

#include <QTest>

using fincept::services::equity::year_before;

namespace {

QJsonObject tfc_report(const char* form, const char* period, const char* filed) {
    return {{QStringLiteral("form"), QString::fromLatin1(form)},
            {QStringLiteral("period"), QString::fromLatin1(period)},
            {QStringLiteral("filed"), QString::fromLatin1(filed)},
            {QStringLiteral("url"), QString::fromLatin1(form) + QLatin1Char('/') + QString::fromLatin1(filed)}};
}

QString tfc_before(const QJsonArray& reports, const char* url) {
    return year_before(reports, QString::fromLatin1(url)).value(QLatin1String("url")).toString();
}

} // namespace

class TestFilingCompare : public QObject {
    Q_OBJECT
  private slots:
    void the_same_period_a_year_before() {
        const QJsonArray reports = {
            tfc_report("10-Q", "2026-06-27", "2026-07-31"), tfc_report("10-Q", "2026-03-28", "2026-05-01"),
            tfc_report("10-K", "2025-09-27", "2025-10-31"), tfc_report("10-Q", "2025-06-28", "2025-08-01"),
            tfc_report("10-Q", "2025-03-29", "2025-05-02"), tfc_report("10-K", "2024-09-28", "2024-11-01"),
            tfc_report("10-K", "2023-09-30", "2023-11-03"),
        };
        QCOMPARE(tfc_before(reports, "10-K/2025-10-31"), QStringLiteral("10-K/2024-11-01"));
        QCOMPARE(tfc_before(reports, "10-Q/2026-07-31"), QStringLiteral("10-Q/2025-08-01")); // not the last quarter's
        QCOMPARE(tfc_before(reports, "10-Q/2026-05-01"), QStringLiteral("10-Q/2025-05-02"));
        QCOMPARE(tfc_before(reports, "10-K/2023-11-03"), QString()); // the first one
        QCOMPARE(tfc_before(reports, "10-K/1999-01-01"), QString()); // not in the list
        QCOMPARE(tfc_before({}, ""), QString());
    }

    void a_gap_is_not_bridged() {
        const QJsonArray reports = {tfc_report("20-F", "2025-12-31", "2026-04-15"),
                                    tfc_report("20-F", "2023-12-31", "2024-04-18")};
        QCOMPARE(tfc_before(reports, "20-F/2026-04-15"), QString());
    }

    void forms_and_dates() {
        QJsonArray reports = {tfc_report("10-K", "2002-12-31", "2003-03-10"),
                              tfc_report("10-K405", "2001-12-31", "2002-03-20")};
        QCOMPARE(tfc_before(reports, "10-K/2003-03-10"), QStringLiteral("10-K405/2002-03-20"));
        // A proxy statement for a meeting six weeks later than last year's.
        reports = {tfc_report("DEF 14A", "2026-04-28", "2026-03-10"),
                   tfc_report("DEF 14A", "2025-03-14", "2025-02-01")};
        QCOMPARE(tfc_before(reports, "DEF 14A/2026-03-10"), QStringLiteral("DEF 14A/2025-02-01"));
        // No period stated: by the day of filing.
        reports = {tfc_report("10-K", "", "2026-02-20"), tfc_report("10-K", "", "2025-02-18")};
        QCOMPARE(tfc_before(reports, "10-K/2026-02-20"), QStringLiteral("10-K/2025-02-18"));
    }
};

QTEST_GUILESS_MAIN(TestFilingCompare)
#include "tst_filing_compare.moc"
