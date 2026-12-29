// src/ui/charts/ChartDrawings: where a saved drawing sits on the bars that are loaded, what a change
// on one chart does to the saved set, and the zone and decimals of the trading chart's axes.
#include "ui/charts/ChartDrawings.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <limits>

using namespace fincept::ui::chart_drawings;
using fincept::core::market::Venue;
using fincept::core::market::venue_by_code;
using fincept::core::market::venue_for_symbol;
using fincept::ui::formatting::instrument_for_symbol;
using fincept::ui::formatting::TimeZoneMode;

namespace {

qint64 utc(const char* iso) {
    const QDateTime at = QDateTime::fromString(QString::fromLatin1(iso), Qt::ISODate);
    Q_ASSERT(at.isValid());
    return at.toMSecsSinceEpoch();
}

const Venue* nyse() {
    return venue_by_code(QStringLiteral("NYSE"));
}

constexpr int k5m = 300;
constexpr int k15m = 900;
constexpr int k1h = 3600;
constexpr int k1w = 7 * kDaySecs;

/// The regular New York sessions of these days (winter: 14:30 to 21:00 UTC) in bars of `secs`.
Series sessions(int secs, const QStringList& days) {
    Series s;
    s.id = 1;
    s.bar_secs = secs;
    s.venue = nyse();
    for (const QString& day : days) {
        const qint64 open = utc(qPrintable(day + QStringLiteral("T14:30:00Z")));
        const qint64 close = utc(qPrintable(day + QStringLiteral("T21:00:00Z")));
        for (qint64 t = open; t < close; t += qint64(secs) * 1000)
            s.add(t);
    }
    return s;
}

/// Day or week bars, stamped with New York's midnight as Yahoo does.
Series day_bars(int secs, const QStringList& days) {
    Series s;
    s.id = 2;
    s.bar_secs = secs;
    s.venue = nyse();
    for (const QString& day : days)
        s.add(utc(qPrintable(day + QStringLiteral("T05:00:00Z"))));
    return s;
}

const QStringList kTwoDays{QStringLiteral("2026-12-22"), QStringLiteral("2026-12-23")};

PagePoint at(const Series& s, int index, double price) {
    PagePoint p;
    p.index = index;
    if (index >= 0 && index < s.page_ms.size())
        p.ms = s.page_ms.at(index);
    p.price = price;
    return p;
}

PageDrawing segment(const QString& id, const PagePoint& a, const PagePoint& b) {
    return {id, QStringLiteral("segment"), {}, {}, {a, b}};
}

QList<int> positions(const Placement& placed, int drawing = 0) {
    QList<int> out;
    for (const PagePoint& p : placed.drawings.at(drawing).points)
        out << p.index.value_or(-999);
    return out;
}

QStringList ids(const QVector<Drawing>& drawings) {
    QStringList out;
    for (const Drawing& d : drawings)
        out << d.id;
    return out;
}

} // namespace

