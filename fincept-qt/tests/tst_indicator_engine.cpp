// Unit tests for src/algo_engine/IndicatorEngine.{h,cpp}
//
// IndicatorEngine.cpp includes only its own header, which includes
// algo_engine/AlgoEngineTypes.h (Qt Core types + plain aggregate structs, no
// .cpp of its own). One extra translation unit, no service, network or broker
// linkage.
//
// The headline case is the NaN prefix. sma_series() and ema_series() both emit
// a series whose first period-1 samples are NaN, and four call sites feed such
// a series straight back in: DEMA and TEMA (EMA of an EMA), MACD (signal line
// over the MACD line) and Stochastic (%D over %K). A seed window that starts at
// index 0 therefore sums NaN, and neither the rolling sum nor the EMA recursion
// ever recovers. DEMA, TEMA and MACD report "insufficient data" on any history
// at all, and %D silently degrades to %K.

#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/IndicatorEngine.h"

#include <QJsonObject>
#include <QString>
#include <QTest>
#include <QVector>

#include <algorithm>
#include <cmath>

using fincept::algo::IndicatorEngine;
using fincept::algo::IndicatorResult;
using fincept::algo::OhlcvCandle;

namespace {

// A rising series, far longer than any default period in the catalogue
// (the largest is Ichimoku's senkou = 52). Nothing here is borderline: if an
// indicator cannot produce a value from 500 bars, it cannot produce one at all.
QVector<OhlcvCandle> rising_candles(int n = 500) {
    QVector<OhlcvCandle> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        OhlcvCandle c;
        c.open_time = i;
        c.close_time = i;
        c.close = 100.0 + i * 0.5;
        c.open = c.close - 0.25;
        c.high = c.close + 1.0;
        c.low = c.close - 1.0;
        c.volume = 1000;
        c.is_closed = true;
        out.append(c);
    }
    return out;
}

// %K oscillates only if the price does. A straight line pins %K to a constant,
// which would make the %D-equals-%K defect invisible.
QVector<OhlcvCandle> oscillating_candles(int n = 200) {
    QVector<OhlcvCandle> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        OhlcvCandle c;
        c.open_time = i;
        c.close_time = i;
        c.close = 100.0 + 10.0 * std::sin(i * 0.3);
        c.open = c.close;
        c.high = c.close + 0.5;
        c.low = c.close - 0.5;
        c.volume = 1000;
        c.is_closed = true;
        out.append(c);
    }
    return out;
}

QString why(const IndicatorResult& r) {
    return r.valid ? QStringLiteral("(valid)") : r.error;
}

} // namespace

class TstIndicatorEngine : public QObject {
    Q_OBJECT

  private slots:
    // Baseline: the two helpers work when nobody feeds them a NaN prefix.
    void sma_and_ema_produce_values();

    // EMA of an EMA.
    void dema_produces_a_value_from_ample_history();
    void tema_produces_a_value_from_ample_history();

    // EMA of the MACD line.
    void macd_produces_a_signal_line_from_ample_history();

    // SMA of %K.
    void stochastic_d_is_the_average_of_the_last_k_values();

    // Final bands with Wilder's ATR.
    void supertrend_matches_a_hand_worked_series();
    void supertrend_matches_the_textbook_on_a_random_walk();
    void previous_is_the_value_one_bar_earlier();
    void the_cloud_is_the_one_projected_to_this_bar();
    void a_price_level_changes_no_percentage();

    // The clamp in compute() must keep holding.
    void unknown_indicator_is_reported_as_such();
};

void TstIndicatorEngine::sma_and_ema_produce_values() {
    const auto candles = rising_candles();
    QJsonObject p;
    p["period"] = 20;

    const auto sma = IndicatorEngine::compute(QStringLiteral("SMA"), candles, p, QStringLiteral("value"));
    QVERIFY2(sma.valid, qPrintable(why(sma)));
    QVERIFY(std::isfinite(sma.current.value(QStringLiteral("value"))));

    const auto ema = IndicatorEngine::compute(QStringLiteral("EMA"), candles, p, QStringLiteral("value"));
    QVERIFY2(ema.valid, qPrintable(why(ema)));
    QVERIFY(std::isfinite(ema.current.value(QStringLiteral("value"))));
}

