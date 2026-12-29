#pragma once
// Daily bars both the tests and their reference figures can produce exactly: a linear congruential
// generator, one market move and one own move per calendar day. The expected figures in the suites were
// computed from the same series with pandas.

#include "services/markets/MarketDataTypes.h"

#include <QDate>
#include <QDateTime>
#include <QSet>
#include <QTimeZone>
#include <QVector>

namespace lists_sample {

using fincept::services::HistoryPoint;
using fincept::services::QuoteData;

class Lcg {
  public:
    explicit Lcg(qint64 seed) : x_(seed) {}
    double uniform() {
        x_ = (x_ * 1103515245 + 12345) % 2147483648LL;
        return double(x_) / 2147483648.0;
    }
    /// Roughly normal, standard deviation 0.5.
    double bell() {
        const double a = uniform();
        const double b = uniform();
        const double c = uniform();
        return a + b + c - 1.5;
    }

  private:
    qint64 x_ = 0;
};

inline const QDate kFirst(2025, 12, 23);
inline const QDate kLast(2026, 12, 23);

struct Recipe {
    qint64 seed = 1;
    double beta = 0; ///< share of the common move
    double sigma = 0;
    double drift = 0;
    int offset_min = 0; ///< the exchange's midnight against UTC: -300 New York, 330 India
    bool every_day = false;
    QSet<QDate> closed{};
    QDate from = kFirst;
    QDate dividend{};   ///< earlier closes are 0.98 of the traded price
    double wick = 0.01; ///< high and low around the close
    qint64 volume = 1000;
};

inline QVector<HistoryPoint> bars(const Recipe& r) {
    Lcg market(777);
    Lcg own(r.seed);
    double price = 100;
    QVector<HistoryPoint> out;
    for (QDate d = kFirst; d <= kLast; d = d.addDays(1)) {
        const double m = market.bell();
        const double e = own.bell();
        if (d < r.from || (d.dayOfWeek() >= 6 && !r.every_day) || r.closed.contains(d))
            continue;
        price *= 1 + r.drift + r.beta * m + r.sigma * e;
        HistoryPoint p;
        p.timestamp = QDateTime(d, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch() - r.offset_min * 60;
        p.close = price;
        p.open = price;
        p.high = price * (1 + r.wick);
        p.low = price * (1 - r.wick);
        p.volume = r.volume;
        if (r.dividend.isValid() && d < r.dividend)
            p.price_close = price / 0.98;
        out.append(p);
    }
    return out;
}

inline QSet<QDate> us_closed() {
    return {QDate(2025, 12, 25), QDate(2026, 1, 1), QDate(2026, 7, 3), QDate(2026, 9, 7), QDate(2026, 11, 26)};
}
inline QSet<QDate> india_closed() {
    return {QDate(2025, 12, 25), QDate(2026, 1, 26),  QDate(2026, 8, 15), QDate(2026, 10, 2),
            QDate(2026, 10, 20), QDate(2026, 11, 10), QDate(2026, 11, 24)};
}

/// The six series of the reference figures: two that move as one, one on its own, one in India, a coin,
/// and a share listed in July.
inline Recipe recipe(const QString& symbol) {
    struct Series {
        const char* symbol;
        qint64 seed;
        double beta;
        double sigma;
        double drift;
    };
    static constexpr Series kSeries[] = {
        {"AAA", 11, .020, .004, .0010},    {"BBB", 22, .020, .004, .0004}, {"CCC", 33, .002, .016, -.0004},
        {"DDD.NS", 44, .010, .012, .0002}, {"EEE-USD", 55, .015, .030, 0}, {"FFF", 66, .018, .010, .0020},
    };
    Recipe r;
    r.offset_min = -300;
    r.closed = us_closed();
    for (const Series& s : kSeries) {
        if (symbol != QLatin1String(s.symbol))
            continue;
        r.seed = s.seed;
        r.beta = s.beta;
        r.sigma = s.sigma;
        r.drift = s.drift;
    }
    if (symbol == QLatin1String("DDD.NS")) {
        r.offset_min = 330;
        r.closed = india_closed();
    } else if (symbol == QLatin1String("EEE-USD")) {
        r.offset_min = 0;
        r.every_day = true;
        r.closed.clear();
    } else if (symbol == QLatin1String("FFF")) {
        r.from = QDate(2026, 7, 20);
    }
    return r;
}

/// A quote of the session after the last bar.
inline QuoteData quote(const QString& symbol, double last_close, double change_pct,
                       const QDate& session = QDate(2026, 12, 24)) {
    QuoteData q;
    q.symbol = symbol;
    q.price = last_close * (1 + change_pct / 100);
    q.change_pct = change_pct;
    q.previous_close = last_close;
    q.market_date = session.toString(Qt::ISODate);
    q.market_state = QStringLiteral("REGULAR");
    return q;
}

} // namespace lists_sample
