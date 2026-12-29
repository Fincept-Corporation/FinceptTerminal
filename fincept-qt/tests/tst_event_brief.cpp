// EventBrief: what a page of geopolitical events says as a whole. Distances were worked out with the
// vector form of the great-circle distance, chances with exact binomial sums.

#include "services/geopolitics/EventBrief.h"

#include <QTimeZone>
#include <QtTest>

#include <cmath>

using namespace fincept::services::geo;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

QDateTime at(int day, int hour = 0, int minute = 0) {
    return QDateTime(QDate(2026, 12, day), QTime(hour, minute), QTimeZone::UTC);
}

BriefEvent report(const char* category, const char* country, const char* city, double lat, double lon,
                  const QDateTime& when, const char* source = "wire") {
    BriefEvent e;
    e.category = QString::fromLatin1(category);
    e.country = QString::fromLatin1(country);
    e.city = QString::fromLatin1(city);
    e.source = QString::fromLatin1(source);
    e.lat = lat;
    e.lon = lon;
    e.when = when;
    return e;
}

const QVector<Lane>& lanes() {
    static const QVector<Lane> l{{QStringLiteral("Strait of Hormuz"), 26.57, 56.25},
                                 {QStringLiteral("Suez Canal"), 30.45, 32.35},
                                 {QStringLiteral("Bab el-Mandeb"), 12.58, 43.33},
                                 {QStringLiteral("Panama Canal"), 9.10, -79.68}};
    return l;
}

} // namespace

class TstEventBrief : public QObject {
    Q_OBJECT
  private slots:
    void distances() {
        NEAR(distance_km(31.5, 34.45, 30.45, 32.35), 231.758, 0.001);           // Gaza - Suez Canal
        NEAR(distance_km(12.80, 45.03, 12.58, 43.33), 186.0289, 0.001);         // Aden - Bab el-Mandeb
        NEAR(distance_km(51.5074, -0.1278, 40.7128, -74.0060), 5570.222, 0.01); // London - New York
        NEAR(distance_km(0, 179.5, 0, -179.5), 111.195, 0.001);                 // across the date line
        NEAR(distance_km(10, 20, 10, 20), 0, 1e-9);
        NEAR(distance_km(0, 0, 0, 180), 20015.087, 0.01); // the other side of the earth
    }

    void kinds() {
        QCOMPARE(event_nature(QStringLiteral("armed_conflict_unclassified")), EventNature::Violence);
        QCOMPARE(event_nature(QStringLiteral("Protests")), EventNature::Unrest);
        QCOMPARE(event_nature(QStringLiteral("sanctions")), EventNature::Politics);
        QCOMPARE(event_nature(QStringLiteral("maritime")), EventNature::Other);
        QCOMPARE(event_nature(QString()), EventNature::Other);
        QVERIFY(threatens_shipping(QStringLiteral("maritime_unclassified")));
        QVERIFY(threatens_shipping(QStringLiteral("terrorism")));
        QVERIFY(!threatens_shipping(QStringLiteral("elections")));
        QVERIFY(is_off_topic(QStringLiteral("not_geopol")));
    }

    void times() {
        QCOMPARE(event_time(QStringLiteral("2026-12-28 14:05:09")),
                 QDateTime(QDate(2026, 12, 28), QTime(14, 5, 9), QTimeZone::UTC));
        QCOMPARE(event_time(QStringLiteral("2026-12-28T14:05:09+05:30")),
                 QDateTime(QDate(2026, 12, 28), QTime(8, 35, 9), QTimeZone::UTC));
        QCOMPARE(event_time(QStringLiteral("2026-12-28T14:05:09Z")),
                 QDateTime(QDate(2026, 12, 28), QTime(14, 5, 9), QTimeZone::UTC));
        QCOMPARE(event_time(QStringLiteral("2026-12-28")).date(), QDate(2026, 12, 28));
        QVERIFY(!event_time(QStringLiteral("yesterday")).isValid());
        QVERIFY(!event_time(QString()).isValid());
    }

