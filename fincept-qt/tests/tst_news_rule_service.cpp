// NewsRuleService over the real hub, with the database, the news service and the notification
// services replaced by tests/news_rule_stubs: what is told at launch and what is not, that an
// article is told once, and when the service asks for news. Which article fires which rule is
// tested in tst_news_rules.cpp.

#include "datahub/DataHub.h"
#include "services/instruments/InstrumentResolver.h"
#include "services/news/NewsMonitorService.h"
#include "services/news/NewsRuleService.h"
#include "services/news/NewsSymbolDirectory.h"
#include "services/news/NewsVolumeBaseline.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/NewsAnalyticsRepository.h"
#include "storage/repositories/NewsArticleRepository.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/notifications/NotificationService.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

using namespace fincept;
using namespace fincept::services;

namespace {

const QString kTopic = QStringLiteral("news:general");
const QString kMemoryKey = QStringLiteral("news_rules.notified");
const QString kSwitchKey = QStringLiteral("notifications.news_monitors");

NewsRuleService& service() {
    return NewsRuleService::instance();
}
NewsService& news() {
    return NewsService::instance();
}
datahub::DataHub& hub() {
    return datahub::DataHub::instance();
}
QVector<notifications::NotificationRequest>& sent() {
    return notifications::NotificationService::instance().sent;
}
QStringList titles() {
    QStringList out;
    for (const auto& n : sent())
        out << n.title;
    return out;
}

/// The workers are done and what they handed back has arrived.
void settle() {
    for (int i = 0; i < 4; ++i) {
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
    }
}

bool watching() {
    const auto* timer = service().findChild<QTimer*>();
    return timer && timer->isActive();
}

/// What the service does once a minute.
void minute_passes() {
    QMetaObject::invokeMethod(service().findChild<QTimer*>(), "timeout", Qt::DirectConnection);
}

NewsArticle article(const QString& id, const QString& headline, int minutes_old = 5) {
    NewsArticle a;
    a.id = id;
    a.headline = headline;
    a.source = QStringLiteral("Wire");
    a.category = QStringLiteral("MARKETS");
    a.region = QStringLiteral("US");
    a.lang = QStringLiteral("en");
    a.sort_ts = QDateTime::currentSecsSinceEpoch() - minutes_old * 60;
    return a;
}

void publish(const QVector<NewsArticle>& articles) {
    hub().publish(kTopic, QVariant::fromValue(articles));
    settle();
}

NewsMonitor monitor(const QString& id, const QString& word, bool enabled = true) {
    NewsMonitor m;
    m.id = id;
    m.label = word;
    m.keywords = {word};
    m.enabled = enabled;
    return m;
}

void set_monitors(const QVector<NewsMonitor>& monitors) {
    NewsMonitorService::instance().set_monitors(monitors);
    settle();
}

NewsSavedSearchRow search(const QString& id, const QString& name, const char* alert) {
    NewsSavedSearchRow row;
    row.id = id;
    row.name = name;
    row.state_json = QStringLiteral("{}");
    row.alert_json = QString::fromUtf8(alert);
    return row;
}

/// Counts what it is asked for; a test answers in its place.
class CountingProducer : public datahub::Producer {
  public:
    QStringList topic_patterns() const override { return {kTopic}; }
    void refresh(const QStringList& topics) override { asked += static_cast<int>(topics.size()); }

    int asked = 0;
};

} // namespace

class TstNewsRuleService : public QObject {
    Q_OBJECT

    CountingProducer producer_;
    QStringList told_before_the_first_fetch_;

  private slots:
    void initTestCase();
    void cleanup();
    void cleanupTestCase();

    void at_launch_only_fresh_and_unseen_news_is_told();
    void the_same_list_again_tells_nothing();
    void a_partial_list_waits_for_the_complete_one();
    void switched_off_is_silent_and_not_made_up_for();
    void several_matches_are_one_notification();
    void a_rule_made_later_hears_of_later_news();
    void without_a_rule_nothing_is_watched();
    void an_alert_finds_the_company_under_its_other_listing();
    void an_unknown_code_stays_out_of_the_tagger();
    void a_volume_spike_is_told_once();
    void news_is_asked_for_only_when_nobody_fetched_it();
    void saved_searches_reach_the_database();
};

