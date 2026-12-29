// tst_alt_allocation_math — the ALLOCATION & LIQUIDITY arithmetic
// (src/screens/alt_investments/AltAllocationMath.h). A worked book, by hand:
//   listed equity 600 (daily), listed bonds 200 (daily), hedge fund 100 (quarterly, alternative),
//   PE fund NAV 100 (locked, alternative, unfunded 80).
//   total 1000; alternatives 200 (20%); ladder 800 / 800 / 900 / 900 / 1000;
//   liquid within 90 days 900 -> unfunded cover 900 / 80 = 11.25x.
// Stress: listed -20% -> equity 480, bonds 160; calls 50% of 80 = 40 paid pro rata from the 640
// listed -> 600 listed; PE NAV 140; total 600 + 100 + 140 = 840; alternatives 240 = 28.571%;
// liquid within 90 days 600 + 100 = 700; unfunded 40 -> cover 17.5x.
// Also the fund ledger rules the view reads its private funds by (AltFundPosition::add_flow), with the same
// numbers as test_private_markets.py::test_fee_uses_commitment_but_is_no_asset.

#include "screens/alt_investments/AltAllocationMath.h"
#include "services/alt_investments/AltHoldingStore.h"

#include <QtTest>

#include <cmath>

using namespace fincept::screens::alt_alloc;

namespace {
QVector<Position> book() {
    return {
        {QStringLiteral("Equities"), QStringLiteral("equity"), 600, Daily, 0, false},
        {QStringLiteral("Bonds"), QStringLiteral("bond"), 200, Daily, 0, false},
        {QStringLiteral("Hedge fund"), QStringLiteral("hedge_fund"), 100, Quarterly, 0, true},
        {QStringLiteral("PE fund"), QStringLiteral("private_equity"), 100, Locked, 80, true},
    };
}
bool near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}
} // namespace

class TstAltAllocationMath : public QObject {
    Q_OBJECT
  private slots:
    void totals_and_weights() {
        const auto b = book();
        QVERIFY(near(total_value(b), 1000));
        QVERIFY(near(alternative_value(b), 200));
        QVERIFY(near(total_unfunded(b), 80));
        const auto cls = by_class(b);
        QVERIFY(near(cls.value(QStringLiteral("equity")), 600));
        QVERIFY(near(cls.value(QStringLiteral("private_equity")), 100));
    }

    void ladder_and_cover() {
        const auto b = book();
        const QVector<double> l = ladder(b);
        QCOMPARE(l.size(), kTierCount);
        QVERIFY(near(l[Daily], 800));
        QVERIFY(near(l[Monthly], 800));
        QVERIFY(near(l[Quarterly], 900));
        QVERIFY(near(l[Annual], 900));
        QVERIFY(near(l[Locked], 1000));
        QVERIFY(near(liquid_within(b, 92), 900));
        QVERIFY(near(unfunded_cover(b), 11.25));
    }

    void denominator_effect_stress() {
        const StressResult r = stress(book(), -20.0, 50.0);
        QVERIFY(near(r.total, 840));
        QVERIFY(near(r.alternatives, 240));
        QVERIFY(std::fabs(r.alt_weight_pct - 28.571428571) < 1e-6);
        QVERIFY(near(r.liquid_90d, 700));
        QVERIFY(near(r.unfunded, 40));
        QVERIFY(near(r.cover, 17.5));
        QVERIFY(near(r.calls_due, 40));
        QVERIFY(near(r.calls_unpaid, 0));
    }

    // Listed 10, a fund worth 5 that calls 15: only 10 can be paid. The book stays 15 and 5 stay owed.
    void a_call_beyond_the_cash_creates_no_money() {
        const QVector<Position> b = {
            {QStringLiteral("Equities"), QStringLiteral("equity"), 10, Daily, 0, false},
            {QStringLiteral("PE fund"), QStringLiteral("private_equity"), 5, Locked, 15, true}};
        const StressResult r = stress(b, 0.0, 100.0);
        QVERIFY(near(r.total, 15));
        QVERIFY(near(r.alternatives, 15));
        QVERIFY(near(r.liquid_90d, 0));
        QVERIFY(near(r.calls_due, 15));
        QVERIFY(near(r.calls_unpaid, 5));
        QVERIFY(near(r.unfunded, 5));
        // Nothing sellable at all: nothing is paid, the whole call stays owed.
        const StressResult none = stress({b.at(1)}, -40.0, 100.0);
        QVERIFY(near(none.total, 5));
        QVERIFY(near(none.calls_unpaid, 15));
        QVERIFY(near(none.unfunded, 15));
    }