void TstIndicatorEngine::dema_produces_a_value_from_ample_history() {
    const auto candles = rising_candles();
    QJsonObject p;
    p["period"] = 20; // the catalogue default in AlgoTradingTypes.h

    const auto r = IndicatorEngine::compute(QStringLiteral("DEMA"), candles, p, QStringLiteral("value"));
    QVERIFY2(r.valid, qPrintable(why(r)));
    const double v = r.current.value(QStringLiteral("value"));
    QVERIFY(std::isfinite(v));

    // DEMA exists to cut the lag of a plain EMA. On a strictly rising series it
    // must therefore sit above it, which also rules out a value that merely
    // happens to be finite.
    const auto ema = IndicatorEngine::compute(QStringLiteral("EMA"), candles, p, QStringLiteral("value"));
    QVERIFY(ema.valid);
    QVERIFY2(v > ema.current.value(QStringLiteral("value")),
             qPrintable(QStringLiteral("DEMA %1 <= EMA %2").arg(v).arg(ema.current.value(QStringLiteral("value")))));
}

void TstIndicatorEngine::tema_produces_a_value_from_ample_history() {
    const auto candles = rising_candles();
    QJsonObject p;
    p["period"] = 20;

    const auto r = IndicatorEngine::compute(QStringLiteral("TEMA"), candles, p, QStringLiteral("value"));
    QVERIFY2(r.valid, qPrintable(why(r)));
    const double v = r.current.value(QStringLiteral("value"));
    QVERIFY(std::isfinite(v));

    // Same lag argument as DEMA. Not compared against DEMA: on a perfectly
    // linear ramp both land exactly on the current price, so that comparison
    // would assert an artefact of the test data rather than the indicator.
    const auto ema = IndicatorEngine::compute(QStringLiteral("EMA"), candles, p, QStringLiteral("value"));
    QVERIFY(ema.valid);
    QVERIFY2(v > ema.current.value(QStringLiteral("value")),
             qPrintable(QStringLiteral("TEMA %1 <= EMA %2").arg(v).arg(ema.current.value(QStringLiteral("value")))));
}

void TstIndicatorEngine::macd_produces_a_signal_line_from_ample_history() {
    const auto candles = rising_candles();
    QJsonObject p; // catalogue defaults: fast 12, slow 26, signal 9

    const auto r = IndicatorEngine::compute(QStringLiteral("MACD"), candles, p, QStringLiteral("line"));
    QVERIFY2(r.valid, qPrintable(why(r)));

    const double line = r.current.value(QStringLiteral("line"));
    const double signal = r.current.value(QStringLiteral("signal_line"));
    const double hist = r.current.value(QStringLiteral("histogram"));
    QVERIFY(std::isfinite(line));
    QVERIFY(std::isfinite(signal));
    QCOMPARE(hist, line - signal);
}

void TstIndicatorEngine::stochastic_d_is_the_average_of_the_last_k_values() {
    const auto candles = oscillating_candles();
    QJsonObject p;
    p["k_period"] = 14;
    p["d_period"] = 3;

    // %D is the d_period SMA of %K. ConditionEvaluator reaches earlier bars by
    // trimming the candle window, so read %K the same way rather than
    // recomputing the stochastic formula here.
    const int n = candles.size();
    double k[3];
    for (int back = 0; back < 3; ++back) {
        const auto r =
            IndicatorEngine::compute(QStringLiteral("STOCHASTIC"), candles.mid(0, n - back), p, QStringLiteral("k"));
        QVERIFY2(r.valid, qPrintable(why(r)));
        k[back] = r.current.value(QStringLiteral("k"));
        QVERIFY(std::isfinite(k[back]));
    }

    const auto r = IndicatorEngine::compute(QStringLiteral("STOCHASTIC"), candles, p, QStringLiteral("d"));
    QVERIFY2(r.valid, qPrintable(why(r)));
    const double d = r.current.value(QStringLiteral("d"));

    // Guard the guard: on this series the three %K samples differ, so a %D that
    // simply echoes %K cannot pass by coincidence.
    QVERIFY(std::abs(k[0] - k[1]) > 1e-6);
    QCOMPARE(d, (k[0] + k[1] + k[2]) / 3.0);
}

