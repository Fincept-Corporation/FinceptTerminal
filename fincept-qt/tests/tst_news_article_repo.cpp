// NewsArticleRepository on a temp-file database: articles come back as they were stored, and one whose
// feed gave no publication time stays one: last in every list by date, and not in the volume history.
#include "storage/repositories/NewsArticleRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace fincept;
using namespace fincept::services;

namespace {

constexpr qint64 kHour = 1'798'200'000 / 3600 * 3600;
constexpr bool kUndated = true;

NewsArticle article(const char* id, qint64 ts, bool undated = false) {
    NewsArticle a;
    a.id = QString::fromLatin1(id);
    a.headline = QStringLiteral("Headline ") + a.id;
    a.source = QStringLiteral("WIRE");
    a.category = QStringLiteral("MARKETS");
    a.region = QStringLiteral("US");
    a.lang = QStringLiteral("en");
    a.sort_ts = ts;
    a.undated = undated;
    return a;
}

QStringList ids(const Result<QVector<NewsArticle>>& r) {
    QStringList out;
    if (r.is_ok())
        for (const auto& a : r.value())
            out << (a.undated ? a.id + QLatin1Char('?') : a.id);
    return out;
}

bool has_undated_column() {
    auto r = Database::instance().execute(QStringLiteral("SELECT undated FROM news_articles LIMIT 1"));
    return r.is_ok();
}

} // namespace

