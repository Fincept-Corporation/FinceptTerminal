// PriceBehaviour: falls and recoveries with their dates, the window, and what is said about them.
// The statistics behind it (quantiles, cone, volume by price) have their own suites.

#include "services/equity/PriceBehaviour.h"

#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <optional>
#include <utility>

using namespace fincept::services::equity;
using fincept::services::equity::tmath::Bars;
using Kind = PriceFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

qint64 at(const char* day) {
    return QDateTime(QDate::fromString(QString::fromLatin1(day), Qt::ISODate), QTime(0, 0), QTimeZone::UTC)
        .toSecsSinceEpoch();
}

void push(Bars& b, qint64 time, double close, double volume = 100) {
    b.time.append(time);
    b.open.append(close);
    b.high.append(close * 1.01);
    b.low.append(close * 0.99);
    b.close.append(close);
    b.volume.append(volume);
}

Bars series(std::initializer_list<std::pair<const char*, double>> days) {
    Bars b;
    for (const auto& [day, close] : days)
        push(b, at(day), close);
    return b;
}

/// Closes on consecutive weekdays (or on every day).
Bars run(const QVector<double>& closes, bool weekends = false, const char* first = "2015-01-05") {
    Bars b;
    QDate d = QDate::fromString(QString::fromLatin1(first), Qt::ISODate);
    for (const double c : closes) {
        while (!weekends && d.dayOfWeek() > 5)
            d = d.addDays(1);
        push(b, QDateTime(d, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch(), c);
        d = d.addDays(1);
    }
    return b;
}

/// A copy: the list is often a temporary.
std::optional<PriceFact> find(const QVector<PriceFact>& facts, Kind kind) {
    for (const PriceFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return std::nullopt;
}

} // namespace

class TstPriceBehaviour : public QObject {
    Q_OBJECT
  private slots:
    void falls_have_dates_and_durations() {
        const PriceBehaviour p = price_behaviour(series({{"2020-01-01", 100},
                                                         {"2020-01-02", 110},
                                                         {"2020-01-10", 99},
                                                         {"2020-01-20", 104.5},
                                                         {"2020-02-01", 110},
                                                         {"2020-02-02", 120},
                                                         {"2020-02-12", 96},
                                                         {"2020-02-22", 108}}),
                                                 0);
        QCOMPARE(p.days, 8);
        QCOMPARE(p.falls.size(), 2);
        const PriceFall& open = p.falls.at(0); // the deeper one first
        NEAR(open.depth, -0.20, 1e-12);
        QVERIFY(open.open());
        QCOMPARE(open.high, at("2020-02-02"));
        QCOMPARE(open.low, at("2020-02-12"));
        QCOMPARE(open.days_down, 10);
        QCOMPARE(open.days_back, 10); // until the last day
        const PriceFall& closed = p.falls.at(1);
        NEAR(closed.depth, -0.10, 1e-12);
        QCOMPARE(closed.high, at("2020-01-02"));
        QCOMPARE(closed.regained, at("2020-02-01"));
        QCOMPARE(closed.days_down, 8);
        QCOMPARE(closed.days_back, 22);
        QCOMPARE(closed.days(), 30);
        NEAR(p.now_under, -0.10, 1e-12);
        NEAR(p.high, 120, 1e-12);
        QCOMPARE(p.high_time, at("2020-02-02"));
        NEAR(p.under_rank, 100.0 * 5 / 8, 1e-9); // 0, 0, −5 %, 0, 0 were less deep; −20 % and −10 % were not
        QCOMPARE(p.counted, 0);                  // two falls are no habit
    }

    void the_window_keeps_an_older_high() {
        const Bars b = series({{"2010-01-04", 50},
                               {"2010-06-01", 200},
                               {"2011-01-03", 80},
                               {"2012-01-02", 210},
                               {"2019-01-02", 300},
                               {"2020-01-02", 150},
                               {"2024-01-02", 240}});
        const PriceBehaviour all = price_behaviour(b, 0);
        QCOMPARE(all.falls.size(), 2);
        NEAR(all.falls.at(0).depth, -0.6, 1e-12);
        // Three years back the only fall is the one still open: its high and low lie before the window.
        const PriceBehaviour p = price_behaviour(b, 3);
        QCOMPARE(p.days, 1);
        QCOMPARE(p.falls.size(), 1);
        QCOMPARE(p.falls.at(0).high, at("2019-01-02"));
        NEAR(p.falls.at(0).depth, -0.5, 1e-12);
        NEAR(p.now_under, -0.2, 1e-12);
        const PriceBehaviour ten = price_behaviour(b, 10);
        QCOMPARE(ten.falls.size(), 1); // the fall of 2010 had its low before the window
        QCOMPARE(ten.from, at("2019-01-02"));
    }

    void the_usual_way_back() {
        // Falls of 12 % regained after 10, 20, 30 and 40 days, and one that is still open.
        QVector<double> closes{100};
        for (const int days : {10, 20, 30, 40}) {
            for (int i = 1; i < days; ++i)
                closes.append(88);
            closes.append(100);
        }
        closes.append(85);
        const PriceBehaviour p = price_behaviour(run(closes, true), 0);
        NEAR(p.least, 0.10, 1e-12);
        QCOMPARE(p.counted, 5);
        QCOMPARE(p.still_open, 1);
        NEAR(p.half_within, 30, 1e-12); // the third of five, the open one counting as the longest
        QCOMPARE(p.longest, 40);
        const std::optional<PriceFact> f = find(price_facts(p), Kind::Recovery);
        QVERIFY(f);
        QCOMPARE(f->n, 5);
        QCOMPARE(f->m, 1);
    }

    void shallow_falls_count_where_there_are_no_deeper_ones() {
        QVector<double> closes{100, 94, 100, 94, 100, 94, 100};
        const PriceBehaviour p = price_behaviour(run(closes, true), 0);
        NEAR(p.least, 0.05, 1e-12);
        QCOMPARE(p.counted, 3);
        NEAR(p.half_within, 2, 1e-12);
        QCOMPARE(p.falls.size(), 3);
        QVERIFY(p.now_under == 0);
    }

    void calm_and_wild() {
        // 500 days of ±1 %, then 40 of ±4 %, and the other way round.
        const auto path = [](double first, double second) {
            QVector<double> closes{100};
            for (int i = 0; i < 540; ++i) {
                const double move = i < 500 ? first : second;
                closes.append(closes.last() * std::exp(i % 2 ? -move : move));
            }
            return closes;
        };
        const PriceBehaviour wild = price_behaviour(run(path(0.01, 0.04)), 0);
        QCOMPARE(wild.cone.size(), 5);
        QCOMPARE(wild.cone.at(1).horizon, 20);
        // Twenty changes of ±4 % around zero: 0.04 × √(20 ÷ 19) × √252.
        NEAR(wild.cone.at(1).current, 0.04 * std::sqrt(20.0 / 19) * std::sqrt(252.0), 1e-9);
        NEAR(wild.days_per_year, 252, 0);
        const std::optional<PriceFact> f = find(price_facts(wild), Kind::Wild);
        QVERIFY(f && f->b > 95);
        const PriceBehaviour calm = price_behaviour(run(path(0.04, 0.01)), 0);
        QVERIFY(find(price_facts(calm), Kind::Calm));
        QVERIFY(!find(price_facts(calm), Kind::Usual));
    }

    void every_day_of_the_year() {
        QVector<double> closes;
        for (int i = 0; i < 400; ++i)
            closes.append(100 + (i % 7));
        NEAR(price_behaviour(run(closes, true), 0).days_per_year, 365, 0);
        NEAR(price_behaviour(run(closes, false), 0).days_per_year, 252, 0);
    }

    void the_worst_day_and_where_volume_was_done() {
        // 250 days around 100, one of −9 %, then a rise to 120 on little volume.
        QVector<double> closes;
        for (int i = 0; i < 250; ++i)
            closes.append(i % 2 ? 101 : 100);
        closes[100] = 92;
        Bars b = run(closes);
        for (int i = 1; i <= 5; ++i)
            push(b, b.time.last() + 86400, 100 + 4 * i, 1);
        const PriceBehaviour p = price_behaviour(b, 0);
        QCOMPARE(p.worst_day, b.time.at(100));
        NEAR(p.tail.worst, 92.0 / 101 - 1, 1e-12);
        QCOMPARE(p.moves.size(), 254);
        NEAR(p.last, 120, 1e-12);
        QVERIFY(p.profile.value_high() < 103);
        QCOMPARE(p.against_value_area(), 1);
        const QVector<PriceFact> facts = price_facts(p);
        QVERIFY(find(facts, Kind::AboveValue));
        QVERIFY(find(facts, Kind::AtHigh)); // 120 is the highest close
        QVERIFY(find(facts, Kind::Tail));
        QVERIFY(p.year_close.size() <= 262 && p.year_from > 0);
    }

    void no_volume_no_profile() {
        QVector<double> closes;
        for (int i = 0; i < 60; ++i)
            closes.append(100 + i % 5);
        Bars b = run(closes);
        b.volume.fill(0);
        const PriceBehaviour p = price_behaviour(b, 0);
        QVERIFY(p.profile.bins.isEmpty());
        QCOMPARE(p.against_value_area(), 0);
        for (const PriceFact& f : price_facts(p))
            QVERIFY(f.kind != Kind::AboveValue && f.kind != Kind::InsideValue && f.kind != Kind::BelowValue);
    }

    void too_little_to_say_anything() {
        QCOMPARE(price_behaviour({}, 0).days, 0);
        QCOMPARE(price_behaviour(run({100}), 0).days, 0);
        QVERIFY(price_facts(price_behaviour(run({100, 101, 99}), 0)).isEmpty());
        // A price that never moves: no fall, no volatility, nothing to say.
        const PriceBehaviour flat = price_behaviour(run(QVector<double>(300, 100.0)), 0);
        QVERIFY(flat.falls.isEmpty());
        QCOMPARE(flat.counted, 0);
        QVERIFY(price_facts(flat).isEmpty());
        // Gaps are skipped.
        QVector<double> closes{100, std::nan(""), 0, 90, 100, 95};
        const PriceBehaviour p = price_behaviour(run(closes, true), 0);
        QCOMPARE(p.days, 4);
        QCOMPARE(p.falls.size(), 2);
        NEAR(p.now_under, -0.05, 1e-12);
    }
};

QTEST_GUILESS_MAIN(TstPriceBehaviour)
#include "tst_price_behaviour.moc"