void TstIndicatorEngine::supertrend_matches_a_hand_worked_series() {
    // Period 2, multiplier 1. Worked by hand: true range, ATR = (ATR + TR) / 2, bands around the middle
    // of the bar, the band that only moves towards the price, and the close that passes it.
    struct Row {
        double high, low, close, line;
        int direction;
    };
    const Row rows[] = {
        {10, 8, 9, 0, 0},
        {11, 9, 10, 0, 0},
        {12, 10, 11, 13, -1},         // ATR 2: 11 + 2, the first line
        {13, 11, 12.5, 13, -1},       // 12 + 2 = 14 is further away, 13 stays
        {15, 12.5, 14.5, 11.5, 1},    // ATR 2.25; the close passes 13: up, on the lower band 13.75 - 2.25
        {15, 13, 13.5, 11.875, 1},    // ATR 2.125; the band rises to 14 - 2.125
        {13, 11, 11.5, 14.3125, -1},  // ATR 2.3125; the close falls below 11.875: down, on 12 + 2.3125
        {12, 10, 10.5, 13.15625, -1}, // ATR 2.15625; the band falls to 11 + 2.15625
    };
    const QJsonObject params{{"period", 2}, {"multiplier", 1.0}};
    QVector<OhlcvCandle> bars;
    for (const Row& row : rows) {
        OhlcvCandle c;
        c.high = row.high;
        c.low = row.low;
        c.close = c.open = row.close;
        bars.append(c);
        const auto r = IndicatorEngine::compute(QStringLiteral("SUPERTREND"), bars, params, QStringLiteral("value"));
        if (row.direction == 0) {
            QVERIFY(!r.valid);
            continue;
        }
        QVERIFY2(r.valid, qPrintable(why(r)));
        QCOMPARE(r.current.value(QStringLiteral("value")), row.line);
        QCOMPARE(int(r.current.value(QStringLiteral("direction"))), row.direction);
        if (bars.size() == 3)
            QVERIFY(!r.previous.contains(QStringLiteral("value"))); // no bar before the first line
        else
            QCOMPARE(r.previous.value(QStringLiteral("value")), rows[bars.size() - 2].line);
    }
}

void TstIndicatorEngine::a_price_level_changes_no_percentage() {
    // The same moves at a price of 100 and at one of 0.0000000005. A fixed "too small to divide by" of
    // 1e-10 read the cheap coin as RSI 100 and Stochastic 50, whatever it did.
    const QVector<OhlcvCandle> bars = oscillating_candles();
    QVector<OhlcvCandle> cheap = bars;
    for (OhlcvCandle& c : cheap)
        for (double* v : {&c.open, &c.high, &c.low, &c.close})
            *v *= 5e-12;
    const QPair<const char*, const char*> figures[] = {
        {"RSI", "value"},   {"STOCHASTIC", "k"},   {"CCI", "value"}, {"WILLIAMS_R", "value"},  {"MFI", "value"},
        {"ADX", "plus_di"}, {"ADX", "minus_di"},   {"ADX", "value"}, {"BOLLINGER", "pct_b"},   {"CMF", "value"},
        {"ROC", "value"},   {"BOLLINGER", "width"}};
    for (const auto& [name, field] : figures) {
        const auto dear = IndicatorEngine::compute(QLatin1String(name), bars, {}, QLatin1String(field));
        const auto low = IndicatorEngine::compute(QLatin1String(name), cheap, {}, QLatin1String(field));
        QVERIFY2(dear.valid && low.valid, name);
        const double a = dear.current.value(QLatin1String(field)), b = low.current.value(QLatin1String(field));
        QVERIFY2(std::abs(a - b) < 1e-6, qPrintable(QStringLiteral("%1: %2 and %3").arg(QLatin1String(name)).arg(a).arg(b)));
    }
}

void TstIndicatorEngine::the_cloud_is_the_one_projected_to_this_bar() {
    // Senkou A and B are drawn 26 bars ahead: over the last bar stands what was worked out then.
    const QVector<OhlcvCandle> bars = oscillating_candles();
    const auto now = IndicatorEngine::compute(QStringLiteral("ICHIMOKU"), bars, {}, QStringLiteral("senkou_a"));
    const auto then = IndicatorEngine::compute(QStringLiteral("ICHIMOKU"), bars.mid(0, bars.size() - 26), {},
                                               QStringLiteral("tenkan_sen"));
    QVERIFY(now.valid && then.valid);
    const double a = (then.current.value(QStringLiteral("tenkan_sen")) + then.current.value(QStringLiteral("kijun_sen"))) / 2;
    QVERIFY(std::abs(now.current.value(QStringLiteral("senkou_a")) - a) < 1e-9);
    // Not enough bars is an answer, reading past them is none.
    const auto fields = [&bars](int n) {
        return IndicatorEngine::compute(QStringLiteral("ICHIMOKU"), bars.mid(0, n), {}, QStringLiteral("senkou_a")).current;
    };
    QVERIFY(!fields(77).contains(QStringLiteral("senkou_a")));
    QVERIFY(fields(78).contains(QStringLiteral("senkou_a")) && fields(78).contains(QStringLiteral("senkou_b")));
    QVERIFY(fields(26).contains(QStringLiteral("kijun_sen"))); // the lines do not wait for the cloud
    QVERIFY(fields(25).isEmpty());
    QVERIFY(!IndicatorEngine::compute(QStringLiteral("ICHIMOKU"), bars.mid(0, 60),
                                      QJsonObject{{"tenkan", 100}, {"kijun", 5}, {"senkou", 10}},
                                      QStringLiteral("tenkan_sen"))
                 .valid);
}

