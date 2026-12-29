// Time to expiry, implied volatility and Greeks of a whole option chain, live ticks on top
// of a snapshot, the open-interest baseline of the previous session, and the IV percentile.

#include "services/options/ChainMath.h"
#include "services/options/IvPercentile.h"
#include "services/options/OptionExpiry.h"
#include "services/options/OptionPricing.h"

#include <QTest>

using namespace fincept::services::options;
using fincept::trading::BrokerQuote;

namespace {

QDateTime ist(int y, int m, int d, int hh, int mm, int ss = 0) {
    return QDateTime(QDate(y, m, d), QTime(hh, mm, ss), india_time_zone());
}

BrokerQuote quote(double ltp, qint64 oi = 0, double bid = 0, double ask = 0) {
    BrokerQuote q;
    q.ltp = ltp;
    q.oi = oi;
    q.bid = bid;
    q.ask = ask;
    return q;
}

/// A chain priced at one volatility: every leg must give that volatility back.
OptionChain flat_vol_chain(double spot, double sigma, double years, double rate) {
    OptionChain c;
    c.spot = spot;
    qint64 token = 1;
    for (double k = spot * 0.96; k <= spot * 1.04 + 1; k += spot * 0.01) {
        OptionChainRow r;
        r.strike = k;
        r.ce_token = token++;
        r.pe_token = token++;
        r.ce_quote = quote(pricing::bs_call(spot, k, years, rate, sigma), 100);
        r.pe_quote = quote(pricing::bs_put(spot, k, years, rate, sigma), 200);
        c.rows.append(r);
    }
    return c;
}

bool weekday(QDate d) {
    return d.dayOfWeek() <= 5;
}

} // namespace

class TestOptionChainMath : public QObject {
    Q_OBJECT
  private slots:
    void prices_the_exchange_takes() {
        using chain_math::on_tick;
        QVERIFY(on_tick(12.55, 0.05) && on_tick(0.05, 0.05) && on_tick(1234.95, 0.05) && on_tick(98765.4, 0.05));
        QVERIFY(!on_tick(12.53, 0.05) && !on_tick(0.01, 0.05) && !on_tick(12.555, 0.05));
        QVERIFY(on_tick(0.0025, 0.0025) && !on_tick(0.0030, 0.0025));
        QVERIFY(on_tick(12.53, 0.0) && on_tick(12.53, -1.0)); // no tick known
    }

