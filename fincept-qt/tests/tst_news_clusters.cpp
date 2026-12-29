// Unit tests for src/services/news/NewsClusterService: a report without a publication time says
// nothing about when a story moved.

#include "services/news/NewsClusterService.h"

#include <QDateTime>
#include <QTest>

using namespace fincept::services;

namespace {

NewsArticle tnc_report(const char* id, const char* headline, const char* source, int minutes_ago,
                       bool undated = false) {
    NewsArticle a;
    a.id = QLatin1String(id);
    a.headline = QLatin1String(headline);
    a.source = QLatin1String(source);
    a.category = QStringLiteral("MARKETS");
    a.sort_ts = QDateTime::currentSecsSinceEpoch() - minutes_ago * 60;
    a.undated = undated;
    return a;
}

constexpr const char* kTncRates = "Central bank raises interest rates sharply";

} // namespace

class TstNewsClusters : public QObject {
    Q_OBJECT
  private slots:
    void a_report_first_seen_now_does_not_make_a_story_new() {
        // Three dated reports four and five hours old; two feeds without times are read just now.
        const auto stories =
            cluster_articles({tnc_report("a", kTncRates, "A", 300), tnc_report("b", kTncRates, "B", 290),
                              tnc_report("c", kTncRates, "C", 240), tnc_report("d", kTncRates, "D", 0, true),
                              tnc_report("e", kTncRates, "E", 0, true)});
        QCOMPARE(stories.size(), 1);
        const NewsCluster& s = stories.first();
        QCOMPARE(s.articles.size(), 5);
        QCOMPARE(s.source_count, 5);
        QCOMPARE(s.velocity, QStringLiteral("falling")); // was "rising"
        QVERIFY(!s.undated);
        QVERIFY(std::abs(QDateTime::currentSecsSinceEpoch() - s.latest_sort_ts - 240 * 60) <= 2);
        QCOMPARE(s.lead_article.id, QStringLiteral("c")); // the newest that has a time
    }

    void two_reports_in_two_hours_are_a_rising_story() {
        const auto stories =
            cluster_articles({tnc_report("a", kTncRates, "A", 30), tnc_report("b", kTncRates, "B", 10)});
        QCOMPARE(stories.first().velocity, QStringLiteral("rising"));
    }

    void undated_stories_come_last_and_say_so() {
        const auto stories = cluster_articles(
            {tnc_report("u", "Factory output figures released by ministry", "U", 0, true),
             tnc_report("old", kTncRates, "A", 600), tnc_report("new", "Airline orders forty wide body jets", "B", 5)});
        QCOMPARE(stories.size(), 3);
        QCOMPARE(stories[0].id, QStringLiteral("cnew"));
        QCOMPARE(stories[1].id, QStringLiteral("cold"));
        QCOMPARE(stories[2].id, QStringLiteral("cu")); // was first, as the newest
        QVERIFY(stories[2].undated && !stories[1].undated);
        QCOMPARE(stories[2].velocity, QStringLiteral("stable"));
    }

    void nothing_to_group() { QVERIFY(cluster_articles({}).isEmpty()); }
};

QTEST_GUILESS_MAIN(TstNewsClusters)
#include "tst_news_clusters.moc"
