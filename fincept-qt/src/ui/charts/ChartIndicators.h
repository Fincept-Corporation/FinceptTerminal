#pragma once

#include <QVector>

#include <cstdint>
#include <optional>

namespace fincept::ui {

struct BollingerResult {
    QVector<double> upper;
    QVector<double> middle;
    QVector<double> lower;
};

struct VwapResult {
    QVector<double> price;
    QVector<double> deviation; ///< volume-weighted standard deviation of the typical price around it
};

struct PivotResult {
    double pp = 0;
    double r1 = 0, r2 = 0, r3 = 0;
    double s1 = 0, s2 = 0, s3 = 0;
};

enum class PivotType { Standard, Camarilla, Woodie, Fibonacci };

namespace indicators {

QVector<double> sma(const QVector<double>& values, int period);

/// Exponential moving average, seeded with the SMA of the first `period`
/// values (pandas-ta convention). Output[i] is NaN for i < period - 1.
QVector<double> ema(const QVector<double>& values, int period);

/// Volume-weighted average price since the start of the trading session. `sessions` numbers the session of every
/// bar: another number starts again. Without sessions (bars of a day or longer) there is none; NaN until the first
/// volume of a session.
VwapResult vwap(const QVector<double>& highs, const QVector<double>& lows, const QVector<double>& closes,
                const QVector<double>& volumes, const QVector<int>& sessions);

BollingerResult bollinger(const QVector<double>& closes, int period = 20, double num_std = 2.0);

struct DayRange {
    double high = 0, low = 0, close = 0;
};

/// High, low and close of the last day before that of the newest bar. `days` numbers the day of every bar.
std::optional<DayRange> previous_day(const QVector<int64_t>& days, const QVector<double>& highs,
                                     const QVector<double>& lows, const QVector<double>& closes);

PivotResult pivot_points(double high, double low, double close, PivotType type = PivotType::Standard);

} // namespace indicators
} // namespace fincept::ui