    void reports_of_one_incident_count_once() {
        const double nan = std::nan("");
        const EventBrief b =
            brief_events({report("armed_conflict", "Yemen", "Aden", nan, nan, at(27, 9), "a"),
                          report("armed_conflict_unclassified", "yemen", "ADEN", 12.80, 45.03, at(27, 21), "b"),
                          report("armed_conflict", "Yemen", "Aden", 12.80, 45.03, at(27, 23), "a"),
                          report("armed_conflict", "Yemen", "Aden", 12.80, 45.03, at(28, 1), "a"),
                          report("protests", "Yemen", "Aden", 12.80, 45.03, at(27, 9), "c"),
                          report("not_geopol", "Yemen", "Aden", 12.80, 45.03, at(27, 9), "c")},
                         lanes());
        QCOMPARE(b.off_topic, 1);
        QCOMPARE(b.reports, 5);
        QCOMPARE(b.incidents.size(), 3); // the 27th, the 28th, the protest
        QCOMPARE(b.incidents.first().reports, 3);
        QCOMPARE(b.incidents.first().event, 1); // the first report that says where
        QCOMPARE(b.violent(), 2);
        QCOMPARE(b.most_reported, 0);
        QCOMPARE(b.top_source, QStringLiteral("a"));
        NEAR(b.top_source_share, 0.6, 1e-12);
    }

    void lanes_count_what_is_near() {
        const EventBrief b = brief_events({report("armed_conflict", "Palestine", "Gaza", 31.5, 34.45, at(26)),
                                           report("explosions", "Yemen", "Aden", 12.80, 45.03, at(27)),
                                           report("maritime", "Yemen", "Mocha", 13.32, 43.25, at(28)),
                                           report("protests", "Egypt", "Suez", 29.97, 32.55, at(28)),  // no threat
                                           report("armed_conflict", "Panama", "", 8.5, -80.0, at(28)), // no place
                                           report("armed_conflict", "Iran", "Tehran", 35.69, 51.39, at(28))}, // too far
                                          lanes());
        QCOMPARE(b.lanes.size(), 2);
        QCOMPARE(b.lanes[0].lane, 2); // Bab el-Mandeb: two
        QCOMPARE(b.lanes[0].incidents, 2);
        NEAR(b.lanes[0].nearest_km, 82.7397, 0.001);
        QCOMPARE(b.incidents.at(b.lanes[0].nearest).event, 2);
        QCOMPARE(b.lanes[0].latest, at(28));
        QCOMPARE(b.lanes[1].lane, 1); // Suez: Gaza
        NEAR(b.lanes[1].nearest_km, 231.758, 0.001);
        QCOMPARE(b.unplaced, 1);
    }

    void bins_follow_the_time_covered() {
        // Two days with times of day: 3-hour bins would need 17, one hour 49.
        const EventBrief hours = brief_events({report("armed_conflict", "A", "x", 0, 0, at(26, 1)),
                                               report("armed_conflict", "A", "y", 0, 0, at(27, 13)),
                                               report("protests", "A", "z", 0, 0, at(28, 1, 30))},
                                              {});
        QCOMPARE(hours.bin_ms, qint64(3 * 3'600'000));
        QCOMPARE(hours.bin_start.size(), 17);
        QCOMPARE(hours.bin_start.first(), at(26, 0));
        QCOMPARE(hours.bins[0].first(), 1);
        QCOMPARE(hours.bins[0].at(12), 1); // the 27th, 12:00 to 15:00
        QCOMPARE(hours.bins[1].last(), 1);
        // The same on a clock 5 1/2 hours ahead: bins begin at 0, 3, 6 ... o'clock there.
        const EventBrief ahead = brief_events({report("armed_conflict", "A", "x", 0, 0, at(26, 1)),
                                               report("armed_conflict", "A", "y", 0, 0, at(27, 13)),
                                               report("protests", "A", "z", 0, 0, at(28, 1, 30))},
                                              {}, 19'800'000);
        QCOMPARE(ahead.bin_start.first(), at(26, 0, 30)); // 06:00 there
        QCOMPARE(ahead.bins[0].first(), 1);
        QCOMPARE(ahead.bins[0].at(12), 1); // 18:30 there on the 27th
        // Dates without a time of day: never finer than a day.
        const EventBrief days = brief_events(
            {report("armed_conflict", "A", "x", 0, 0, at(26)), report("armed_conflict", "A", "y", 0, 0, at(28))}, {});
        QCOMPARE(days.bin_ms, qint64(24 * 3'600'000));
        QCOMPARE(days.bin_start.size(), 3);
        QVERIFY(days.dates_only);
        QCOMPARE(brief_events({report("armed_conflict", "A", "x", 0, 0, at(26))}, {}, -36'000'000).bin_start.first(),
                 at(26));
        // Years: whole weeks, months, then years.
        BriefEvent old = report("armed_conflict", "A", "x", 0, 0, at(26));
        old.when = old.when.addYears(-12);
        const EventBrief years = brief_events({old, report("armed_conflict", "A", "y", 0, 0, at(28))}, {});
        QVERIFY(years.bin_start.size() <= 24);
        int all = 0;
        for (int v : years.bins[0])
            all += v;
        QCOMPARE(all, 2);
    }

