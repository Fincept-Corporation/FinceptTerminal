// Unit tests for src/algo_engine/BookCheck.h: whether the broker still holds what a live
// deployment believes it holds, and whether its exit may go out. A wrong "yes" opens the
// opposite position with real money; a wrong "no" keeps a stop-loss from working.

#include "algo_engine/BookCheck.h"

#include <QTest>

using namespace fincept::algo::book;

namespace {

constexpr int kIntraday = 0;
constexpr int kDelivery = 1;
constexpr int kMargin = 2;

Rules bc_india() {
    Rules r;
    r.per_product = true;
    r.demat_apart = true;
    r.demat_products = {kDelivery};
    return r;
}

Line bc_pos(const QString& symbol, double net, int product = -1, const QString& exchange = {}) {
    return Line{symbol, exchange, product, net, false};
}

Line bc_demat(const QString& symbol, double qty) {
    return Line{symbol, QStringLiteral("BSE"), kDelivery, qty, true};
}

Claim bc_claim(const QString& symbol, double net, int product = kIntraday, const QString& id = QStringLiteral("d1")) {
    return Claim{id, symbol, QStringLiteral("NSE"), product, net};
}

// By name; an exchange counts only when both sides state one.
bool bc_same(const Line& line, const Claim& claim) {
    return line.symbol == claim.symbol &&
           (line.demat || line.exchange.isEmpty() || claim.exchange.isEmpty() || line.exchange == claim.exchange);
}

} // namespace

class TstAlgoBookCheck : public QObject {
    Q_OBJECT

  private slots:
    // ── What the book leaves for one deployment ─────────────────────────────

    void the_plain_cases() {
        const Rules us;
        QCOMPARE(held_for(bc_claim("AAPL", 100), {}, {bc_pos("AAPL", 100)}, us, bc_same), 100.0);
        QCOMPARE(held_for(bc_claim("AAPL", 100), {}, {bc_pos("AAPL", 60)}, us, bc_same), 60.0);
        QCOMPARE(held_for(bc_claim("AAPL", 100), {}, {}, us, bc_same), 0.0);
        QCOMPARE(held_for(bc_claim("AAPL", 100), {}, {bc_pos("MSFT", 100)}, us, bc_same), 0.0);
        QCOMPARE(held_for(bc_claim("AAPL", -100), {}, {bc_pos("AAPL", -100)}, us, bc_same), 100.0);
        // The opposite position is nothing this deployment could close.
        QCOMPARE(held_for(bc_claim("AAPL", 100), {}, {bc_pos("AAPL", -100)}, us, bc_same), 0.0);
        QCOMPARE(held_for(bc_claim("AAPL", -100), {}, {bc_pos("AAPL", 100)}, us, bc_same), 0.0);
        // Several lines of one contract add up (hedged accounts, one line per lot).
        QCOMPARE(held_for(bc_claim("EURUSD", 0.3), {}, {bc_pos("EURUSD", 0.2), bc_pos("EURUSD", 0.1)}, us, bc_same),
                 0.2 + 0.1);
    }

    void shares_held_for_other_reasons_are_no_fault() {
        const Rules us;
        // 100 of ours in a holding of 500.
        const auto v = check({bc_claim("AAPL", 100)}, {}, {bc_pos("AAPL", 500)}, us, bc_same);
        QVERIFY(v.readable && v.covered);
    }

    void two_deployments_share_one_line() {
        const Rules us;
        const Claim a = bc_claim("AAPL", 100, kIntraday, "a");
        const Claim b = bc_claim("AAPL", 50, kIntraday, "b");
        // 150 at the broker: both are covered.
        QVERIFY(check({a}, {b}, {bc_pos("AAPL", 150)}, us, bc_same).covered);
        QVERIFY(check({b}, {a}, {bc_pos("AAPL", 150)}, us, bc_same).covered);
        // Someone sold 100: nobody can say whose they were, so neither may sell.
        const auto va = check({a}, {b}, {bc_pos("AAPL", 50)}, us, bc_same);
        const auto vb = check({b}, {a}, {bc_pos("AAPL", 50)}, us, bc_same);
        QVERIFY(!va.covered);
        QVERIFY(!vb.covered);
        QCOMPARE(va.held, 0.0);
        QCOMPARE(va.claimed, 100.0);
        QCOMPARE(va.symbol, QStringLiteral("AAPL"));
    }