void TstIndicatorEngine::previous_is_the_value_one_bar_earlier() {
    // ADX used to hand back the current +DI and -DI as those of the bar before.
    const QVector<OhlcvCandle> bars = oscillating_candles();
    const QVector<OhlcvCandle> before = bars.mid(0, bars.size() - 1);
    for (const char* name : {"SMA", "EMA", "RSI", "MACD", "STOCHASTIC", "CCI", "ROC", "ADX", "SUPERTREND", "AROON",
                             "ICHIMOKU", "ATR", "BOLLINGER", "KELTNER", "DONCHIAN"}) {
        const auto now = IndicatorEngine::compute(QLatin1String(name), bars, {}, QStringLiteral("value"));
        const auto earlier = IndicatorEngine::compute(QLatin1String(name), before, {}, QStringLiteral("value"));
        QVERIFY2(now.valid && earlier.valid, name);
        QVERIFY2(!now.previous.isEmpty(), name);
        for (auto it = now.previous.cbegin(); it != now.previous.cend(); ++it)
            QVERIFY2(std::abs(it.value() - earlier.current.value(it.key())) < 1e-9,
                     qPrintable(QLatin1String(name) + QLatin1Char('.') + it.key()));
    }
}

void TstIndicatorEngine::supertrend_matches_the_textbook_on_a_random_walk() {
    // The definition written out over whole series, independent of the engine's running form.
    const int n = 1500;
    const int period = 10;
    const double multiplier = 3.0;
    QVector<OhlcvCandle> bars;
    quint32 seed = 12345;
    const auto uniform = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0;
    };
    double price = 100.0;
    for (int i = 0; i < n; ++i) {
        OhlcvCandle c;
        c.open = price;
        price += (uniform() - 0.5) * 2.0;
        c.close = price;
        c.high = std::max(c.open, c.close) + uniform() * 0.5;
        c.low = std::min(c.open, c.close) - uniform() * 0.5;
        bars.append(c);
    }
    QVector<double> atr(n), upper(n), lower(n), line(n);
    QVector<int> direction(n, -1);
    const auto range = [&bars](int i) {
        return std::max({bars[i].high - bars[i].low, std::abs(bars[i].high - bars[i - 1].close),
                         std::abs(bars[i].low - bars[i - 1].close)});
    };
    for (int i = 1; i <= period; ++i)
        atr[period] += range(i) / period;
    for (int i = period + 1; i < n; ++i)
        atr[i] = atr[i - 1] + (range(i) - atr[i - 1]) / period;
    int turns = 0;
    for (int i = period; i < n; ++i) {
        const double mid = (bars[i].high + bars[i].low) / 2;
        const double up = mid + multiplier * atr[i];
        const double low = mid - multiplier * atr[i];
        const bool first = i == period;
        const double before = first ? 0 : bars[i - 1].close;
        upper[i] = first || before > upper[i - 1] ? up : std::min(up, upper[i - 1]);
        lower[i] = first || before < lower[i - 1] ? low : std::max(low, lower[i - 1]);
        if (!first)
            direction[i] =
                direction[i - 1] < 0 ? (bars[i].close > upper[i] ? 1 : -1) : (bars[i].close < lower[i] ? -1 : 1);
        line[i] = direction[i] > 0 ? lower[i] : upper[i];
        turns += !first && direction[i] != direction[i - 1];
    }
    QVERIFY2(turns > 20, qPrintable(QString::number(turns)));

    const QJsonObject params{{"period", period}, {"multiplier", multiplier}};
    for (int i = period; i < n; i += 7) {
        const auto r =
            IndicatorEngine::compute(QStringLiteral("SUPERTREND"), bars.mid(0, i + 1), params, QStringLiteral("value"));
        QVERIFY(r.valid);
        QVERIFY2(std::abs(r.current.value(QStringLiteral("value")) - line[i]) < 1e-9, qPrintable(QString::number(i)));
        QCOMPARE(int(r.current.value(QStringLiteral("direction"))), direction[i]);
    }

    // Live evaluation sees the last 500 bars only: the start of the window must not show in the result.
    for (int i = 600; i < n; i += 11) {
        const auto r = IndicatorEngine::compute(QStringLiteral("SUPERTREND"), bars.mid(i - 499, 500), params,
                                                QStringLiteral("value"));
        QVERIFY2(std::abs(r.current.value(QStringLiteral("value")) - line[i]) < 1e-9, qPrintable(QString::number(i)));
    }
}

void TstIndicatorEngine::unknown_indicator_is_reported_as_such() {
    const auto r =
        IndicatorEngine::compute(QStringLiteral("NOPE"), rising_candles(10), QJsonObject(), QStringLiteral("value"));
    QVERIFY(!r.valid);
    QVERIFY2(r.error.contains(QStringLiteral("Unknown indicator")), qPrintable(r.error));
}

QTEST_GUILESS_MAIN(TstIndicatorEngine)
#include "tst_indicator_engine.moc"
