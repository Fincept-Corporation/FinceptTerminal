// StreamFeedState: when a price stream counts as live, and which streamed price may
// fill a paper order.

#include "trading/exchanges/StreamFeedState.h"

#include <QJsonArray>
#include <QtTest>

using namespace fincept::trading;

namespace {

QJsonObject report(bool live, const QString& code, qint64 time_ms, const QStringList& stale = {}, int silent_s = 0) {
    return {{"type", "feed"},    {"live", live},         {"code", code},
            {"detail", "raw"},   {"silent_s", silent_s}, {"stale", QJsonArray::fromStringList(stale)},
            {"time_ms", time_ms}};
}

constexpr qint64 kNow = 1'800'000'000'000;

} // namespace

class TestStreamFeedState : public QObject {
    Q_OBJECT

  private slots:
    void a_source_without_reports_is_judged_by_its_process() {
        StreamFeedState s;
        QVERIFY(!s.known());
        QVERIFY(s.live());
        for (int i = 0; i < 1000; ++i)
            QVERIFY(!s.on_check());
        QVERIFY(s.live() && !s.lost() && !s.hung());
    }

    void not_live_until_the_first_price() {
        StreamFeedState s;
        s.on_report(report(false, "starting", kNow), kNow);
        QVERIFY(!s.live());
        QCOMPARE(s.code(), QStringLiteral("starting"));
        QVERIFY(s.on_report(report(true, "live", kNow), kNow));
        QVERIFY(s.live());
        QVERIFY(!s.on_report(report(true, "live", kNow + 5000), kNow + 5000)); // nothing new to show
    }

    void a_stall_and_its_end_are_changes() {
        StreamFeedState s;
        s.on_report(report(true, "live", kNow), kNow);
        QVERIFY(s.on_report(report(false, "silent", kNow, {}, 42), kNow));
        QCOMPARE(s.silent_s(), 42);
        QCOMPARE(s.detail(), QStringLiteral("raw"));
        QVERIFY(s.on_report(report(false, "no_answer", kNow), kNow));
        QVERIFY(s.on_report(report(true, "live", kNow), kNow));
        QVERIFY(s.live());
    }

    void one_stopped_channel_is_a_change_but_the_price_stays_live() {
        StreamFeedState s;
        s.on_report(report(true, "live", kNow), kNow);
        QVERIFY(s.on_report(report(true, "live", kNow, {"orderbook"}), kNow));
        QVERIFY(s.live());
        QCOMPARE(s.stale_channels(), QStringList{"orderbook"});
        QVERIFY(s.on_report(report(true, "live", kNow), kNow));
        QVERIFY(s.stale_channels().isEmpty());
    }

    void missing_reports() {
        StreamFeedState s;
        s.on_report(report(true, "live", kNow), kNow);
        const int lost_at = StreamFeedState::kLostAfterMs / StreamFeedState::kCheckMs;
        for (int i = 1; i < lost_at; ++i)
            QVERIFY(!s.on_check());
        QVERIFY(s.live());
        QVERIFY(s.on_check()); // this one changes it
        QVERIFY(!s.live() && s.lost() && !s.hung());
        QCOMPARE(s.code(), QStringLiteral("lost"));
        for (int i = lost_at; i < StreamFeedState::kRestartAfterMs / StreamFeedState::kCheckMs; ++i)
            QVERIFY(!s.on_check());
        QVERIFY(s.hung());
        QVERIFY(s.on_report(report(true, "live", kNow), kNow)); // it was only slow
        QVERIFY(s.live() && !s.lost());
    }

    void a_terminal_that_cannot_keep_up_is_not_live() {
        StreamFeedState s;
        s.on_report(report(true, "live", kNow), kNow + StreamFeedState::kMaxLagMs - 1);
        QVERIFY(s.live());
        QVERIFY(s.on_report(report(true, "live", kNow), kNow + StreamFeedState::kMaxLagMs));
        QVERIFY(!s.live());
        QCOMPARE(s.code(), QStringLiteral("late"));
        QCOMPARE(s.lag_ms(), StreamFeedState::kMaxLagMs);
        // A stall reported late is still that stall; a clock that runs behind is no lag.
        s.on_report(report(false, "failing", kNow), kNow + 60000);
        QCOMPARE(s.code(), QStringLiteral("failing"));
        s.on_report(report(true, "live", kNow), kNow - 60000);
        QCOMPARE(s.lag_ms(), 0);
        QVERIFY(s.live());
    }

    void odd_reports() {
        StreamFeedState s;
        s.on_report(QJsonObject{{"type", "feed"}}, kNow); // nothing said: not live
        QVERIFY(s.known() && !s.live());
        QCOMPARE(s.lag_ms(), 0);
        s.on_report(report(true, "live", kNow, {}, -5), kNow);
        QCOMPARE(s.silent_s(), 0);
        s.reset();
        QVERIFY(!s.known());
    }

    void price_age() {
        QCOMPARE(stream_price_age_ms(kNow - 1500, kNow, 0), 1500);
        QCOMPARE(stream_price_age_ms(kNow - 1500, kNow, 4000), 5500); // it left the exchange earlier
        QCOMPARE(stream_price_age_ms(kNow - 1500, kNow, -7), 1500);
        QCOMPARE(stream_price_age_ms(0, kNow, 0), -1);        // never received
        QCOMPARE(stream_price_age_ms(kNow + 1, kNow, 0), -1); // the clock was set back
    }

    void only_a_recent_price_fills_a_paper_order() {
        QVERIFY(stream_price_fills_paper(0));
        QVERIFY(stream_price_fills_paper(kPaperPriceMaxAgeMs));
        QVERIFY(!stream_price_fills_paper(kPaperPriceMaxAgeMs + 1));
        QVERIFY(!stream_price_fills_paper(-1));
    }

    void replayed_prints_are_not_the_price_now() {
        QVERIFY(stream_trade_is_current(kNow - 200, kNow));
        QVERIFY(!stream_trade_is_current(kNow - 60000, kNow));
        QVERIFY(stream_trade_is_current(0, kNow));           // no trade time sent
        QVERIFY(stream_trade_is_current(kNow + 5000, kNow)); // this computer's clock is behind
    }
};

QTEST_APPLESS_MAIN(TestStreamFeedState)
#include "tst_stream_feed_state.moc"