    void pace_against_luck() {
        QVector<BriefEvent> events;
        const auto add = [&events](int n, int day) {
            for (int i = 0; i < n; ++i)
                events.append(
                    report("armed_conflict", "A", qPrintable(QStringLiteral("c%1").arg(events.size())), 0, 0, at(day)));
        };
        add(4, 20);
        add(12, 28);
        const EventBrief b = brief_events(events, {});
        QCOMPARE(b.earlier, 4);
        QCOMPARE(b.later, 12);
        NEAR(b.by_luck, 0.076812744140625, 1e-9); // 4 of 16
        add(14, 20);
        add(6, 28);
        NEAR(brief_events(events, {}).by_luck, 1.0, 1e-9); // 18 and 18
        // Too few, or all at one moment: no verdict.
        QVERIFY(std::isnan(brief_events(events.mid(0, 8), {}).by_luck));
        QVERIFY(std::isnan(brief_events(events.mid(4, 12), {}).by_luck));
        QCOMPARE(brief_events(events.mid(4, 12), {}).later, 0);
    }

    void where_the_violence_is() {
        QVector<BriefEvent> events;
        const auto add = [&events](const char* country, const char* kind, int n) {
            for (int i = 0; i < n; ++i)
                events.append(
                    report(kind, country, qPrintable(QStringLiteral("c%1").arg(events.size())), 0, 0, at(28)));
        };
        add("Ukraine", "armed_conflict", 5);
        add("Sudan", "civilian_violence", 3);
        add("France", "protests", 9);
        add("Mali", "terrorism", 2);
        add("null", "terrorism", 4); // the source did not find a country
        const EventBrief b = brief_events(events, {});
        QCOMPARE(b.countries.size(), 4);
        QCOMPARE(b.countries[0].country, QStringLiteral("Ukraine"));
        QCOMPARE(b.countries[1].country, QStringLiteral("Sudan"));
        QCOMPARE(b.countries[3].country, QStringLiteral("France"));
        QCOMPARE(b.countries[3].violent, 0);
        QCOMPARE(b.half_in, 1); // 5 of 10
    }

    void nothing_and_broken_input() {
        const EventBrief none = brief_events({}, lanes());
        QCOMPARE(none.reports, 0);
        QVERIFY(none.lanes.isEmpty());
        QVERIFY(none.bin_start.isEmpty());
        QCOMPARE(none.most_reported, -1);
        QVERIFY(std::isnan(none.top_source_share));
        const double nan = std::nan("");
        const EventBrief odd = brief_events({report("", "", "", nan, nan, QDateTime(), "")}, lanes());
        QCOMPARE(odd.reports, 1);
        QCOMPARE(odd.undated, 1);
        QVERIFY(odd.countries.isEmpty());
        QCOMPARE(odd.half_in, 0);
        QVERIFY(!odd.from.isValid());
    }
};

QTEST_APPLESS_MAIN(TstEventBrief)
#include "tst_event_brief.moc"