/// A launch with an earlier session behind it: this happens once per run.
void TstNewsRuleService::initTestCase() {
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QJsonObject memory;
    memory.insert(QStringLiteral("fed:told"), now - 600);
    SettingsRepository::instance().set(kMemoryKey,
                                       QString::fromUtf8(QJsonDocument(memory).toJson(QJsonDocument::Compact)));
    NewsArticleRepository::instance().stored = {{QStringLiteral("stored"), now - 600}};
    NewsAnalyticsRepository::instance().rows = {search(QStringLiteral("plain"), QStringLiteral("Plain search"), "{}")};
    set_monitors({monitor(QStringLiteral("fed"), QStringLiteral("Fed")),
                  monitor(QStringLiteral("off"), QStringLiteral("Oil"), false)});
    hub().register_producer(&producer_);

    // The News screen shows stored articles until the first fetch is in.
    publish({article(QStringLiteral("stored"), QStringLiteral("Fed chair resigns"), 10)});
    service().start();
    service().start(); // the screen starts it too
    QTRY_VERIFY(watching());
    settle();
    told_before_the_first_fetch_ = titles();
}

void TstNewsRuleService::cleanup() {
    news().running = false;
    NewsVolumeBaselines::scores().clear();
    SettingsRepository::instance().set(kSwitchKey, QStringLiteral("1"));
    for (const auto& row : service().saved_searches())
        if (row.id != QLatin1String("plain"))
            service().remove_search(row.id);
    set_monitors({monitor(QStringLiteral("fed"), QStringLiteral("Fed"))});
    sent().clear();
    ui::ToastService::instance().posted.clear();
}

void TstNewsRuleService::cleanupTestCase() {
    hub().unregister_producer(&producer_);
}

void TstNewsRuleService::at_launch_only_fresh_and_unseen_news_is_told() {
    QCOMPARE(told_before_the_first_fetch_, QStringList());
    QCOMPARE(service().saved_searches().size(), 1);

    news().current_list = true;
    NewsArticle undated = article(QStringLiteral("undated"), QStringLiteral("Fed history explained"));
    undated.undated = true;
    publish({
        article(QStringLiteral("fresh"), QStringLiteral("Fed holds rates")),
        article(QStringLiteral("told"), QStringLiteral("Fed governor speaks"), 10),
        article(QStringLiteral("stored"), QStringLiteral("Fed chair resigns"), 10),
        article(QStringLiteral("late"), QStringLiteral("Fed watchers wait"), 45),
        article(QStringLiteral("oil"), QStringLiteral("Oil climbs")), // its monitor is off
        undated,
    });
    QCOMPARE(titles(), QStringList({QStringLiteral("WATCH \"Fed\": Fed holds rates")}));
    QCOMPARE(sent().first().trigger, notifications::NotifTrigger::NewsRule);
    QCOMPARE(sent().first().level, notifications::NotifLevel::Alert);
    QCOMPARE(ui::ToastService::instance().posted.size(), 1);

    // Written down for the next start, beside what the last session told.
    const auto memory = SettingsRepository::instance().get(kMemoryKey);
    const QJsonObject keys = QJsonDocument::fromJson(memory.value().toUtf8()).object();
    QVERIFY(keys.contains(QStringLiteral("fed:fresh")));
    QVERIFY(keys.contains(QStringLiteral("fed:told")));
}

void TstNewsRuleService::the_same_list_again_tells_nothing() {
    const QVector<NewsArticle> list = {article(QStringLiteral("again"), QStringLiteral("Fed trims balance sheet"))};
    publish(list);
    QCOMPARE(sent().size(), 1);
    publish(list);
    publish(list);
    QCOMPARE(sent().size(), 1);
}

void TstNewsRuleService::a_partial_list_waits_for_the_complete_one() {
    news().running = true;
    publish({article(QStringLiteral("part"), QStringLiteral("Fed cuts rates"))});
    QCOMPARE(titles(), QStringList());
    news().running = false;
    publish({article(QStringLiteral("part"), QStringLiteral("Fed cuts rates")),
             article(QStringLiteral("rest"), QStringLiteral("Dollar slides"))});
    QCOMPARE(titles(), QStringList({QStringLiteral("WATCH \"Fed\": Fed cuts rates")}));
}

