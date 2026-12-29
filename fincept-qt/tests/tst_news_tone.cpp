// Unit tests for src/services/equity/NewsTone.h: which headlines of a company are scored, and what
// their tone adds up to.

#include "services/equity/NewsTone.h"

#include <QDateTime>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::services::equity;

namespace {

const QDateTime kTntNow(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::UTC);

NewsArticle tnt_scored(double score, double days_old, bool dated = true) {
    NewsArticle a;
    a.scored = true;
    a.sentiment_score = score;
    a.sentiment = score > 0.05    ? QStringLiteral("BULLISH")
                  : score < -0.05 ? QStringLiteral("BEARISH")
                                  : QStringLiteral("NEUTRAL");
    if (dated)
        a.published_date = kTntNow.addSecs(-qint64(days_old * 86400)).toString(Qt::ISODate);
    return a;
}

NewsArticle tnt_headline(const char* title, const char* edition) {
    NewsArticle a;
    a.title = QString::fromUtf8(title);
    a.language = QLatin1String(edition);
    read_language(a);
    return a;
}

} // namespace

class TstNewsTone : public QObject {
    Q_OBJECT
  private slots:
    void only_english_is_scored() {
        QVERIFY(tnt_headline("Apple shares rise after the company beats estimates", "en").scored);
        QVERIFY(
            tnt_headline("Apple shares rise after the company beats estimates", "").scored); // Yahoo's feed names none
        const auto german = tnt_headline("SAP-Aktie bricht nach Gewinnwarnung ein und reißt den DAX mit", "de");
        QCOMPARE(german.language, QStringLiteral("de"));
        QVERIFY(!german.scored);
        QVERIFY(!tnt_headline("トヨタ、純利益が過去最高 通期予想を上方修正", "ja").scored);
        QVERIFY(!tnt_headline("삼성전자 영업이익 급감", "ko").scored);
        QVERIFY(!tnt_headline("Petrobras tem prejuízo no trimestre e corta dividendos", "pt").scored);
    }

    void an_edition_only_hints() {
        // English news about a German company, from its home edition.
        const auto a =
            tnt_headline("SAP shares fall after the company cuts its outlook for the year and the CEO leaves", "de");
        QCOMPARE(a.language, QStringLiteral("en"));
        QVERIFY(a.scored);
        // Names alone: the edition decides.
        QVERIFY(!tnt_headline("Siemens Energy Dax", "de").scored);
    }

    void what_is_not_scored_is_not_neutral() {
        QVector<NewsArticle> news{tnt_scored(0.6, 0), tnt_scored(0.2, 0)};
        for (int i = 0; i < 8; ++i)
            news << tnt_headline("トヨタ、純利益が過去最高", "ja");
        const auto t = news_tone(news, kTntNow.toSecsSinceEpoch());
        QCOMPARE(t.scored(), 2);
        QCOMPARE(t.not_scored, 8);
        QVERIFY(std::abs(t.mean - 0.4) < 1e-12); // was 0.08 with eight zeros in it
        QVERIFY(std::abs(t.by_recency - 0.4) < 1e-12);
        QCOMPARE(t.confidence, 1.0);
    }

    void nothing_scored_is_no_tone() {
        const auto t = news_tone({tnt_headline("トヨタ、純利益が過去最高", "ja")}, kTntNow.toSecsSinceEpoch());
        QCOMPARE(t.scored(), 0);
        QCOMPARE(t.not_scored, 1);
        QVERIFY(std::isnan(t.mean) && std::isnan(t.by_recency));
        QCOMPARE(t.confidence, 0.0);
        QCOMPARE(news_tone({}, 0).not_scored, 0);
    }

    void recent_headlines_count_more() {
        // Three days old: half the weight. (1 x 0.9 + 0.5 x -0.6) / 1.5 = 0.4; the plain mean is 0.15.
        const auto t = news_tone({tnt_scored(0.9, 0), tnt_scored(-0.6, 3)}, kTntNow.toSecsSinceEpoch());
        QVERIFY(std::abs(t.by_recency - 0.4) < 1e-9);
        QVERIFY(std::abs(t.mean - 0.15) < 1e-12);
        QCOMPARE(t.bullish, 1);
        QCOMPARE(t.bearish, 1);
        // Without a date it counts as three days old.
        QVERIFY(std::abs(
                    news_tone({tnt_scored(0.9, 0), tnt_scored(-0.6, 0, false)}, kTntNow.toSecsSinceEpoch()).by_recency -
                    0.4) < 1e-9);
    }

    void confidence_is_the_share_with_a_direction() {
        const auto t = news_tone({tnt_scored(0.5, 0), tnt_scored(0.0, 0), tnt_scored(0.0, 0), tnt_scored(-0.4, 0)},
                                 kTntNow.toSecsSinceEpoch());
        QCOMPARE(t.neutral, 2);
        QCOMPARE(t.confidence, 0.5);
    }
};

QTEST_GUILESS_MAIN(TstNewsTone)
#include "tst_news_tone.moc"