class TstNewsArticleRepo : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    NewsArticleRepository& repo_ = NewsArticleRepository::instance();

    void store(const QVector<NewsArticle>& articles) { QVERIFY(repo_.upsert_batch(articles).is_ok()); }

    NewsArticle stored(const char* id) {
        const auto all = repo_.load_recent(0).value();
        for (const auto& a : all)
            if (a.id == QLatin1String(id))
                return a;
        return {};
    }

  private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        register_migration_v013();
        register_migration_v058();
        // A profile whose v069 did not have the column yet: the repository adds it.
        const QString early = dir_.filePath(QStringLiteral("early.db"));
        QVERIFY(Database::instance().open(early).is_ok());
        QVERIFY(!has_undated_column());
        store({article("a", kHour, kUndated)});
        QCOMPARE(ids(repo_.load_recent(0)), QStringList{"a?"});
        Database::instance().close();
        // The migration leaves a column that is there alone ...
        register_migration_v069();
        QVERIFY(Database::instance().open(early).is_ok());
        QCOMPARE(ids(repo_.load_recent(0)), QStringList{"a?"});
        Database::instance().close();
        // ... and makes it everywhere else.
        QVERIFY(Database::instance().open(dir_.filePath(QStringLiteral("new.db"))).is_ok());
        QVERIFY(has_undated_column());
    }
    void cleanupTestCase() { Database::instance().close(); }
    void cleanup() { QVERIFY(Database::instance().exec(QStringLiteral("DELETE FROM news_articles")).is_ok()); }

    void an_article_comes_back_as_it_was() {
        NewsArticle a = article("full", kHour);
        a.summary = QStringLiteral("Zürich – मुंबई");
        a.link = QStringLiteral("https://example.com/a");
        a.priority = Priority::URGENT;
        a.sentiment = Sentiment::BEARISH;
        a.sentiment_score = -0.37;
        a.sentiment_scored = true;
        a.impact = Impact::HIGH;
        a.tier = 2;
        a.threat.level = ThreatLevel::MEDIUM;
        a.threat.category = QStringLiteral("cyber");
        a.threat.confidence = 0.6;
        a.source_flag = SourceFlag::STATE_MEDIA;
        a.event_type = QStringLiteral("EARNINGS");
        a.tickers = QStringList{QStringLiteral("AAPL"), QStringLiteral("SAP.DE")};
        a.ticker_confidence = {0.9, 0.55};
        a.unverified_tickers = QStringList{QStringLiteral("XYZQ")};
        store({a, article("plain", kHour - 1)});

        const NewsArticle b = stored("full");
        QCOMPARE(b.headline, a.headline);
        QCOMPARE(b.summary, a.summary);
        QCOMPARE(b.source, a.source);
        QCOMPARE(b.region, a.region);
        QCOMPARE(b.category, a.category);
        QCOMPARE(b.link, a.link);
        QCOMPARE(b.sort_ts, a.sort_ts);
        QCOMPARE(b.priority, a.priority);
        QCOMPARE(b.sentiment, a.sentiment);
        QCOMPARE(b.sentiment_score, a.sentiment_score);
        QVERIFY(b.sentiment_scored && !b.undated);
        QCOMPARE(b.impact, a.impact);
        QCOMPARE(b.tier, a.tier);
        QCOMPARE(b.lang, a.lang);
        QCOMPARE(b.threat.level, a.threat.level);
        QCOMPARE(b.threat.category, a.threat.category);
        QCOMPARE(b.threat.confidence, a.threat.confidence);
        QCOMPARE(b.source_flag, a.source_flag);
        QCOMPARE(b.event_type, a.event_type);
        QCOMPARE(b.tickers, a.tickers);
        QCOMPARE(b.ticker_confidence, a.ticker_confidence);
        QCOMPARE(b.unverified_tickers, a.unverified_tickers);
        QVERIFY(!stored("plain").sentiment_scored); // not scored is not neutral
    }

    void an_undated_one_is_last_in_a_list_by_date() {
        store({article("old", kHour - 500), article("seen_late", kHour - 10, kUndated), article("new", kHour - 100),
               article("seen_early", kHour - 900, kUndated)});
        QCOMPARE(ids(repo_.load_recent(0)), (QStringList{"new", "old", "seen_late?", "seen_early?"}));
        QCOMPARE(ids(repo_.load_recent(0, QStringLiteral("MARKETS"))),
                 (QStringList{"new", "old", "seen_late?", "seen_early?"}));
        QVERIFY(repo_.load_recent(0, QStringLiteral("CRYPTO")).value().isEmpty());
        // A limit takes from the end, so dated ones stay; the time first seen still bounds the range.
        QCOMPARE(ids(repo_.load_recent(0, {}, 2)), (QStringList{"new", "old"}));
        QCOMPARE(ids(repo_.load_recent(0, {}, 3)), (QStringList{"new", "old", "seen_late?"}));
        QCOMPARE(ids(repo_.load_recent(kHour - 600)), (QStringList{"new", "old", "seen_late?"}));

        for (const char* id : {"seen_late", "old"})
            QCOMPARE(repo_.toggle_saved(QLatin1String(id)).value(), true);
        QCOMPARE(ids(repo_.load_saved()), (QStringList{"old", "seen_late?"}));
        QCOMPARE(ids(repo_.search_fts(QStringLiteral("seen_late"))), QStringList{"seen_late?"});
    }

    void a_publication_time_is_gained_and_never_lost() {
        store({article("x", kHour, kUndated)});
        QCOMPARE(repo_.toggle_saved(QStringLiteral("x")).value(), true);
        QVERIFY(repo_.mark_seen(QStringLiteral("x")).is_ok());
        store({article("x", kHour + 900, kUndated)}); // seen again: still the first time
        QCOMPARE(stored("x").sort_ts, kHour);
        store({article("x", kHour - 7200)}); // now with a date
        QVERIFY(!stored("x").undated);
        QCOMPARE(stored("x").sort_ts, kHour - 7200);
        store({article("x", kHour, kUndated)}); // another feed has none
        QVERIFY(!stored("x").undated);
        QCOMPARE(stored("x").sort_ts, kHour - 7200);
        store({article("x", kHour - 60)}); // a second date does not move it
        QCOMPARE(stored("x").sort_ts, kHour - 7200);
        QCOMPARE(repo_.is_saved(QStringLiteral("x")).value(), true);
        QVERIFY(repo_.load_seen_ids().value().contains(QStringLiteral("x")));
    }

    void rows_from_before_take_the_word_of_the_next_copy() {
        store({article("d", kHour - 50), article("u", kHour - 60, kUndated), article("gone", kHour - 70)});
        QVERIFY(Database::instance().exec(QStringLiteral("UPDATE news_articles SET undated = NULL")).is_ok());
        QCOMPARE(ids(repo_.load_recent(0)), (QStringList{"d", "u", "gone"})); // not known: as before
        store({article("d", kHour), article("u", kHour, kUndated)});
        QCOMPARE(ids(repo_.load_recent(0)), (QStringList{"d", "gone", "u?"}));
        QCOMPARE(stored("d").sort_ts, kHour - 50);
        QCOMPARE(stored("u").sort_ts, kHour - 60);
    }

    void an_undated_one_is_in_no_hour() {
        store({article("one", kHour + 5), article("two", kHour + 3599), article("next", kHour + 3600),
               article("first_seen_then", kHour + 10, kUndated)});
        const auto rows = repo_.hourly_counts(kHour, kHour + 3600);
        QVERIFY(rows.is_ok());
        QStringList dims;
        for (const auto& r : rows.value()) {
            QCOMPARE(r.hour_ts, kHour);
            QCOMPARE(r.count, 2);
            dims << r.dim;
        }
        dims.sort();
        QCOMPARE(dims, (QStringList{"all", "cat", "lang", "region"}));
    }
};

QTEST_GUILESS_MAIN(TstNewsArticleRepo)
#include "tst_news_article_repo.moc"