void TstNewsRuleService::switched_off_is_silent_and_not_made_up_for() {
    QVERIFY(NewsRuleService::notifications_on());
    SettingsRepository::instance().set(kSwitchKey, QStringLiteral("0"));
    QVERIFY(!NewsRuleService::notifications_on());
    const QVector<NewsArticle> list = {article(QStringLiteral("quiet"), QStringLiteral("Fed staff paper"))};
    publish(list);
    QCOMPARE(titles(), QStringList());

    NewsRuleService::turn_notifications_on();
    QVERIFY(NewsRuleService::notifications_on());
    publish(list);
    QCOMPARE(titles(), QStringList());
}

void TstNewsRuleService::several_matches_are_one_notification() {
    QVector<NewsArticle> list;
    for (int i = 0; i < 7; ++i)
        list.append(article(QStringLiteral("many%1").arg(i), QStringLiteral("Fed story %1").arg(i), i + 1));
    publish(list);
    QCOMPARE(titles(), QStringList({QStringLiteral("WATCH \"Fed\": 7 new articles")}));
    const QStringList lines = sent().first().message.split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 6);
    QCOMPARE(lines.first(), QStringLiteral("Fed story 0 (Wire)")); // the newest
    QCOMPARE(lines.last(), QStringLiteral("and 2 more"));
}

void TstNewsRuleService::a_rule_made_later_hears_of_later_news() {
    const NewsArticle seen = article(QStringLiteral("oil1"), QStringLiteral("Oil slips"));
    publish({seen});
    set_monitors(
        {monitor(QStringLiteral("fed"), QStringLiteral("Fed")), monitor(QStringLiteral("oil"), QStringLiteral("Oil"))});
    publish({seen});
    QCOMPARE(titles(), QStringList());
    publish({seen, article(QStringLiteral("oil2"), QStringLiteral("Oil jumps"))});
    QCOMPARE(titles(), QStringList({QStringLiteral("WATCH \"Oil\": Oil jumps")}));
}

void TstNewsRuleService::without_a_rule_nothing_is_watched() {
    set_monitors({});
    QVERIFY(!watching());
    const NewsArticle between = article(QStringLiteral("between"), QStringLiteral("Fed pauses"));
    publish({between});
    QCOMPARE(titles(), QStringList());

    // The first rule again: what is already in the feed is not news.
    set_monitors({monitor(QStringLiteral("fed"), QStringLiteral("Fed"))});
    QVERIFY(watching());
    publish({between});
    QCOMPARE(titles(), QStringList());
    publish({between, article(QStringLiteral("after"), QStringLiteral("Fed resumes"))});
    QCOMPARE(titles(), QStringList({QStringLiteral("WATCH \"Fed\": Fed resumes")}));
}

void TstNewsRuleService::an_alert_finds_the_company_under_its_other_listing() {
    // INFY in New York; articles about Infosys are tagged INFY.NS.
    ResolveResult answer;
    answer.exact = true;
    answer.matches.resize(1);
    answer.matches.first().symbol = QStringLiteral("INFY");
    answer.matches.first().name = QStringLiteral("Infosys Limited");
    InstrumentResolver::instance().answers.insert(QStringLiteral("INFY"), answer);
    service().save_search(
        search(QStringLiteral("s1"), QStringLiteral("Infosys"), R"({"enabled":true,"symbol":"INFY"})"));
    settle();
    const auto& named = NewsSymbolDirectory::instance().alert_symbols;
    QCOMPARE(named.size(), 1);
    QCOMPARE(named.first().second, QStringLiteral("Infosys Limited"));

    NewsArticle about = article(QStringLiteral("infy"), QStringLiteral("Infosys wins an order"));
    about.tickers = {QStringLiteral("INFY.NS")};
    about.sentiment_scored = true;
    about.sentiment_score = 0.4;
    NewsArticle other = article(QStringLiteral("tcs"), QStringLiteral("TCS wins an order"));
    other.tickers = {QStringLiteral("TCS.NS")};
    publish({about, other});
    QCOMPARE(titles(), QStringList({QStringLiteral("ALERT \"Infosys\": Infosys wins an order")}));
    QVERIFY(sent().first().message.contains(QStringLiteral("0.40")));
}