class TstChartDrawings : public QObject {
    Q_OBJECT
  private slots:
    // ── Bars ─────────────────────────────────────────────────────────────────
    void a_day_bar_belongs_to_the_exchanges_day_data() {
        QTest::addColumn<QString>("venue");
        QTest::addColumn<QString>("stamp");
        QTest::addColumn<QDate>("day");
        QTest::newRow("the date itself") << "NYSE" << "2026-12-28T00:00:00Z" << QDate(2026, 12, 28);
        QTest::newRow("New York midnight, winter") << "NYSE" << "2026-12-28T05:00:00Z" << QDate(2026, 12, 28);
        QTest::newRow("New York midnight, summer") << "NYSE" << "2026-07-06T04:00:00Z" << QDate(2026, 7, 6);
        QTest::newRow("New York session open") << "NYSE" << "2026-07-06T13:30:00Z" << QDate(2026, 7, 6);
        QTest::newRow("Mumbai midnight") << "NSE" << "2026-12-27T18:30:00Z" << QDate(2026, 12, 28);
        QTest::newRow("Tokyo midnight") << "TSE" << "2026-12-27T15:00:00Z" << QDate(2026, 12, 28);
        QTest::newRow("London midnight, summer") << "LSE" << "2026-07-05T23:00:00Z" << QDate(2026, 7, 6);
        QTest::newRow("a rate's London midnight, summer") << "FX" << "2026-07-05T23:00:00Z" << QDate(2026, 7, 6);
        QTest::newRow("crypto") << "CRYPTO" << "2026-12-28T00:00:00Z" << QDate(2026, 12, 28);
        QTest::newRow("unknown market, east") << "" << "2026-12-27T18:30:00Z" << QDate(2026, 12, 28);
        QTest::newRow("unknown market, west") << "" << "2026-12-28T05:00:00Z" << QDate(2026, 12, 28);
    }
    void a_day_bar_belongs_to_the_exchanges_day() {
        QFETCH(QString, venue);
        QFETCH(QString, stamp);
        QFETCH(QDate, day);
        const Venue* v = venue.isEmpty() ? nullptr : venue_by_code(venue);
        QCOMPARE(v == nullptr, venue.isEmpty());
        QCOMPARE(day_of_bar(utc(qPrintable(stamp)), v), day);
        QCOMPARE(page_time(utc(qPrintable(stamp)), kDaySecs, v),
                 QDateTime(day, QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch());
    }

    void an_intraday_bar_keeps_its_time() {
        QCOMPARE(page_time(utc("2026-12-27T18:30:00Z"), k1h, venue_by_code(QStringLiteral("NSE"))),
                 utc("2026-12-27T18:30:00Z"));
    }

    void a_live_trade_goes_to_its_day_bar_data() {
        QTest::addColumn<QString>("venue");
        QTest::addColumn<int>("secs");
        QTest::addColumn<QString>("last");
        QTest::addColumn<QString>("now");
        QTest::addColumn<QString>("bar");
        const int week = k1w;
        QTest::newRow("same day") << "NYSE" << int(kDaySecs) << "2026-12-28T00:00:00Z" << "2026-12-28T15:00:00Z"
                                  << "2026-12-28T00:00:00Z";
        QTest::newRow("same day, late evening in UTC") << "NYSE" << int(kDaySecs) << "2026-12-28T00:00:00Z"
                                                       << "2026-12-29T00:30:00Z" << "2026-12-28T00:00:00Z";
        QTest::newRow("over a weekend") << "NYSE" << int(kDaySecs) << "2026-12-18T00:00:00Z" << "2026-12-21T15:00:00Z"
                                        << "2026-12-21T00:00:00Z";
        // 24-hour steps from New York's midnight give 23:00 of the day before from here on.
        QTest::newRow("over the end of summer time") << "NYSE" << int(kDaySecs) << "2026-10-30T00:00:00Z"
                                                     << "2026-11-02T15:00:00Z" << "2026-11-02T00:00:00Z";
        QTest::newRow("futures open the evening before") << "CME" << int(kDaySecs) << "2026-12-21T00:00:00Z"
                                                         << "2026-12-21T23:30:00Z" << "2026-12-22T00:00:00Z";
        QTest::newRow("same week") << "NYSE" << week << "2026-12-21T00:00:00Z" << "2026-12-24T15:00:00Z"
                                   << "2026-12-21T00:00:00Z";
        QTest::newRow("next week") << "NYSE" << week << "2026-12-21T00:00:00Z" << "2026-12-30T15:00:00Z"
                                   << "2026-12-28T00:00:00Z";
        QTest::newRow("a clock behind the feed") << "NYSE" << int(kDaySecs) << "2026-12-28T00:00:00Z"
                                                 << "2026-12-24T15:00:00Z" << "2026-12-28T00:00:00Z";
        QTest::newRow("unknown market") << "" << int(kDaySecs) << "2026-12-28T00:00:00Z" << "2026-12-29T15:00:00Z"
                                        << "2026-12-29T00:00:00Z";
    }
    void a_live_trade_goes_to_its_day_bar() {
        QFETCH(QString, venue);
        QFETCH(int, secs);
        QFETCH(QString, last);
        QFETCH(QString, now);
        QFETCH(QString, bar);
        const Venue* v = venue.isEmpty() ? nullptr : venue_by_code(venue);
        QCOMPARE(forming_day_bar(utc(qPrintable(last)), secs, utc(qPrintable(now)), v), utc(qPrintable(bar)));
    }

    void a_session_has_one_number() {
        SessionNumbers ny(k5m, nyse());
        const auto monday = ny.of(utc("2026-12-28T14:30:00Z"));
        QVERIFY(monday.has_value());
        QCOMPARE(ny.of(utc("2026-12-28T20:55:00Z")), monday);
        QCOMPARE(ny.of(utc("2026-12-29T00:55:00Z")), monday); // after hours, past midnight in UTC
        QVERIFY(ny.of(utc("2026-12-29T14:30:00Z")) != monday);
        QCOMPARE(ny.of(utc("2026-12-28T14:30:00Z")), monday); // asked again out of order

        SessionNumbers cme(k5m, venue_by_code(QStringLiteral("CME")));
        const auto tuesday = cme.of(utc("2026-12-22T15:00:00Z"));
        QCOMPARE(cme.of(utc("2026-12-21T23:30:00Z")), tuesday); // Monday evening opens it
        QVERIFY(cme.of(utc("2026-12-21T15:00:00Z")) != tuesday);

        SessionNumbers days(kDaySecs, nyse());
        QVERIFY(!days.of(utc("2026-12-28T00:00:00Z")).has_value());
        SessionNumbers unknown(k5m, nullptr);
        QVERIFY(!unknown.of(utc("2026-12-28T14:30:00Z")).has_value());
    }

    void bars_ascend() {
        Series s = sessions(k15m, {QStringLiteral("2026-12-22")});
        QCOMPARE(s.page_ms.size(), 26);
        const qint64 last = s.page_ms.last();
        QVERIFY(!s.add(last - 60'000));
        QCOMPARE(s.page_ms.size(), 26);
        QVERIFY(s.add(last)); // the forming bar again
        QCOMPARE(s.page_ms.size(), 26);
        QVERIFY(s.add(last + 900'000));
        QCOMPARE(s.page_ms.size(), 27);

        // The finished bar of a day and its live one are one bar.
        Series d = day_bars(kDaySecs, {QStringLiteral("2026-12-28")});
        QVERIFY(d.add(utc("2026-12-28T17:42:11Z")));
        QCOMPARE(d.page_ms.size(), 1);
        QCOMPARE(d.open_ms.last(), utc("2026-12-28T17:42:11Z"));
    }

    // ── One drawing on other bars ────────────────────────────────────────────
    void a_line_sits_on_the_same_moments_in_every_timeframe() {
        const Series drawn_on = sessions(k15m, kTwoDays);
        // From 15:00 on the first day to 14:45 on the second.
        const auto saved = merge({}, {}, {segment(QStringLiteral("a"), at(drawn_on, 2, 100.5), at(drawn_on, 27, 104.0))},
                                 drawn_on);
        QCOMPARE(saved.size(), 1);

        QCOMPARE(positions(place(saved, drawn_on)), (QList<int>{2, 27}));
        QCOMPARE(positions(place(saved, sessions(k5m, kTwoDays))), (QList<int>{6, 78 + 3}));
        QCOMPARE(positions(place(saved, sessions(k1h, kTwoDays))), (QList<int>{0, 7}));
        QCOMPARE(positions(place(saved, day_bars(kDaySecs, kTwoDays))), (QList<int>{0, 1}));
        QCOMPARE(positions(place(saved, day_bars(k1w, {QStringLiteral("2026-12-14"), QStringLiteral("2026-12-21")}))),
                 (QList<int>{1, 1}));

        const auto shown = place(saved, drawn_on).drawings.first();
        QCOMPARE(shown.points.at(0).price, 100.5);
        QCOMPARE(shown.points.at(1).ms, std::optional<qint64>(drawn_on.page_ms.at(27)));
    }

    void a_point_on_a_long_bar_goes_to_the_first_of_its_short_ones() {
        const Series days = day_bars(kDaySecs, kTwoDays);
        const auto by_day = merge({}, {}, {segment(QStringLiteral("a"), at(days, 0, 1), at(days, 1, 2))}, days);
        QCOMPARE(positions(place(by_day, sessions(k15m, kTwoDays))), (QList<int>{0, 26}));

        const Series hours = sessions(k1h, kTwoDays);
        const auto by_hour = merge({}, {}, {segment(QStringLiteral("a"), at(hours, 1, 1), at(hours, 7, 2))}, hours);
        QCOMPARE(positions(place(by_hour, sessions(k15m, kTwoDays))), (QList<int>{4, 26}));

        // A week bar begins on a holiday here: the week's first session is Tuesday.
        const Series week = day_bars(k1w, {QStringLiteral("2026-01-19")});
        const auto by_week = merge({}, {}, {segment(QStringLiteral("a"), at(week, 0, 1), at(week, 0, 2))}, week);
        QCOMPARE(positions(place(by_week, sessions(k1h, {QStringLiteral("2026-01-16"), QStringLiteral("2026-01-20")}))),
                 (QList<int>{7, 7}));
    }

    void a_point_beside_the_bars_keeps_its_distance() {
        Series s = sessions(k15m, {QStringLiteral("2026-12-22")});
        const auto saved = merge({}, {}, {segment(QStringLiteral("a"), at(s, 25, 1), at(s, 29, 2))}, s);
        QCOMPARE(saved.first().points.at(1).offset, 4);
        QCOMPARE(positions(place(saved, s)), (QList<int>{25, 29}));
        QVERIFY(!place(saved, s).drawings.first().points.at(1).ms.has_value()); // no bar there yet

        // The next day's bars have come: the point is on one of them now.
        const Series later = sessions(k15m, kTwoDays);
        QCOMPARE(positions(place(saved, later)), (QList<int>{25, 29}));
        QCOMPARE(place(saved, later).drawings.first().points.at(1).ms, std::optional<qint64>(later.page_ms.at(29)));

        // Four quarter hours are one hour bar (a New York day has 7 of them, not 6.5).
        QCOMPARE(positions(place(saved, sessions(k1h, {QStringLiteral("2026-12-22")}))), (QList<int>{6, 7}));
        // … and twelve bars of five minutes.
        QCOMPARE(positions(place(saved, sessions(k5m, {QStringLiteral("2026-12-22")}))), (QList<int>{75, 87}));
    }

    void a_drawing_before_the_first_bar_is_kept_and_not_shown() {
        const Series both = sessions(k15m, kTwoDays);
        const auto saved =
            merge({}, {}, {segment(QStringLiteral("a"), at(both, 3, 1), at(both, 30, 2)),
                           segment(QStringLiteral("b"), at(both, 28, 1), at(both, 30, 2))}, both);
        const Series second = sessions(k15m, {kTwoDays.last()});
        const Placement placed = place(saved, second);
        QCOMPARE(placed.outside, 1);
        QCOMPARE(placed.drawings.size(), 1);
        QCOMPARE(placed.drawings.first().id, QStringLiteral("b"));
        QCOMPARE(positions(placed), (QList<int>{2, 4}));

        // The user removes what he sees: the other one is still there.
        QCOMPARE(ids(merge(saved, placed.drawings, {}, second)), QStringList{QStringLiteral("a")});
    }

    void a_point_later_than_the_bars_lies_to_their_right() {
        const auto saved = [] {
            const Series both = sessions(k1h, kTwoDays);
            return merge({}, {}, {segment(QStringLiteral("a"), at(both, 6, 1), at(both, 7, 2))}, both);
        }();
        // Another feed's bars end the day before.
        const QList<int> on = positions(place(saved, sessions(k1h, {QStringLiteral("2026-12-22")})));
        QCOMPARE(on.first(), 6);
        QVERIFY2(on.last() > 6 && on.last() <= 13, qPrintable(QString::number(on.last())));
    }

    void a_moment_without_a_bar_takes_the_bar_before() {
        Series full = sessions(k15m, kTwoDays);
        const auto saved = merge({}, {}, {segment(QStringLiteral("a"), at(full, 4, 1), at(full, 10, 2))}, full);
        Series thin; // a feed on which nothing traded between 15:15 and 17:00
        thin.bar_secs = k15m;
        thin.venue = nyse();
        for (int i : {0, 1, 2, 3, 10, 11})
            thin.add(full.open_ms.at(i));
        QCOMPARE(positions(place(saved, thin)), (QList<int>{3, 4}));
    }

    void a_level_shows_on_every_series() {
        const Series s = sessions(k15m, kTwoDays);
        PageDrawing level{QStringLiteral("l"), QStringLiteral("horizontalStraightLine"), {}, {}, {at(s, 5, 99.25)}};
        const auto saved = merge({}, {}, {level}, s);
        QCOMPARE(saved.first().points.first().bar_secs, 0);

        Series other;
        other.bar_secs = kDaySecs;
        other.venue = nyse();
        other.add(utc("2020-01-02T05:00:00Z"));
        const Placement placed = place(saved, other);
        QCOMPARE(placed.outside, 0);
        QCOMPARE(placed.drawings.first().points.first().price, 99.25);
        QVERIFY(!placed.drawings.first().points.first().index.has_value());

        // The same drawing reported back without a position is still the same drawing.
        QCOMPARE(merge(saved, placed.drawings, placed.drawings, other), saved);
    }

    // ── A change on one chart ────────────────────────────────────────────────
    void only_what_moved_is_saved_anew() {
        const Series quarter = sessions(k15m, kTwoDays);
        const auto saved =
            merge({}, {}, {segment(QStringLiteral("a"), at(quarter, 2, 1), at(quarter, 27, 2)),
                           segment(QStringLiteral("b"), at(quarter, 5, 3), at(quarter, 9, 4))}, quarter);

        // Seen on hour bars, one end of `a` is dragged; the other keeps its quarter of an hour.
        const Series hours = sessions(k1h, kTwoDays);
        const auto before = place(saved, hours).drawings;
        auto now = before;
        now[0].points[1] = at(hours, 9, 2.5);
        const auto merged = merge(saved, before, now, hours);
        QCOMPARE(merged.size(), 2);
        QCOMPARE(merged.at(0).points.at(0), saved.at(0).points.at(0));
        QCOMPARE(merged.at(0).points.at(1).at_ms, hours.open_ms.at(9));
        QCOMPARE(merged.at(0).points.at(1).bar_secs, int(k1h));
        QCOMPARE(merged.at(0).points.at(1).price, 2.5);
        QCOMPARE(merged.at(1), saved.at(1));

        // Moved up only: the bars stay the ones it was drawn on.
        now = before;
        now[1].points[0].price = 3.5;
        now[1].points[1].price = 4.5;
        const auto lifted = merge(saved, before, now, hours);
        QCOMPARE(lifted.at(1).points.at(0).price, 3.5);
        QCOMPARE(lifted.at(0), saved.at(0));
    }

    void nothing_changed_is_nothing_new() {
        const Series s = sessions(k15m, kTwoDays);
        const auto saved = merge({}, {}, {segment(QStringLiteral("a"), at(s, 2, 1), at(s, 40, 2))}, s);
        const auto shown = place(saved, s).drawings;
        QCOMPARE(merge(saved, shown, shown, s), saved);

        // The page fills in the time of a point as soon as a bar is there.
        Series one_day = sessions(k15m, {kTwoDays.first()});
        const auto ahead = merge({}, {}, {segment(QStringLiteral("a"), at(one_day, 2, 1), at(one_day, 27, 2))}, one_day);
        const auto before = place(ahead, one_day).drawings;
        for (qint64 t = utc("2026-12-23T14:30:00Z"); t <= utc("2026-12-23T15:00:00Z"); t += 900'000)
            one_day.add(t);
        auto now = before;
        now[0].points[1].ms = one_day.page_ms.at(27);
        QCOMPARE(merge(ahead, before, now, one_day), ahead);
    }

    void two_windows_do_not_undo_each_other() {
        const Series s = sessions(k15m, kTwoDays);
        const PageDrawing a = segment(QStringLiteral("a"), at(s, 2, 1), at(s, 4, 2));
        const PageDrawing b = segment(QStringLiteral("b"), at(s, 6, 1), at(s, 8, 2));
        const PageDrawing c = segment(QStringLiteral("c"), at(s, 10, 1), at(s, 12, 2));
        const auto saved = merge({}, {}, {a, b}, s);

        // Window 1 shows a and b. Window 2 added c in the meantime; window 1 removes b.
        const auto with_c = merge(saved, {a, b}, {a, b, c}, s);
        QCOMPARE(ids(merge(with_c, {a, b}, {a}, s)), (QStringList{QStringLiteral("a"), QStringLiteral("c")}));
        // Window 2 removed a; window 1, which still shows it, moves b: a stays removed.
        const auto without_a = merge(saved, {a, b}, {b}, s);
        PageDrawing moved = b;
        moved.points[0].price = 9;
        const auto after = merge(without_a, {a, b}, {a, moved}, s);
        QCOMPARE(ids(after), QStringList{QStringLiteral("b")});
        QCOMPARE(after.first().points.first().price, 9.0);
    }

    void a_drawing_that_cannot_be_placed_is_not_taken() {
        const Series s = sessions(k15m, kTwoDays);
        PagePoint nowhere;
        nowhere.price = 5;
        QVERIFY(merge({}, {}, {segment(QStringLiteral("a"), at(s, 1, 1), nowhere)}, s).isEmpty());
        PagePoint no_price = at(s, 1, std::numeric_limits<double>::quiet_NaN());
        QVERIFY(merge({}, {}, {segment(QStringLiteral("a"), no_price, at(s, 2, 1))}, s).isEmpty());
        // A saved one that comes back broken keeps what was saved.
        const auto saved = merge({}, {}, {segment(QStringLiteral("a"), at(s, 1, 1), at(s, 2, 2))}, s);
        QCOMPARE(merge(saved, place(saved, s).drawings, {segment(QStringLiteral("a"), at(s, 1, 1), nowhere)}, s), saved);
        // No bars, no positions.
        QVERIFY(merge({}, {}, {segment(QStringLiteral("a"), at(s, 1, 1), at(s, 2, 2))}, Series{}).isEmpty());
        QCOMPARE(place(saved, Series{}).outside, 1);
    }

    // ── As text ──────────────────────────────────────────────────────────────
    void a_saved_set_reads_back() {
        const Series s = sessions(k15m, kTwoDays);
        PageDrawing note{QStringLiteral("n"), QStringLiteral("simpleAnnotation"), QStringLiteral("RSI"),
                         QStringLiteral("5 > 3 & \"so\""), {at(s, 60, 71.5)}};
        PageDrawing level{QStringLiteral("l"), QStringLiteral("simpleTag"), {}, {}, {at(s, 5, 0.00001234)}};
        const auto saved = merge({}, {}, {note, level}, s);
        QCOMPARE(saved.first().points.first().offset, 9);
        const auto text = QJsonDocument(to_json(saved)).toJson(QJsonDocument::Compact);
        QCOMPARE(from_json(QJsonDocument::fromJson(text).array()), saved);
    }

    void what_is_not_a_drawing_is_left_out() {
        const QByteArray text = R"([
            {"id":"ok","name":"segment","points":[{"t":1766413800000,"s":900,"v":1},{"t":1766413800000,"s":900,"n":-3,"v":2}]},
            {"id":"ok","name":"segment","points":[{"t":1766413800000,"s":900,"v":1}]},
            {"id":"","name":"segment","points":[{"t":1766413800000,"s":900,"v":1}]},
            {"id":"no name","points":[{"t":1766413800000,"s":900,"v":1}]},
            {"id":"no points","name":"segment","points":[]},
            {"id":"no price","name":"segment","points":[{"t":1766413800000,"s":900}]},
            {"id":"no bar","name":"segment","points":[{"v":1}]},
            "text", 5, null, []
        ])";
        const auto read = from_json(QJsonDocument::fromJson(text).array());
        QCOMPARE(ids(read), QStringList{QStringLiteral("ok")});
        QCOMPARE(read.first().points.at(1).offset, -3);
    }

    void the_pages_form_reads_back() {
        const Series s = sessions(k15m, kTwoDays);
        const QVector<PageDrawing> shown{segment(QStringLiteral("a"), at(s, 2, 1.5), at(s, 90, 2))};
        const auto back = page_from_json(page_to_json(shown));
        QCOMPARE(back.size(), 1);
        QCOMPARE(back.first().points.at(0).ms, shown.first().points.at(0).ms);
        QCOMPARE(back.first().points.at(0).index, std::optional<int>(2));
        QVERIFY(!back.first().points.at(1).ms.has_value());
        QCOMPARE(back.first().points.at(1).index, std::optional<int>(90));
        // Positions no chart has do not overflow.
        const auto far = page_from_json({QJsonObject{
            {QStringLiteral("id"), QStringLiteral("f")},
            {QStringLiteral("name"), QStringLiteral("segment")},
            {QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("i"), 1e300}, {QStringLiteral("v"), 1}}}}}});
        QCOMPARE(far.first().points.first().index, std::optional<int>(1000000));
    }

    // ── Axes ─────────────────────────────────────────────────────────────────
    void the_time_axis_follows_the_exchange_data() {
        QTest::addColumn<QString>("symbol");
        QTest::addColumn<int>("choice");
        QTest::addColumn<int>("mode");
        QTest::addColumn<QString>("expected");
        const int automatic = int(AxisZone::Automatic), exchange = int(AxisZone::Exchange),
                  settings = int(AxisZone::Settings);
        const int local = int(TimeZoneMode::Local), fixed = int(TimeZoneMode::Fixed);
        QTest::newRow("a share") << "AAPL" << automatic << local << "America/New_York";
        QTest::newRow("an Indian share") << "RELIANCE.NS" << automatic << local << "Asia/Kolkata";
        QTest::newRow("a share, Settings names a zone") << "AAPL" << automatic << fixed << "Europe/Paris";
        QTest::newRow("a share, exchange chosen") << "AAPL" << exchange << fixed << "America/New_York";
        QTest::newRow("a share, Settings chosen") << "AAPL" << settings << local << "Europe/Paris";
        QTest::newRow("crypto trades on no exchange") << "BTC-USD" << automatic << local << "Europe/Paris";
        QTest::newRow("a rate, exchange chosen") << "EURUSD=X" << exchange << local << "Europe/Paris";
    }
    void the_time_axis_follows_the_exchange() {
        QFETCH(QString, symbol);
        QFETCH(int, choice);
        QFETCH(int, mode);
        QFETCH(QString, expected);
        const Venue* venue = venue_for_symbol(symbol);
        QVERIFY(venue);
        const QTimeZone paris("Europe/Paris"); // what Settings gives here
        const QTimeZone zone = axis_zone(AxisZone(choice), venue, k15m, TimeZoneMode(mode), paris);
        QCOMPARE(QString::fromUtf8(zone.id()), expected);
        // A bar of a day or longer has a date: no zone may move it.
        QCOMPARE(axis_zone(AxisZone(choice), venue, kDaySecs, TimeZoneMode(mode), paris).offsetFromUtc(
                     QDateTime::currentDateTimeUtc()), 0);
    }

    void an_unknown_market_follows_settings() {
        const QTimeZone paris("Europe/Paris");
        QCOMPARE(axis_zone(AxisZone::Automatic, nullptr, k15m, TimeZoneMode::Local, paris).id(), paris.id());
        QCOMPARE(axis_zone(AxisZone::Exchange, nullptr, k15m, TimeZoneMode::Local, paris).id(), paris.id());
        QVERIFY(!has_exchange_time(nullptr));
    }


    void decimals_follow_the_instrument_data() {
        QTest::addColumn<QString>("symbol");
        QTest::addColumn<QString>("currency");
        QTest::addColumn<QVector<double>>("closes");
        QTest::addColumn<int>("quoted");
        QTest::addColumn<bool>("exact");
        QTest::addColumn<int>("decimals");
        QTest::newRow("a share") << "AAPL" << "USD" << QVector<double>{187.4399, 188.01} << -1 << false << 2;
        QTest::newRow("a penny share") << "TINY" << "USD" << QVector<double>{0.0123, 0.0121} << -1 << false << 4;
        QTest::newRow("a share around one dollar") << "TINY" << "USD" << QVector<double>{0.9512, 1.02} << 2 << false << 4;
        QTest::newRow("the feed knows better") << "AAPL" << "USD" << QVector<double>{187.44} << 3 << false << 3;
        QTest::newRow("yen") << "7203.T" << "JPY" << QVector<double>{2845.0, 2851.0} << 2 << false << 0;
        QTest::newRow("yen with a half tick") << "8306.T" << "JPY" << QVector<double>{1845.0, 1850.5} << 2 << false << 1;
        QTest::newRow("pence") << "VOD.L" << "GBp" << QVector<double>{72.34} << -1 << false << 2;
        QTest::newRow("a rate") << "EURUSD=X" << "" << QVector<double>{1.08505, 1.0851} << 4 << true << 5;
        QTest::newRow("a yen rate") << "JPY=X" << "" << QVector<double>{149.123} << 2 << true << 3;
        QTest::newRow("bitcoin") << "BTC-USD" << "USD" << QVector<double>{97012.35, 97000.5} << 2 << true << 2;
        QTest::newRow("a tiny coin") << "SHIB-USD" << "USD" << QVector<double>{0.00001234} << -1 << true << 8;
        QTest::newRow("index futures") << "ES=F" << "" << QVector<double>{6012.25, 6010.5, 6011.75} << 2 << true << 2;
        QTest::newRow("Treasury futures") << "ZN=F" << "" << QVector<double>{110.53125, 110.515625, 110.5}
                                          << 2 << true << 5;
        QTest::newRow("yen futures") << "6J=F" << "" << QVector<double>{0.0066505, 0.006652} << -1 << true << 6;
        QTest::newRow("no bars yet") << "AAPL" << "USD" << QVector<double>{} << -1 << false << 2;
        QTest::newRow("no bars yet, a rate") << "EURUSD=X" << "" << QVector<double>{} << -1 << true << 5;
        QTest::newRow("holes") << "AAPL" << "USD"
                               << QVector<double>{std::numeric_limits<double>::quiet_NaN(), 0.0, 12.5} << -1 << false
                               << 2;
    }
    void decimals_follow_the_instrument() {
        QFETCH(QString, symbol);
        QFETCH(QString, currency);
        QFETCH(QVector<double>, closes);
        QFETCH(int, quoted);
        QFETCH(bool, exact);
        QFETCH(int, decimals);
        QCOMPARE(axis_decimals(closes, quoted, instrument_for_symbol(symbol, currency), exact), decimals);
    }

    void volumes_are_whole_unless_they_are_not() {
        QCOMPARE(volume_decimals({}), 0);
        QCOMPARE(volume_decimals({1200, 0, 35}), 0);
        QCOMPARE(volume_decimals({1234.5678, 900.25}), 2);
        QCOMPARE(volume_decimals({12.3456}), 4);
        QCOMPARE(volume_decimals({0.0123, 0.5}), 6);
        QCOMPARE(volume_decimals({std::numeric_limits<double>::quiet_NaN(), 5}), 0);
    }
};

QTEST_GUILESS_MAIN(TstChartDrawings)
#include "tst_chart_drawings.moc"