    // ── Expiry text ──
    void expiry_text_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QDate>("date");
        QTest::newRow("two-digit year") << "26-MAY-26" << QDate(2026, 5, 26);
        QTest::newRow("mixed case") << "26-May-26" << QDate(2026, 5, 26);
        QTest::newRow("four-digit year") << "26-MAY-2026" << QDate(2026, 5, 26);
        QTest::newRow("iso") << "2026-05-26" << QDate(2026, 5, 26);
        QTest::newRow("compact") << "26MAY26" << QDate(2026, 5, 26);
        QTest::newRow("spaces around") << "  05-JAN-27 " << QDate(2027, 1, 5);
        QTest::newRow("leap day") << "29-FEB-28" << QDate(2028, 2, 29);
        QTest::newRow("no leap day") << "29-FEB-26" << QDate();
        QTest::newRow("no such day") << "31-APR-26" << QDate();
        QTest::newRow("empty") << "" << QDate();
        QTest::newRow("words") << "next week" << QDate();
        QTest::newRow("a symbol") << "NIFTY26" << QDate();
        QTest::newRow("month missing") << "26-XXX-26" << QDate();
    }
    void expiry_text() {
        QFETCH(QString, text);
        QFETCH(QDate, date);
        QCOMPARE(parse_option_expiry(text), date);
    }

    void the_same_expiry_in_two_spellings() {
        QVERIFY(same_expiry("26-MAY-26", "2026-05-26"));
        QVERIFY(!same_expiry("26-MAY-26", "26-JUN-26"));
        QVERIFY(!same_expiry("26-MAY-26", ""));
        QVERIFY(!same_expiry("one", "two"));
        QVERIFY(same_expiry("one", "one"));
    }

    // ── Time left ──
    void time_runs_to_the_end_of_trading() {
        const auto left = [](const QString& e, const QDateTime& now) {
            return *option_years_left(e, ExpiryVenue::India, now) * 365.0; // days
        };
        QCOMPARE(left("29-DEC-26", ist(2026, 12, 22, 15, 30)), 7.0);
        QCOMPARE(left("29-DEC-26", ist(2026, 12, 29, 9, 30)), 0.25); // expiry day: six hours
        QCOMPARE(left("29-DEC-26", ist(2026, 12, 29, 15, 30)), 0.0); // over
        QCOMPARE(left("29-DEC-26", ist(2027, 1, 5, 10, 0)), 0.0);    // long over, never negative
        QVERIFY(left("29-DEC-26", ist(2026, 12, 29, 15, 29)) > 0.0); // positive until then
        // The same instant written in another time zone.
        QCOMPARE(left("29-DEC-26", ist(2026, 12, 29, 9, 30).toUTC()), 0.25);
        QCOMPARE(left("29-DEC-26", ist(2026, 12, 29, 9, 30).toTimeZone(QTimeZone(-8 * 3600))), 0.25);
    }

    void us_options_end_at_four_in_new_york() {
        // January: 21:00 UTC; July (daylight saving): 20:00 UTC.
        QCOMPARE(option_expiry_moment(QDate(2027, 1, 15), ExpiryVenue::US),
                 QDateTime(QDate(2027, 1, 15), QTime(21, 0), QTimeZone::UTC));
        QCOMPARE(option_expiry_moment(QDate(2027, 7, 16), ExpiryVenue::US),
                 QDateTime(QDate(2027, 7, 16), QTime(20, 0), QTimeZone::UTC));
    }

    void no_date_is_not_a_time() {
        QVERIFY(!option_years_left("soon", ExpiryVenue::India, ist(2026, 12, 1, 10, 0)));
        QVERIFY(!option_years_left("", ExpiryVenue::India, ist(2026, 12, 1, 10, 0)));
        QVERIFY(!option_years_left("29-DEC-26", ExpiryVenue::India, QDateTime()));
        QVERIFY(!option_expiry_moment(QDate(), ExpiryVenue::US).isValid());
    }

    // ── A chain gives back the volatility it was priced with ──
    void implied_volatility_data() {
        QTest::addColumn<QString>("expiry");
        QTest::addColumn<double>("days");
        QTest::newRow("30 days") << "21-JAN-27" << 30.0;
        QTest::newRow("7 days") << "29-DEC-26" << 7.0;
        QTest::newRow("1 day") << "23-DEC-26" << 1.0;
        QTest::newRow("expiry day, morning") << "22-DEC-26" << 0.25;
    }
    void implied_volatility() {
        QFETCH(QString, expiry);
        QFETCH(double, days);
        const QDateTime now = days < 1 ? ist(2026, 12, 22, 9, 30) : ist(2026, 12, 22, 15, 30);
        const double years = *option_years_left(expiry, ExpiryVenue::India, now);
        QCOMPARE(years * 365.0, days);
        OptionChain c = flat_vol_chain(24000, 0.12, days / 365.0, 0.067);
        chain_math::price(c, years, 0.067);
        QCOMPARE(c.atm_strike, 24000.0);
        QVERIFY2(std::abs(chain_math::atm_iv(c) - 0.12) < 1e-6, qPrintable(QString::number(chain_math::atm_iv(c))));
        for (const auto& r : c.rows) {
            // Deep in the money the price is all intrinsic value: it says nothing about volatility.
            if (r.ce_greeks.valid && r.ce_greeks.delta < 0.98)
                QVERIFY2(std::abs(r.ce_iv - 0.12) < 1e-4, qPrintable(QString::number(r.strike)));
        }
    }

    void greeks_are_from_the_same_inputs() {
        OptionChain c = flat_vol_chain(24000, 0.12, 7.0 / 365.0, 0.067);
        chain_math::price(c, 7.0 / 365.0, 0.067);
        const auto& atm = c.rows.at(4);
        QVERIFY(atm.is_atm);
        QVERIFY(atm.ce_greeks.valid && atm.pe_greeks.valid);
        QVERIFY(std::abs(atm.ce_greeks.delta - atm.pe_greeks.delta - 1.0) < 1e-6); // put-call parity, no dividend
        QVERIFY(std::abs(atm.ce_greeks.gamma - atm.pe_greeks.gamma) < 1e-9);
        QVERIFY(atm.ce_greeks.theta < 0);
    }

    void nothing_is_kept_from_an_earlier_moment() {
        OptionChain c = flat_vol_chain(24000, 0.12, 7.0 / 365.0, 0.067);
        chain_math::price(c, 7.0 / 365.0, 0.067);
        QVERIFY(chain_math::atm_iv(c) > 0);
        // Expired.
        chain_math::price(c, 0.0, 0.067);
        QCOMPARE(chain_math::atm_iv(c), 0.0);
        for (const auto& r : c.rows)
            QVERIFY(!r.ce_greeks.valid && !r.pe_greeks.valid);
        // No spot: no ATM either.
        chain_math::price(c, 7.0 / 365.0, 0.067);
        c.spot = 0;
        chain_math::price(c, 7.0 / 365.0, 0.067);
        QCOMPARE(c.atm_strike, 0.0);
        QCOMPARE(chain_math::atm_iv(c), 0.0);
        QVERIFY(std::none_of(c.rows.cbegin(), c.rows.cend(), [](const auto& r) { return r.is_atm; }));
    }

    void prices_that_imply_no_volatility() {
        const auto iv = [](double price) {
            return chain_math::value_leg(24000, 23000, 7.0 / 365.0, 0.067, 0, true, price).iv;
        };
        QCOMPARE(iv(0.0), 0.0);     // no price
        QCOMPARE(iv(-5.0), 0.0);    // nonsense
        QCOMPARE(iv(500.0), 0.0);   // below intrinsic: a stale last trade
        QCOMPARE(iv(24001.0), 0.0); // above the underlying
        QCOMPARE(iv(23999.0), 0.0); // thousands of percent
        QVERIFY(iv(1100.0) > 0.0);
        QCOMPARE(chain_math::value_leg(24000, 0, 0.1, 0.067, 0, true, 100).iv, 0.0);
    }

    void a_leg_is_valued_at_the_middle_of_its_market() {
        QCOMPARE(chain_math::leg_price(quote(12, 0, 10, 11)), 10.5);
        QCOMPARE(chain_math::leg_price(quote(12, 0, 0, 11)), 12.0); // one-sided: the last trade
        QCOMPARE(chain_math::leg_price(quote(0)), 0.0);
    }

    // ── Chain figures ──
    void ratio_and_max_pain() {
        OptionChain c;
        for (double k : {100.0, 110.0, 120.0}) {
            OptionChainRow r;
            r.strike = k;
            c.rows.append(r);
        }
        c.rows[0].pe_quote.oi = 10;
        c.rows[1].ce_quote.oi = 40;
        c.rows[1].pe_quote.oi = 30;
        c.rows[2].ce_quote.oi = 40;
        double ce = 0;
        double pe = 0;
        QCOMPARE(chain_math::put_call_ratio(c.rows, ce, pe), 0.5);
        QCOMPARE(ce, 80.0);
        QCOMPARE(pe, 40.0);
        QCOMPARE(chain_math::max_pain(c.rows), 110.0);
        QCOMPARE(chain_math::max_pain({}), 0.0);
        for (auto& r : c.rows)
            r.ce_quote.oi = r.pe_quote.oi = 0;
        QCOMPARE(chain_math::max_pain(c.rows), 0.0); // no open interest: no answer, not the lowest strike
        QCOMPARE(chain_math::put_call_ratio(c.rows, ce, pe), 0.0);
        QCOMPARE(chain_math::quoted_legs(c), 0);
        c.rows[0].ce_quote.bid = 1;
        QCOMPARE(chain_math::quoted_legs(c), 1);
    }

    // ── Live ticks ──
    void a_light_tick_keeps_what_it_leaves_out() {
        BrokerQuote held = quote(100, 5000, 99, 101);
        held.change = 20; // previous close 80
        held.change_pct = 25;
        held.volume = 700;
        held.timestamp = 1000;
        BrokerQuote tick;
        tick.ltp = 100.5;
        const BrokerQuote q = chain_math::merge_tick(held, tick);
        QCOMPARE(q.ltp, 100.5);
        QCOMPARE(q.bid, 99.0);
        QCOMPARE(q.ask, 101.0);
        QCOMPARE(q.oi, qint64(5000));
        QCOMPARE(q.volume, 700.0);
        QCOMPARE(q.change, 20.5);
        QCOMPARE(q.change_pct, 100.0 * 20.5 / 80.0);
        QCOMPARE(q.timestamp, int64_t(1000));
    }

    void a_trade_outside_the_held_market_drops_it() {
        BrokerQuote tick;
        tick.ltp = 120;
        const BrokerQuote q = chain_math::merge_tick(quote(100, 0, 99, 101), tick);
        QCOMPARE(chain_math::leg_price(q), 120.0); // not still 100
    }

    void a_full_tick_replaces_the_market() {
        BrokerQuote tick = quote(120, 6000, 119, 0);
        tick.change = -3;
        tick.change_pct = -2.4;
        const BrokerQuote q = chain_math::merge_tick(quote(100, 5000, 99, 101), tick);
        QCOMPARE(q.bid, 119.0);
        QCOMPARE(q.ask, 0.0); // no seller now
        QCOMPARE(q.oi, qint64(6000));
        QCOMPARE(q.change, -3.0);
    }

    // ── Open-interest change ──
    void oi_change_against_the_previous_close() {
        OptionChain c;
        OptionChainRow r;
        r.ce_token = 1;
        r.pe_token = 2;
        r.ce_quote = quote(10, 700);
        r.pe_quote = quote(10, 1200);
        c.rows.append(r);
        const auto bases = chain_math::oi_bases(c, {{1, 1000}});
        QCOMPARE(bases.size(), 1);
        chain_math::apply_oi_bases(c, bases);
        QCOMPARE(c.rows[0].ce_quote.oi_change_pct, -30.0); // a fall is a fall
        QCOMPARE(c.rows[0].pe_quote.oi_change_pct, 0.0);   // no baseline: not known
        // A quote without open interest is "not known", not "-100 %".
        c.rows[0].ce_quote.oi = 0;
        chain_math::apply_oi_bases(c, bases);
        QCOMPARE(c.rows[0].ce_quote.oi_change_pct, 0.0);
    }

    void the_brokers_own_oi_change_stays_and_moves_with_ticks() {
        OptionChain c;
        OptionChainRow r;
        r.ce_token = 1;
        r.ce_quote = quote(10, 1500);
        r.ce_quote.oi_change_pct = 50; // previous close 1000
        c.rows.append(r);
        const auto bases = chain_math::oi_bases(c, {{1, 9999}});
        QCOMPARE(bases.value(1), 1000.0);
        c.rows[0].ce_quote.oi = 900;
        chain_math::apply_oi_bases(c, bases);
        QCOMPARE(c.rows[0].ce_quote.oi_change_pct, -10.0);
    }

    void the_baseline_is_the_last_close() {
        // Tuesday 22 Dec 2026, mid-session: Monday from 15:25 to Tuesday 09:15.
        const auto span = previous_close_span(ist(2026, 12, 22, 11, 0), weekday);
        QVERIFY(span);
        QCOMPARE(span->from, ist(2026, 12, 21, 15, 25).toSecsSinceEpoch());
        QCOMPARE(span->to, ist(2026, 12, 22, 9, 15).toSecsSinceEpoch() - 1);
        // Before the open the quotes are still Monday's: compared with Friday's close.
        const auto early = previous_close_span(ist(2026, 12, 22, 9, 0), weekday);
        QCOMPARE(early->from, ist(2026, 12, 18, 15, 25).toSecsSinceEpoch());
        QCOMPARE(early->to, ist(2026, 12, 21, 9, 15).toSecsSinceEpoch() - 1);
        // Sunday: Friday's quotes against Thursday's close.
        const auto sunday = previous_close_span(ist(2026, 12, 20, 12, 0), weekday);
        QCOMPARE(sunday->from, ist(2026, 12, 17, 15, 25).toSecsSinceEpoch());
        // A holiday on Monday.
        const auto after_holiday = previous_close_span(ist(2026, 12, 22, 11, 0),
                                                       [](QDate d) { return weekday(d) && d != QDate(2026, 12, 21); });
        QCOMPARE(after_holiday->from, ist(2026, 12, 18, 15, 25).toSecsSinceEpoch());
        // No calendar at all.
        QVERIFY(!previous_close_span(ist(2026, 12, 22, 11, 0), [](QDate) { return false; }));
    }

    void intraday_begins_at_the_opening() {
        const auto start = [](const QDateTime& now, ExpiryVenue venue = ExpiryVenue::India) {
            return option_session_start(now, venue, weekday);
        };
        // While it runs and after its close: the same session, never the end of the one before.
        QCOMPARE(start(ist(2026, 12, 22, 10, 0)), ist(2026, 12, 22, 9, 15));
        QCOMPARE(start(ist(2026, 12, 22, 23, 0)), ist(2026, 12, 22, 9, 15));
        // Before the open and on a weekend: the last one.
        QCOMPARE(start(ist(2026, 12, 22, 9, 14)), ist(2026, 12, 21, 9, 15));
        QCOMPARE(start(ist(2026, 12, 20, 12, 0)), ist(2026, 12, 18, 9, 15));
        // New York's session of 22 Dec opens at 14:30 UTC, when it is already evening in India.
        const QDateTime us(QDate(2026, 12, 22), QTime(15, 0), QTimeZone::UTC);
        QCOMPARE(start(us, ExpiryVenue::US), QDateTime(QDate(2026, 12, 22), QTime(14, 30), QTimeZone::UTC));
        QCOMPARE(start(us.addSecs(-3600), ExpiryVenue::US),
                 QDateTime(QDate(2026, 12, 21), QTime(14, 30), QTimeZone::UTC));
        QVERIFY(!option_session_start(us, ExpiryVenue::US, [](QDate) { return false; }).isValid());
    }

    // ── IV percentile ──
    void only_comparable_expiries_are_ranked() {
        QVERIFY(comparable_expiries(7, 5));
        QVERIFY(!comparable_expiries(7, 25));
        QVERIFY(comparable_expiries(25, 30));
        QVERIFY(comparable_expiries(0.2, 1.5));
        QVERIFY(!comparable_expiries(0.2, 4));

        const QDate today(2026, 12, 22);
        QVector<IvDay> h;
        for (int i = 1; i <= 40; ++i) {
            h.append({today.addDays(-i), 7.0, 0.10 + 0.001 * i}); // weekly
            h.append({today.addDays(-i), 28.0, 0.30});            // monthly, same days
        }
        h.append({today, 7.0, 0.99});           // today does not rank against itself
        h.append({today.addDays(-50), 7.0, 0}); // no value
        const auto weekly = comparable_ivs(h, 6.5, today);
        QCOMPARE(weekly.size(), 40);
        QVERIFY(std::all_of(weekly.cbegin(), weekly.cend(), [](double v) { return v < 0.2; }));
        QCOMPARE(comparable_ivs(h, 27, today).size(), 40);
        QCOMPARE(comparable_ivs(h, 120, today).size(), 0);
        QCOMPARE(iv_percentile(weekly, 0.1205), 50.0);
        QCOMPARE(iv_percentile(weekly, 0.05), 0.0);
        QCOMPARE(iv_percentile(weekly, 0.50), 100.0);
        QCOMPARE(iv_percentile({}, 0.50), 0.0);
    }

    void one_value_per_day_the_closest_expiry() {
        const QDate today(2026, 12, 22);
        const QVector<IvDay> h{
            {today.addDays(-1), 9.0, 0.15}, {today.addDays(-1), 7.0, 0.12}, {today.addDays(-1), 6.0, 0.11}};
        QCOMPARE(comparable_ivs(h, 7.2, today), QVector<double>({0.12}));
    }
};

QTEST_APPLESS_MAIN(TestOptionChainMath)
#include "tst_option_chain_math.moc"