void TstNewsRuleService::an_unknown_code_stays_out_of_the_tagger() {
    // The index has no US listing RELIANCE. The tagger knows the letters as RELIANCE.NS and must
    // go on doing so.
    service().save_search(
        search(QStringLiteral("s2"), QStringLiteral("Reliance"), R"({"enabled":true,"symbol":"RELIANCE"})"));
    settle();
    QVERIFY(NewsSymbolDirectory::instance().alert_symbols.isEmpty());

    NewsArticle about = article(QStringLiteral("ril"), QStringLiteral("Reliance raises capital"));
    about.tickers = {QStringLiteral("RELIANCE.NS")};
    publish({about});
    QCOMPARE(titles(), QStringList({QStringLiteral("ALERT \"Reliance\": Reliance raises capital")}));
}

void TstNewsRuleService::a_volume_spike_is_told_once() {
    service().save_search(search(QStringLiteral("s3"), QStringLiteral("Busy"), R"({"enabled":true,"volume_z":3.0})"));
    settle();
    NewsVolumeBaselines::scores() = {{QStringLiteral("ENERGY"), 4.2}, {QStringLiteral("MARKETS"), 1.0}};
    const QVector<NewsArticle> list = {article(QStringLiteral("calm"), QStringLiteral("Nothing to see"))};
    publish(list);
    QCOMPARE(titles(), QStringList({QStringLiteral("ALERT \"Busy\": ENERGY news spike")}));
    publish(list);
    QCOMPARE(sent().size(), 1);
}

void TstNewsRuleService::news_is_asked_for_only_when_nobody_fetched_it() {
    const auto asked = [this]() {
        producer_.asked = 0;
        minute_passes();
        QTest::qWait(400); // the hub collects requests for a moment before it hands them on
        return producer_.asked;
    };
    publish({article(QStringLiteral("now"), QStringLiteral("Markets open"))});
    QCOMPARE(asked(), 0);

    hub().retire_topic(kTopic); // nobody has fetched
    news().running = true;
    QCOMPARE(asked(), 0);
    news().running = false;
    SettingsRepository::instance().set(kSwitchKey, QStringLiteral("0"));
    QCOMPARE(asked(), 0);
    SettingsRepository::instance().set(kSwitchKey, QStringLiteral("1"));
    QCOMPARE(asked(), 1);
    QCOMPARE(asked(), 0); // it is under way

    // A screen that shows the list has the hub fetch it whenever it is out of date. The
    // service listens without that.
    datahub::TopicPolicy due_at_once;
    due_at_once.ttl_ms = 1;
    due_at_once.min_interval_ms = 0;
    hub().set_policy(kTopic, due_at_once);
    const auto asked_when_due = [this]() {
        publish({article(QStringLiteral("then"), QStringLiteral("Markets close"))});
        producer_.asked = 0;
        QTest::qWait(20);
        hub().tick_scheduler();
        settle();
        return producer_.asked;
    };
    QObject screen;
    hub().subscribe(&screen, kTopic, [](const QVariant&) {});
    QCOMPARE(asked_when_due(), 1);
    hub().unsubscribe(&screen);
    QCOMPARE(asked_when_due(), 0);
    hub().retire_topic(kTopic);
}

void TstNewsRuleService::saved_searches_reach_the_database() {
    auto& table = NewsAnalyticsRepository::instance().rows;
    QSignalSpy changed(&service(), &NewsRuleService::saved_searches_changed);
    service().save_search(search(QStringLiteral("s4"), QStringLiteral("Rates"), "{}"));
    settle();
    QCOMPARE(table.size(), 2);
    service().save_search(search(QStringLiteral("s4"), QStringLiteral("Rates and bonds"), "{}"));
    settle();
    QCOMPARE(table.size(), 2);
    QCOMPARE(service().saved_searches().size(), 2);
    QCOMPARE(table.last().name, QStringLiteral("Rates and bonds"));
    service().remove_search(QStringLiteral("s4"));
    settle();
    QCOMPARE(table.size(), 1);
    QCOMPARE(service().saved_searches().size(), 1);
    QCOMPARE(changed.count(), 3);
}

QTEST_GUILESS_MAIN(TstNewsRuleService)
#include "tst_news_rule_service.moc"
