// tst_popup_queue — which pop-up messages show, wait and leave, and where they go
// (ui/notifications/PopupQueue.h).

#include "ui/notifications/PopupQueue.h"

#include <QtTest>

using fincept::ui::popup_area;
using fincept::ui::popup_excerpt;
using fincept::ui::popup_place;
using fincept::ui::PopupMessage;
using fincept::ui::PopupQueue;

namespace {

PopupMessage desktop(const QString& text, int severity = 1) {
    return {severity, QStringLiteral("Fincept Alert"), text, 0, 0};
}

PopupMessage bell(int id, const QString& title, const QString& text) {
    return {1, title, text, id, 0};
}

} // namespace

class TstPopupQueue : public QObject {
    Q_OBJECT
  private slots:
    void an_alert_that_arrives_twice_shows_once();
    void different_events_all_show();
    void the_same_event_later_shows_again();
    void a_message_stays_twenty_seconds();
    void nothing_on_screen_is_replaced();
    void the_oldest_makes_room_only_when_one_waits();
    void the_message_under_the_pointer_stays();
    void a_closed_message_is_forgotten();
    void messages_show_in_the_order_they_came();
    void a_flood_ends_with_a_count();
    void a_second_flood_gets_its_own_count();
    void long_texts_are_cut_with_a_mark_data();
    void long_texts_are_cut_with_a_mark();
    void the_window_in_use_decides_the_place_data();
    void the_window_in_use_decides_the_place();
    void pop_ups_fill_the_first_free_place();
    void one_that_does_not_fit_waits();
    void a_place_is_found_even_in_a_tiny_area();
};

void TstPopupQueue::an_alert_that_arrives_twice_shows_once() {
    // A scan: the desktop message first, then the bell with the same text.
    PopupQueue q;
    QVERIFY(q.add(desktop("AAPL — RSI below 30"), 0));
    QVERIFY(!q.add(bell(1, "Alert: Oversold", "AAPL — RSI below 30"), 3));

    // The other way round.
    QVERIFY(q.add(bell(2, "Watchlist alert: AAPL", "AAPL: Price at or above 180.00"), 5));
    QVERIFY(!q.add(desktop("AAPL: Price at or above 180.00"), 6));

    // A desktop message that carries the title in its text.
    QVERIFY(q.add(desktop("WATCH \"oil\": OPEC cuts\nReuters"), 10));
    QVERIFY(!q.add(bell(3, "WATCH \"oil\": OPEC cuts", "Reuters"), 12));

    // The same desktop message over and over.
    QVERIFY(q.add(desktop("Could not save"), 20));
    QVERIFY(!q.add(desktop("Could not save"), 900));
}

void TstPopupQueue::different_events_all_show() {
    PopupQueue q;
    // Two headlines of one source: the texts are equal, the events are not.
    QVERIFY(q.add(bell(1, "BREAKING: A", "Reuters"), 0));
    QVERIFY(q.add(bell(2, "BREAKING: B", "Reuters"), 0));
    // Two orders filled alike.
    QVERIFY(q.add(bell(3, "Order filled", "BUY 10 AAPL at 180.00"), 0));
    QVERIFY(q.add(bell(4, "Order filled", "BUY 10 AAPL at 180.00"), 0));
    // The same condition on two symbols.
    QVERIFY(q.add(desktop("AAPL: New 52-week high"), 0));
    QVERIFY(q.add(desktop("MSFT: New 52-week high"), 0));
    // No text at all.
    QVERIFY(q.add(bell(5, "First", {}), 0));
    QVERIFY(q.add(bell(6, "Second", {}), 0));
}