    void opposite_deployments_net_at_the_broker() {
        const Rules us;
        const Claim lng = bc_claim("AAPL", 100, kIntraday, "a");
        const Claim sht = bc_claim("AAPL", -100, kIntraday, "b");
        // The broker shows nothing, and that is right.
        QVERIFY(check({lng}, {sht}, {}, us, bc_same).covered);
        QVERIFY(check({sht}, {lng}, {}, us, bc_same).covered);
        // The long one has closed: the broker is short 100, which is the other's.
        QVERIFY(check({sht}, {}, {bc_pos("AAPL", -100)}, us, bc_same).covered);
    }

    void indian_products_are_separate_positions() {
        const Rules in = bc_india();
        const QVector<Line> book{bc_pos("SBIN", 100, kDelivery), bc_pos("SBIN", 40, kIntraday)};
        // An intraday exit may not count the delivery shares.
        const auto v = check({bc_claim("SBIN", 100, kIntraday)}, {}, book, in, bc_same);
        QVERIFY(!v.covered);
        QCOMPARE(v.held, 40.0);
        QVERIFY(check({bc_claim("SBIN", 100, kDelivery)}, {}, book, in, bc_same).covered);
        // A line without a product is counted; another product's deployment is not.
        QVERIFY(check({bc_claim("SBIN", 100, kMargin)}, {}, {bc_pos("SBIN", 100)}, in, bc_same).covered);
        QVERIFY(check({bc_claim("SBIN", 40, kIntraday)}, {bc_claim("SBIN", 100, kDelivery, "x")}, book, in, bc_same)
                    .covered);
        // Elsewhere there is one position per symbol, whatever it was ordered as.
        const Rules us;
        QVERIFY(check({bc_claim("SBIN", 140, kIntraday)}, {}, book, us, bc_same).covered);
    }

    void delivery_shares_move_to_the_holdings() {
        const Rules in = bc_india();
        // Bought yesterday: only the holdings have them.
        QVERIFY(check({bc_claim("SBIN", 100, kDelivery)}, {}, {bc_demat("SBIN", 100)}, in, bc_same).covered);
        // 60 from before and 40 bought today.
        QVERIFY(check({bc_claim("SBIN", 100, kDelivery)}, {}, {bc_demat("SBIN", 60), bc_pos("SBIN", 40, kDelivery)}, in,
                      bc_same)
                    .covered);
        // Sold by hand today: the positions show -70, the holdings are updated tomorrow.
        const auto v = check({bc_claim("SBIN", 100, kDelivery)}, {},
                             {bc_demat("SBIN", 100), bc_pos("SBIN", -70, kDelivery)}, in, bc_same);
        QVERIFY(!v.covered);
        QCOMPARE(v.held, 30.0);
        // Holdings are not an intraday position.
        QVERIFY(!check({bc_claim("SBIN", 100, kIntraday)}, {}, {bc_demat("SBIN", 100)}, in, bc_same).covered);
        // A broker whose holdings are its positions: never counted twice.
        const Rules us;
        const auto twice = check({bc_claim("SBIN", 100, kDelivery)}, {},
                                 {bc_pos("SBIN", 50, kDelivery), bc_demat("SBIN", 50)}, us, bc_same);
        QVERIFY(!twice.covered);
        QCOMPARE(twice.held, 50.0);
    }

