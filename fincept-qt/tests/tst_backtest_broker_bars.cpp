// src/services/backtesting/BacktestBrokerData.h, bt_engine_bars(): the time stamps of a broker's bars
// as the Python engines read them. In milliseconds they were read as the year 55969.

#include "services/backtesting/BacktestBrokerData.h"

#include <QTest>

using fincept::services::backtest::bt_engine_bars;
using fincept::trading::BrokerCandle;

namespace {
const QTimeZone kIndia(5 * 3600 + 30 * 60);

qint64 bb_ms(QDate day, QTime time) {
    return QDateTime(day, time, kIndia).toMSecsSinceEpoch();
}

/// What pandas makes of the bar's `t` (to_datetime(t, unit="s")).
QString bb_read(const QJsonArray& bars, int i) {
    return QDateTime::fromSecsSinceEpoch(bars.at(i).toObject().value("t").toInteger(), QTimeZone::UTC)
        .toString("yyyy-MM-dd HH:mm");
}
} // namespace

class TstBacktestBrokerBars : public QObject {
    Q_OBJECT
  private slots:
    void a_daily_bar_lies_on_its_session() {
        // Midnight in Mumbai is still the day before in London; some brokers stamp the opening.
        const QJsonArray bars = bt_engine_bars({BrokerCandle{bb_ms({2024, 1, 1}, {0, 0}), 1, 4, 0.5, 2, 900, 0},
                                                BrokerCandle{bb_ms({2024, 1, 2}, {9, 15}), 1, 4, 0.5, 2, 900, 0}},
                                               true, kIndia);
        QCOMPARE(bb_read(bars, 0), QStringLiteral("2024-01-01 00:00"));
        QCOMPARE(bb_read(bars, 1), QStringLiteral("2024-01-02 00:00"));
        const QJsonObject bar = bars.at(0).toObject();
        QCOMPARE(bar.value("o").toDouble(), 1.0);
        QCOMPARE(bar.value("h").toDouble(), 4.0);
        QCOMPARE(bar.value("l").toDouble(), 0.5);
        QCOMPARE(bar.value("c").toDouble(), 2.0);
        QCOMPARE(bar.value("v").toDouble(), 900.0);
    }

    void an_intraday_bar_keeps_the_exchanges_clock() {
        const QJsonArray bars =
            bt_engine_bars({BrokerCandle{bb_ms({2024, 1, 1}, {9, 15}), 1, 1, 1, 1, 1, 0}}, false, kIndia);
        QCOMPARE(bb_read(bars, 0), QStringLiteral("2024-01-01 09:15"));
    }
};

QTEST_APPLESS_MAIN(TstBacktestBrokerBars)
#include "tst_backtest_broker_bars.moc"