void TstPopupQueue::the_same_event_later_shows_again() {
    PopupQueue q;
    QVERIFY(q.add(desktop("Connection lost"), 1'000));
    QVERIFY(!q.add(desktop("Connection lost"), 1'000 + PopupQueue::kSameEventMs));
    QVERIFY(q.add(desktop("Connection lost"), 1'001 + PopupQueue::kSameEventMs));
}

void TstPopupQueue::a_message_stays_twenty_seconds() {
    PopupQueue q;
    QCOMPARE(q.next_change(0), qint64(-1));
    q.add(desktop("One"), 1'000);
    QVERIFY(q.has_waiting());
    QCOMPARE(q.next().text, QStringLiteral("One"));
    const int id = q.show_next(1'000);
    QVERIFY(!q.has_waiting());
    QCOMPARE(q.next_change(1'000), PopupQueue::kShowMs);
    QVERIFY(q.expired(20'999).isEmpty());
    QCOMPARE(q.expired(21'000), QList<int>{id});
    QCOMPARE(q.next_change(30'000), qint64(0));
}

void TstPopupQueue::nothing_on_screen_is_replaced() {
    PopupQueue q;
    q.add(desktop("One"), 0);
    q.show_next(0);
    q.add(desktop("Two"), 1'000);
    QVERIFY(q.has_waiting());
    QVERIFY(q.expired(5'999).isEmpty());
    QVERIFY(q.giving_way(5'999).isEmpty());
}

void TstPopupQueue::the_oldest_makes_room_only_when_one_waits() {
    PopupQueue q;
    q.add(desktop("One"), 0);
    const int one = q.show_next(0);
    q.add(desktop("Two"), 100);
    const int two = q.show_next(100);
    // Room for both: nobody has to go before the time is up.
    QVERIFY(q.giving_way(19'000).isEmpty());

    q.add(desktop("Three"), 7'000);
    QCOMPARE(q.giving_way(7'000), QList<int>{one}); // one waits, one leaves
    QCOMPARE(q.next_change(3'000), qint64(3'000));
    q.remove(one);
    const int three = q.show_next(7'000);
    QVERIFY(q.giving_way(19'000).isEmpty());

    q.add(desktop("Four"), 14'000);
    q.add(desktop("Five"), 14'000);
    q.add(desktop("Six"), 14'000);
    QCOMPARE(q.giving_way(14'000), (QList<int>{two, three}));
}

void TstPopupQueue::the_message_under_the_pointer_stays() {
    PopupQueue q;
    q.add(desktop("One"), 0);
    const int one = q.show_next(0);
    q.hold(one, true, 5'000);
    QVERIFY(q.expired(60'000).isEmpty());
    QCOMPARE(q.next_change(60'000), qint64(-1));
    q.add(desktop("Two"), 60'000);
    QVERIFY(q.giving_way(60'000).isEmpty());

    // It does not vanish the moment the pointer leaves.
    q.hold(one, false, 61'000);
    QVERIFY(q.expired(62'999).isEmpty());
    QCOMPARE(q.next_change(61'000), PopupQueue::kAfterPointerMs);
    QCOMPARE(q.expired(63'000), QList<int>{one});

    // Touching a fresh message does not shorten its time.
    const int two = q.show_next(61'000);
    q.hold(two, true, 61'500);
    q.hold(two, false, 62'000);
    QVERIFY(!q.expired(70'000).contains(two));
    QVERIFY(q.expired(81'000).contains(two));
}

void TstPopupQueue::a_closed_message_is_forgotten() {
    PopupQueue q;
    q.add(desktop("One"), 0);
    const int one = q.show_next(0);
    q.remove(one);
    q.remove(one);
    q.hold(one, true, 1);
    QVERIFY(q.expired(100'000).isEmpty());
    QCOMPARE(q.next_change(0), qint64(-1));
}

void TstPopupQueue::messages_show_in_the_order_they_came() {
    PopupQueue q;
    for (int i = 0; i < PopupQueue::kMaxWaiting; ++i)
        QVERIFY(q.add(desktop(QStringLiteral("Alert %1").arg(i)), i));
    for (int i = 0; i < PopupQueue::kMaxWaiting; ++i) {
        QCOMPARE(q.next().text, QStringLiteral("Alert %1").arg(i));
        QCOMPARE(q.next().left_out, 0);
        q.show_next(200);
    }
    QVERIFY(!q.has_waiting());
}

void TstPopupQueue::a_flood_ends_with_a_count() {
    PopupQueue q;
    for (int i = 0; i < 100; ++i)
        QVERIFY(q.add(desktop(QStringLiteral("Match %1").arg(i), i == 60 ? 3 : 2), i));
    for (int i = 0; i < PopupQueue::kMaxWaiting; ++i) {
        QCOMPARE(q.next().text, QStringLiteral("Match %1").arg(i));
        q.show_next(200);
    }
    QVERIFY(q.has_waiting());
    QCOMPARE(q.next().left_out, 100 - PopupQueue::kMaxWaiting);
    QCOMPARE(q.next().severity, 3); // the gravest of them
    q.show_next(200);
    QVERIFY(!q.has_waiting());
}

void TstPopupQueue::a_second_flood_gets_its_own_count() {
    PopupQueue q;
    int n = 0;
    const auto more = [&q, &n](int count) {
        for (int i = 0; i < count; ++i, ++n)
            QVERIFY(q.add(desktop(QStringLiteral("Match %1").arg(n)), 0));
    };
    more(12); // ten and "2 more"
    q.show_next(0);
    more(3); // still full with the count in it: 5 more
    q.show_next(0);
    q.show_next(0);
    more(1); // room again behind the count
    QStringList order;
    while (q.has_waiting()) {
        order << (q.next().left_out > 0 ? QStringLiteral("+%1").arg(q.next().left_out) : q.next().text);
        q.show_next(0);
    }
    QCOMPARE(order, (QStringList{"Match 3", "Match 4", "Match 5", "Match 6", "Match 7", "Match 8", "Match 9", "+5",
                                 "Match 15"}));
}

void TstPopupQueue::long_texts_are_cut_with_a_mark_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("shown");
    const QString mark(QChar(0x2026));
    const QString chart = QString::fromUtf8("\xF0\x9F\x93\x88"); // one character, two UTF-16 units
    QTest::newRow("empty") << QString() << QString();
    QTest::newRow("fits") << QStringLiteral("AAPL at 180") << QStringLiteral("AAPL at 180");
    QTest::newRow("exactly") << QString(20, 'a') << QString(20, 'a');
    QTest::newRow("spaces around") << QStringLiteral("  AAPL \n") << QStringLiteral("AAPL");
    QTest::newRow("at a word") << QStringLiteral("AAPL is at or above 180") << QStringLiteral("AAPL is at or above") + mark;
    QTest::newRow("no word to cut at") << QString(30, 'a') << QString(20, 'a') + mark;
    QTest::newRow("lines") << QStringLiteral("a\nb\nc\nd\ne") << QStringLiteral("a\nb\nc") + mark;
    QTest::newRow("three lines") << QStringLiteral("a\nb\nc") << QStringLiteral("a\nb\nc");
    QTest::newRow("never half a character") << QString(19, 'a') + chart + chart << QString(19, 'a') + mark;
}

void TstPopupQueue::long_texts_are_cut_with_a_mark() {
    QFETCH(QString, text);
    QFETCH(QString, shown);
    QCOMPARE(popup_excerpt(text, 3, 20), shown);
}

void TstPopupQueue::the_window_in_use_decides_the_place_data() {
    QTest::addColumn<QRect>("window");
    QTest::addColumn<QRect>("screen");
    QTest::addColumn<QPoint>("corner");

    const QRect first(0, 0, 1920, 1040);
    QTest::newRow("maximised") << QRect(0, 64, 1920, 950) << first << QPoint(1548, 76);
    QTest::newRow("second monitor to the right")
        << QRect(1920, 64, 2560, 1300) << QRect(1920, 0, 2560, 1400) << QPoint(4108, 76);
    QTest::newRow("monitor to the left")
        << QRect(-1500, 100, 1200, 700) << QRect(-1920, 0, 1920, 1040) << QPoint(-672, 112);
    QTest::newRow("monitor above") << QRect(100, -900, 900, 700) << QRect(0, -1080, 1920, 1040) << QPoint(628, -888);
    QTest::newRow("half off the right edge") << QRect(1200, 200, 1200, 700) << first << QPoint(1548, 212);
    QTest::newRow("almost off the screen") << QRect(1900, 200, 1200, 700) << first << QPoint(1548, 12);
    QTest::newRow("no window") << QRect() << first << QPoint(1548, 12);
    QTest::newRow("window too small") << QRect(50, 50, 200, 80) << first << QPoint(1548, 12);
}

void TstPopupQueue::the_window_in_use_decides_the_place() {
    QFETCH(QRect, window);
    QFETCH(QRect, screen);
    QFETCH(QPoint, corner);
    const QSize card(360, 90);
    const auto place = popup_place(popup_area(window, screen, QSize(384, 120)), card, {}, 12);
    QVERIFY(place.has_value());
    QCOMPARE(*place, corner);
    QVERIFY(screen.contains(QRect(*place, card)));
}

void TstPopupQueue::pop_ups_fill_the_first_free_place() {
    const QRect area(0, 0, 1000, 500);
    const QSize card(360, 100);
    const QRect a(QPoint(628, 12), card);
    const QRect b(QPoint(628, 124), card);
    const QRect c(QPoint(628, 236), card);
    QCOMPARE(popup_place(area, card, {a}, 12), std::optional(b.topLeft()));
    QCOMPARE(popup_place(area, card, {b, a}, 12), std::optional(c.topLeft()));
    // The first one was closed: its place is used again, the others stay where they are.
    QCOMPARE(popup_place(area, card, {b, c}, 12), std::optional(a.topLeft()));
    // A taller one does not fit into the gap.
    QCOMPARE(popup_place(area, QSize(360, 140), {a, c}, 12), std::optional(QPoint(628, 348)));
    // One on another monitor takes nothing away.
    QCOMPARE(popup_place(area, card, {QRect(QPoint(1628, 12), card)}, 12), std::optional(a.topLeft()));
}

void TstPopupQueue::one_that_does_not_fit_waits() {
    const QRect area(0, 0, 1000, 340);
    const QSize card(360, 100);
    const QList<QRect> taken{QRect(QPoint(628, 12), card), QRect(QPoint(628, 124), card)};
    QCOMPARE(popup_place(area, card, taken, 12), std::optional(QPoint(628, 236)));
    QVERIFY(!popup_place(area, QSize(360, 105), taken, 12).has_value());
}

void TstPopupQueue::a_place_is_found_even_in_a_tiny_area() {
    const QRect area(0, 0, 300, 80);
    QCOMPARE(popup_place(area, QSize(360, 100), {}, 12), std::optional(QPoint(0, 0)));
    QCOMPARE(popup_place(area, QSize(200, 75), {}, 12), std::optional(QPoint(88, 5)));
}

QTEST_GUILESS_MAIN(TstPopupQueue)
#include "tst_popup_queue.moc"