    void every_leg_must_be_there() {
        const Rules in = bc_india();
        const QVector<Claim> spread{bc_claim("CE1", -50, kMargin), bc_claim("CE2", 50, kMargin)};
        QVERIFY(check(spread, {}, {bc_pos("CE1", -50, kMargin), bc_pos("CE2", 50, kMargin)}, in, bc_same).covered);
        const auto v = check(spread, {}, {bc_pos("CE1", -50, kMargin)}, in, bc_same);
        QVERIFY(!v.covered);
        QCOMPARE(v.symbol, QStringLiteral("CE2"));
        QCOMPARE(v.held, 0.0);
        // Two legs on one contract are one position.
        const QVector<Claim> twin{bc_claim("CE1", 50, kMargin), bc_claim("CE1", 25, kMargin)};
        QVERIFY(check(twin, {}, {bc_pos("CE1", 75, kMargin)}, in, bc_same).covered);
        QVERIFY(!check(twin, {}, {bc_pos("CE1", 50, kMargin)}, in, bc_same).covered);
        const QVector<Claim> flat{bc_claim("CE1", 50, kMargin), bc_claim("CE1", -50, kMargin)};
        QVERIFY(check(flat, {}, {}, in, bc_same).covered);
    }

    void fractions_do_not_differ_by_rounding() {
        const Rules us;
        QVERIFY(check({bc_claim("AAPL", 0.1 + 0.2)}, {}, {bc_pos("AAPL", 0.3)}, us, bc_same).covered);
        QVERIFY(!check({bc_claim("AAPL", 0.31)}, {}, {bc_pos("AAPL", 0.3)}, us, bc_same).covered);
        QVERIFY(check({}, {}, {}, us, bc_same).covered); // flat: nothing to compare
    }

    // ── One reading is not a fact ───────────────────────────────────────────

    void a_new_position_is_given_time_to_show_up() {
        Verdict missing;
        missing.readable = true;
        missing.covered = false;
        Watch w;
        const int64_t t0 = 1000000;
        w.opened(t0);
        missing.read_ms = t0 + 10000;
        QCOMPARE(judge(w, missing, t0 + 10500), Finding::Unsure);
        // Its stop-loss works meanwhile: the broker's order book confirmed the entry.
        QVERIFY(exit_allowed(w, missing, t0 + 10500));
        missing.read_ms = t0 + kBookFirstSightMs + 1000;
        const int64_t late = t0 + kBookFirstSightMs + 1500;
        QVERIFY(!exit_allowed(w, missing, late));
        QCOMPARE(judge(w, missing, late), Finding::Unsure);
        QCOMPARE(judge(w, missing, late + 1000), Finding::Unsure); // too soon to call it twice
        QCOMPARE(judge(w, missing, late + kBookConfirmMs), Finding::Differs);
    }

    void a_position_that_was_there_and_is_gone() {
        Verdict ok;
        ok.readable = true;
        Verdict gone = ok;
        gone.covered = false;
        Watch w;
        const int64_t t0 = 5000000;
        w.opened(t0);
        ok.read_ms = t0 + 5000;
        QCOMPARE(judge(w, ok, t0 + 5100), Finding::Agrees);
        QVERIFY(w.seen);
        // Closed elsewhere a minute later: the very next exit is held back.
        gone.read_ms = t0 + 60000;
        QVERIFY(!exit_allowed(w, gone, t0 + 60100));
        QCOMPARE(judge(w, gone, t0 + 60100), Finding::Unsure);
        gone.read_ms = t0 + 66000;
        QCOMPARE(judge(w, gone, t0 + 66100), Finding::Differs);
        // It is back (a list that hiccuped, or the user bought it back): all is well again.
        QCOMPARE(judge(w, ok, t0 + 70000), Finding::Agrees);
        QCOMPARE(judge(w, gone, t0 + 80000), Finding::Unsure); // counting starts anew
    }