    // Listed 40 falls to 20; the call of 30 takes all of it and 10 of the gold that can be sold within a day.
    // The monthly fund is too slow for a call and stays.
    void daily_alternatives_pay_after_listed_assets() {
        const QVector<Position> b = {
            {QStringLiteral("Equities"), QStringLiteral("equity"), 40, Daily, 0, false},
            {QStringLiteral("Gold"), QStringLiteral("commodity"), 25, Daily, 0, true},
            {QStringLiteral("Credit fund"), QStringLiteral("private_credit"), 50, Monthly, 0, true},
            {QStringLiteral("PE fund"), QStringLiteral("private_equity"), 100, Locked, 60, true}};
        const StressResult r = stress(b, -50.0, 50.0);
        QVERIFY(near(r.calls_due, 30));
        QVERIFY(near(r.calls_unpaid, 0));
        QVERIFY(near(r.total, 20 + 25 + 50 + 100));
        QVERIFY(near(r.alternatives, 15 + 50 + 130));
        QVERIFY(near(r.liquid_90d, 15 + 50));
        QVERIFY(near(r.unfunded, 30));
    }

    // Whatever is called, the total after the calls is the total after the market move.
    void a_call_only_moves_money() {
        const QVector<Position> b = {
            {QStringLiteral("Equities"), QStringLiteral("equity"), 70, Daily, 0, false},
            {QStringLiteral("Gold"), QStringLiteral("commodity"), 20, Daily, 0, true},
            {QStringLiteral("Fund A"), QStringLiteral("private_equity"), 30, Locked, 90, true},
            {QStringLiteral("Fund B"), QStringLiteral("infrastructure"), 10, Locked, 45, true}};
        for (const double shock : {0.0, -20.0, -40.0, -100.0}) {
            for (const double calls : {0.0, 25.0, 50.0, 100.0}) {
                const StressResult r = stress(b, shock, calls);
                QVERIFY(near(r.total, 70 * (1 + shock / 100) + 60));
                QVERIFY(near(r.calls_due, 135 * calls / 100));
                QVERIFY(near(r.unfunded, 135 - (r.calls_due - r.calls_unpaid)));
                QVERIFY(r.calls_unpaid >= -1e-9);
            }
        }
    }

    void fund_ledger_rules() {
        fincept::services::alt::AltFundPosition f;
        f.commitment = 100;
        f.add_flow(QStringLiteral("2024-01-10"), QStringLiteral("call"), 40);
        f.add_flow(QStringLiteral("2024-01-10"), QStringLiteral("fee"), 2);
        QVERIFY(near(f.nav, 0)); // no statement yet
        f.add_flow(QStringLiteral("2024-06-30"), QStringLiteral("call"), 10);
        f.add_flow(QStringLiteral("2024-06-30"), QStringLiteral("nav"), 55); // contains that day's call
        f.add_flow(QStringLiteral("2024-09-01"), QStringLiteral("call"), 20);
        f.add_flow(QStringLiteral("2024-09-01"), QStringLiteral("fee"), 1);
        f.add_flow(QStringLiteral("2024-12-01"), QStringLiteral("distribution"), 5);
        QVERIFY(near(f.called, 70));
        QVERIFY(near(f.fees, 3));
        QVERIFY(near(f.distributed, 5));
        QVERIFY(near(f.nav, 70));        // 55 + 20 - 5: the fee of 1 bought nothing
        QVERIFY(near(f.unfunded(), 27)); // 100 - 70 - 3
        QCOMPARE(f.nav_date, QStringLiteral("2024-06-30"));
        // A distribution above the last statement leaves nothing, not a negative value; a later call adds again.
        f.add_flow(QStringLiteral("2025-01-01"), QStringLiteral("distribution"), 90);
        QVERIFY(near(f.nav, 0));
        f.add_flow(QStringLiteral("2025-02-01"), QStringLiteral("call"), 40);
        QVERIFY(near(f.nav, 40));
        QVERIFY(near(f.unfunded(), 0)); // called beyond the commitment
    }

    void no_unfunded_has_no_cover() {
        QVector<Position> b = book();
        b[3].unfunded = 0;
        QVERIFY(std::isnan(unfunded_cover(b)));
    }

    void tiers_from_keys() {
        QCOMPARE(tier_from_key(QStringLiteral("daily")), int(Daily));
        QCOMPARE(tier_from_key(QStringLiteral("quarterly")), int(Quarterly));
        QCOMPARE(tier_from_key(QStringLiteral("anything else")), int(Locked));
        QVERIFY(tier_days(Locked) > tier_days(Annual));
    }
};

QTEST_GUILESS_MAIN(TstAltAllocationMath)
#include "tst_alt_allocation_math.moc"
