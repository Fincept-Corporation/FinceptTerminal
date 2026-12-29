// Unit tests for src/services/news/NewsSignalDetector and NewsFeedReach.h: a spike compares two
// hours that were both seen.

#include "services/news/NewsFeedReach.h"
#include "services/news/NewsSignalDetector.h"

#include <QTest>

using namespace fincept::services;
using fincept::services::news_feed::FeedReach;

namespace {

constexpr qint64 kTnsNow = 1'800'000'000;
constexpr qint64 kTnsHour = 3600;

/// `count` articles of a source, `minutes_ago` and older, a minute apart.
QVector<NewsSignalInput> tns_items(const char* source, int count, int minutes_ago, const char* category = "MARKETS") {
    QVector<NewsSignalInput> out;
    for (int i = 0; i < count; ++i)
        out.append({QLatin1String(category),
                    QStringLiteral("%1 headline %2 %3").arg(QLatin1String(source)).arg(minutes_ago).arg(i),
                    QLatin1String(source), kTnsNow - (minutes_ago + i) * 60, false});
    return out;
}

/// The value of the spike found, 0 = none. Every source but "Busy" is known for a day.
double tns_spike(const QVector<NewsSignalInput>& items) {
    const QHash<QString, qint64> known{{QStringLiteral("Wire"), kTnsNow - 24 * kTnsHour},
                                       {QStringLiteral("Steady"), kTnsNow - 24 * kTnsHour},
                                       {QStringLiteral("Busy"), kTnsNow - 40 * 60}};
    for (const CorrelationSignal& s : detect_news_signals(items, kTnsNow, known))
        if (s.type == QLatin1String("velocity_spike"))
            return s.value;
    return 0.0;
}

} // namespace

class TstNewsSignals : public QObject {
    Q_OBJECT
  private slots:
    void a_spike_is_three_times_the_hour_before() {
        const auto items = tns_items("Wire", 12, 5) + tns_items("Wire", 3, 70);
        QCOMPARE(tns_spike(items), 4.0);
        QCOMPARE(tns_spike(items + tns_items("Wire", 9, 80)), 0.0); // twelve before as well
        QVERIFY(tns_spike(tns_items("Wire", 5, 5)) > 0.0);          // none before, and that is known
        QCOMPARE(tns_spike(tns_items("Wire", 4, 5)), 0.0);          // fewer than five are no spike
    }

    void an_hour_that_was_not_seen_says_nothing() {
        // The last thirty headlines of a busy feed, all of the last 40 minutes: was a spike of 30 against 0.
        QCOMPARE(tns_spike(tns_items("Busy", 30, 5)), 0.0);
        // Articles of yesterday's session do not tell what it wrote in the hour before.
        QCOMPARE(tns_spike(tns_items("Busy", 30, 5) + tns_items("Busy", 20, 20 * 60)), 0.0);
        // It does not add to the count of a source that is known.
        const auto steady = tns_items("Steady", 5, 5) + tns_items("Steady", 4, 70);
        QCOMPARE(tns_spike(steady + tns_items("Busy", 30, 5)), 0.0);
        // Nor does one nobody has asked yet.
        QCOMPARE(tns_spike(tns_items("Unknown", 30, 5)), 0.0);
    }

    void undated_items_have_no_hour() {
        auto items = tns_items("Wire", 12, 5);
        for (auto& i : items)
            i.undated = true; // first seen now
        QCOMPARE(tns_spike(items), 0.0);
    }

    void categories_are_apart() {
        const auto items = tns_items("Wire", 10, 5, "ENERGY") + tns_items("Wire", 2, 70, "ENERGY") +
                           tns_items("Wire", 9, 5, "TECH") + tns_items("Wire", 9, 70, "TECH");
        const auto found = detect_news_signals(items, kTnsNow, {{QStringLiteral("Wire"), kTnsNow - 3 * kTnsHour}});
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().category, QStringLiteral("ENERGY"));
        QCOMPARE(found.first().severity, QStringLiteral("high"));
    }

    void one_story_from_three_sources() {
        QVector<NewsSignalInput> items;
        for (const char* source : {"A", "B", "C"})
            items.append({QStringLiteral("MARKETS"), QStringLiteral("Central bank raises rates"), QLatin1String(source),
                          kTnsNow - 60, true});
        const auto found = detect_news_signals(items, kTnsNow, {}); // time does not matter here
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().type, QStringLiteral("triangulation"));
        QCOMPARE(found.first().value, 3.0);
    }

    void a_feed_is_known_from_its_oldest_item() {
        FeedReach reach;
        QCOMPARE(reach.since(), 0);
        reach.add({});
        QCOMPARE(reach.since(), 0);
        reach.add({900, 1000, 950});
        QCOMPARE(reach.since(), 900);
        reach.add({980, 1200, 1000}); // goes back to the list before
        QCOMPARE(reach.since(), 900);
        reach.add({1200}); // nothing new
        QCOMPARE(reach.since(), 900);
        reach.add({1300, 1500}); // between 1200 and 1300 something may be missing
        QCOMPARE(reach.since(), 1300);
        reach.add({1100, 1500}); // a longer list
        QCOMPARE(reach.since(), 1100);
    }
};

QTEST_GUILESS_MAIN(TstNewsSignals)
#include "tst_news_signals.moc"