    void a_list_read_before_the_fill_says_nothing() {
        Verdict before;
        before.readable = true;
        before.covered = false;
        Watch w;
        w.seen = true;
        w.last_fill_ms = 100000;
        before.read_ms = 99000;
        QCOMPARE(judge(w, before, 101000), Finding::Unsure);
        QCOMPARE(w.first_short_ms, int64_t(0));
        before.read_ms = 100000 + kBookSettleMs - 1;
        QCOMPARE(judge(w, before, 105000), Finding::Unsure);
        QCOMPARE(w.first_short_ms, int64_t(0));
        before.read_ms = 100000 + kBookSettleMs;
        QCOMPARE(judge(w, before, 105000), Finding::Unsure);
        QCOMPARE(w.first_short_ms, int64_t(105000));
    }

    void a_part_exit_keeps_what_was_seen() {
        Watch w;
        w.opened(1000);
        w.seen = true;
        w.first_short_ms = 500;
        w.reduced(2000);
        QVERIFY(w.seen);
        QCOMPARE(w.last_fill_ms, int64_t(2000));
        QCOMPARE(w.first_short_ms, int64_t(0));
        Verdict gone;
        gone.readable = true;
        gone.covered = false;
        gone.read_ms = 10000;
        QVERIFY(!exit_allowed(w, gone, 10000)); // no grace: the list knew this position
    }

    void another_deployments_order_on_its_way_decides_nothing() {
        const Rules us;
        // Two deployments hold 10 each. The other one's exit has just sold its 10, but it has not
        // heard of it yet: the 10 that are left are not missing here.
        Claim other = bc_claim("AAPL", 10, kIntraday, "d2");
        const auto still = check({bc_claim("AAPL", 10)}, {other}, {bc_pos("AAPL", 10)}, us, bc_same);
        QVERIFY(!still.covered && !still.in_motion);
        other.moving = true;
        auto v = check({bc_claim("AAPL", 10)}, {other}, {bc_pos("AAPL", 10)}, us, bc_same);
        QVERIFY(!v.covered && v.in_motion);
        Watch w;
        w.last_fill_ms = 1000;
        w.seen = true;
        for (int64_t now = 100000; now < 200000; now += 10000) {
            v.read_ms = now;
            QCOMPARE(judge(w, v, now), Finding::Unsure);
            QVERIFY(!exit_allowed(w, v, now)); // nor may more be sold meanwhile
        }
        // Settled and short all the same: now it counts, with two readings of its own.
        v.in_motion = false;
        v.read_ms = 200000;
        QCOMPARE(judge(w, v, 200000), Finding::Unsure);
        v.read_ms = 206000;
        QCOMPARE(judge(w, v, 206000), Finding::Differs);

        // An opposite entry on its way: it nets against the line before it is anybody's position.
        Claim entry = bc_claim("AAPL", 0, kIntraday, "d3");
        entry.moving = true;
        QVERIFY(check({bc_claim("AAPL", 10)}, {entry}, {}, us, bc_same).in_motion);
        // One on another contract has nothing to do with it.
        entry.symbol = "MSFT";
        QVERIFY(!check({bc_claim("AAPL", 10)}, {entry}, {}, us, bc_same).in_motion);
    }

    void an_unreadable_book_allows_no_exit() {
        Verdict none;
        none.error = QStringLiteral("timeout");
        Watch w;
        w.opened(1000);
        QVERIFY(!exit_allowed(w, none, 2000));
        w.seen = true;
        QVERIFY(!exit_allowed(w, none, 2000));
        QCOMPARE(judge(w, none, 2000), Finding::Unsure);
        QCOMPARE(w.first_short_ms, int64_t(0));
        // Restored without any memory of the fill: no grace either.
        Verdict gone;
        gone.readable = true;
        gone.covered = false;
        QVERIFY(!exit_allowed(Watch{}, gone, 2000));
    }
};

QTEST_APPLESS_MAIN(TstAlgoBookCheck)
#include "tst_algo_book_check.moc"
