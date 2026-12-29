// Unit tests for src/services/equity/ExchangeFilings.h: the answer of exchange_filings.py latest.

#include "services/equity/ExchangeFilings.h"

#include <QJsonDocument>
#include <QTest>

using namespace fincept::services::equity;

namespace {

ExchangeFilings txf_parse(const char* json) {
    return parse_exchange_filings(QJsonDocument::fromJson(QByteArray(json)).object());
}

} // namespace

class TestExchangeFilings : public QObject {
    Q_OBJECT
  private slots:
    void a_list();
    void rows_without_a_title_are_left_out();
    void a_failure();
    void only_web_links();
    void types_are_unique();
};

void TestExchangeFilings::a_list() {
    const ExchangeFilings f = txf_parse(R"({"ok": true, "symbol": "0700.HK", "company": "TENCENT",
            "source": "HKEXnews", "source_url": "https://www.hkexnews.hk/", "language": "en",
            "fetched_at": "2026-12-28T09:30:00+00:00", "count": 3, "notes": ["Last 12 months.", " "],
            "rows": [
              {"date": "2026-12-24T16:31:00+08:00", "title": " Next Day\n Disclosure Return ", "type": "buyback",
               "form": "Next Day Disclosure Returns", "url": "https://www1.hkexnews.hk/a%20b.pdf", "language": "en"},
              {"date": "2026-11-13", "title": "Third quarter results", "type": "Results", "form": "", "url": ""},
              {"date": "", "title": "Something new", "type": "sustainability", "url": "https://www1.hkexnews.hk/c.pdf"}
            ]})");
    QVERIFY(f.ok);
    QCOMPARE(f.company, QStringLiteral("TENCENT"));
    QCOMPARE(f.source, QStringLiteral("HKEXnews"));
    QCOMPARE(f.fetched_at.toUTC().time(), QTime(9, 30));
    QCOMPARE(f.notes, QStringList{QStringLiteral("Last 12 months.")});
    QCOMPARE(f.rows.size(), 3);

    QCOMPARE(f.rows[0].title, QStringLiteral("Next Day Disclosure Return"));
    QCOMPARE(f.rows[0].type, QStringLiteral("buyback"));
    QCOMPARE(f.rows[0].url, QStringLiteral("https://www1.hkexnews.hk/a%20b.pdf"));
    QVERIFY(f.rows[0].has_time);
    QCOMPARE(f.rows[0].at.offsetFromUtc(), 8 * 3600);
    QCOMPARE(f.rows[0].at.toUTC().time(), QTime(8, 31));

    QVERIFY(!f.rows[1].has_time); // the day alone: it must not move with a time zone
    QCOMPARE(f.rows[1].at.date(), QDate(2026, 11, 13));
    QCOMPARE(f.rows[1].type, QStringLiteral("results"));
    QVERIFY(f.rows[1].url.isEmpty());

    QVERIFY(!f.rows[2].at.isValid());
    QCOMPARE(f.rows[2].type, QStringLiteral("other")); // a kind this version does not know
}

void TestExchangeFilings::rows_without_a_title_are_left_out() {
    const ExchangeFilings f = txf_parse(R"({"ok": true, "rows": [{"date": "2026-12-01", "url": "https://x.org/a"}, 7]})");
    QVERIFY(f.ok);
    QVERIFY(f.rows.isEmpty());
}

void TestExchangeFilings::a_failure() {
    const ExchangeFilings f = txf_parse(R"({"ok": false, "status": "not_available", "symbol": "SAP.DE",
            "message": "The register refuses programs.", "link": "https://www.unternehmensregister.de/",
            "rows": [{"date": "2026-12-01", "title": "Not to be shown"}]})");
    QVERIFY(!f.ok);
    QCOMPARE(f.message, QStringLiteral("The register refuses programs."));
    QCOMPARE(f.link, QStringLiteral("https://www.unternehmensregister.de/"));
    QVERIFY(f.rows.isEmpty());
    QVERIFY(!parse_exchange_filings({}).ok);
}

void TestExchangeFilings::only_web_links() {
    QCOMPARE(exchange_filing_link(QStringLiteral(" http://www.cninfo.com.cn/x?id=1&t=2 ")),
             QStringLiteral("http://www.cninfo.com.cn/x?id=1&t=2"));
    for (const char* bad : {"", "file:///C:/Windows/notepad.exe", "javascript:alert(1)", "ms-settings:about",
                            "//host/a.pdf", "a.pdf", "https://"})
        QVERIFY2(exchange_filing_link(QString::fromLatin1(bad)).isEmpty(), bad);
}

void TestExchangeFilings::types_are_unique() {
    QStringList types = exchange_filing_types();
    QCOMPARE(types.removeDuplicates(), 0);
    QCOMPARE(types.last(), QStringLiteral("other"));
}

QTEST_GUILESS_MAIN(TestExchangeFilings)
#include "tst_exchange_filings.moc"
