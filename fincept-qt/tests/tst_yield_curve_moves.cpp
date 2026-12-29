// YieldCurveMoves: spreads in basis points, sides of zero, and the name of a move.

#include "services/analytics/YieldCurveMoves.h"

#include <QJsonObject>
#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;
using Move = CurveMove::Kind;
using Kind = CurveFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

QJsonObject day(const QDate& d, double m3, double y2, double y5, double y10, double y30 = 4.5) {
    return {{"date", d.toString(Qt::ISODate)},
            {"month_3", m3},
            {"year_2", y2},
            {"year_5", y5},
            {"year_10", y10},
            {"year_30", y30}};
}

CurveHistory two_days(double s0, double l0, double s1, double l1) {
    return curve_history({day(QDate(2026, 11, 1), 4, s0, 4, l0), day(QDate(2026, 12, 1), 4, s1, 4, l1)});
}

const CurveFact* find(const QVector<CurveFact>& facts, Kind kind) {
    for (const CurveFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstYieldCurveMoves : public QObject {
    Q_OBJECT
  private slots:
    void reads_rows_in_any_order() {
        QJsonObject gap = day(QDate(2026, 1, 5), 4.3, 4.1, 4.0, 4.2);
        gap.insert("year_2", QJsonValue::Null); // not published
        gap.insert("note", 7);                  // no tenor
        const CurveHistory h =
            curve_history({day(QDate(2026, 1, 6), 4.3, 4.1, 4.0, 4.25), gap, QJsonObject{{"date", "x"}}});
        QCOMPARE(h.days.size(), 2);
        QCOMPARE(h.days.first().date, QDate(2026, 1, 5));
        QCOMPARE(h.years, (QVector<double>{0.25, 2, 5, 10, 30}));
        QVERIFY(std::isnan(yield_at(h, 0, 2)));
        NEAR(yield_at(h, 1, 10), 4.25, 0);
        QVERIFY(std::isnan(yield_at(h, 1, 7)));
        QCOMPARE(day_on_or_before(h, QDate(2026, 1, 4)), -1);
        QCOMPARE(day_on_or_before(h, QDate(2026, 1, 9)), 1);
        const auto spread = curve_spread(h, 10, 2);
        QCOMPARE(spread.size(), 1); // the day without a 2-year yield has no spread
        NEAR(spread.first().y(), 15, 1e-9);
        QCOMPARE(spread.first().x(), 1767657600000.0); // 6 January 2026, UTC
        QVERIFY(!curve_history({}).usable());
        QVERIFY(curve_facts(curve_history({})).isEmpty());
    }

    void knows_since_when_it_is_inverted() {
        QJsonArray rows;
        const double tens[] = {4.3, 4.2, 4.0, 3.9, 4.05, 3.95, 3.9};
        for (int i = 0; i < 7; ++i)
            rows.append(day(QDate(2026, 3, 2).addDays(i), 4.2, 4.0, 4.0, tens[i]));
        const SpreadReading r = read_spread(curve_spread(curve_history(rows), 10, 2));
        QCOMPARE(r.days, 7);
        NEAR(r.now, -10, 1e-9);
        NEAR(r.high, 30, 1e-9);
        QCOMPARE(r.high_day, QDate(2026, 3, 2));
        NEAR(r.low, -10, 1e-9);
        QCOMPARE(r.low_day, QDate(2026, 3, 5)); // the first of two equal lows
        QVERIFY(r.inverted);
        QCOMPARE(r.inverted_days, 3); // 0 bp is not inverted
        QCOMPARE(r.since, QDate(2026, 3, 7));
        NEAR(r.rank, 100.0 * 1 / 7, 1e-9); // two equal lows, counted half each
        const SpreadReading always = read_spread({{0, 10}, {86400000, 20}});
        QVERIFY(!always.since.isValid());
        QVERIFY(std::isnan(read_spread({}).now));
    }

    void names_a_move() {
        const auto kind = [](double s0, double l0, double s1, double l1) {
            const CurveHistory h = two_days(s0, l0, s1, l1);
            return curve_move(h, 0, 1).kind;
        };
        QCOMPARE(kind(4.0, 4.2, 4.03, 4.18), Move::Little);
        QCOMPARE(kind(4.0, 4.2, 4.30, 4.52), Move::Up);
        QCOMPARE(kind(4.0, 4.2, 3.70, 3.88), Move::Down);
        QCOMPARE(kind(4.0, 4.2, 3.60, 4.10), Move::ShortFellMore);
        QCOMPARE(kind(4.0, 4.2, 4.10, 4.60), Move::LongRoseMore);
        QCOMPARE(kind(4.0, 4.2, 4.40, 4.30), Move::ShortRoseMore);
        QCOMPARE(kind(4.0, 4.2, 3.95, 3.80), Move::LongFellMore);
        const CurveMove m = curve_move(two_days(4.0, 4.2, 3.6, 4.1), 0, 1);
        NEAR(m.short_end, -40, 1e-9);
        NEAR(m.long_end, -10, 1e-9);
        QCOMPARE(m.change.size(), 5);
        QCOMPARE(curve_move(two_days(4, 4, 4, 4), -1, 1).kind, Move::Unknown);
    }

    void says_what_matters() {
        QJsonArray rows;
        for (int i = 0; i < 100; ++i) // the 10-year climbs from 3.80 to 4.79 while the 2-year stays
            rows.append(day(QDate(2026, 1, 1).addDays(i), 5.0, 4.0, 4.1, 3.8 + 0.01 * i, 4.6));
        const auto facts = curve_facts(curve_history(rows));
        const CurveFact* upright = find(facts, Kind::Upright);
        QVERIFY(upright);
        NEAR(upright->a, 79, 1e-9);
        QCOMPARE(upright->n, 20);
        QCOMPARE(upright->day, QDate(2026, 1, 21));
        const CurveFact* bills = find(facts, Kind::BillsPay);
        QVERIFY(bills);
        NEAR(bills->a, -21, 1e-9);
        const CurveFact* month = find(facts, Kind::MonthMove);
        QVERIFY(month);
        QCOMPARE(month->move, Move::LongRoseMore);
        NEAR(month->b, 30, 1e-9);
        QVERIFY(find(facts, Kind::HighYield));
        const CurveFact* best = find(facts, Kind::BestTenor);
        QVERIFY(best);
        QCOMPARE(best->n, 0);
        NEAR(best->a, 5.0, 0);
        for (int i = 1; i < facts.size(); ++i)
            QVERIFY(facts.at(i - 1).weight >= facts.at(i).weight);
    }
};

QTEST_APPLESS_MAIN(TstYieldCurveMoves)
#include "tst_yield_curve_moves.moc"
