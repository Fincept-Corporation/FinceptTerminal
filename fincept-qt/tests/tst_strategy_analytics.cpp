// The F&O Builder's figures: which chain row a leg is, the payoff before and at expiry,
// breakevens and bounds over all prices, probability of profit and position Greeks.

#include "services/options/ChainMath.h"
#include "services/options/OptionPricing.h"
#include "services/options/StrategyAnalytics.h"

#include <QTest>

#include <cmath>

using namespace fincept::services::options;
using fincept::trading::InstrumentType;

namespace {

constexpr double kRate = 0.067;
constexpr int kLot = 75;

QDateTime ist(int y, int m, int d, int hh, int mm) {
    return QDateTime(QDate(y, m, d), QTime(hh, mm), india_time_zone());
}

/// NIFTY, every 100 points around 24000, all legs priced at one volatility at the time given.
OptionChain nifty_chain(const QString& expiry, const QDateTime& at, double sigma = 0.12) {
    OptionChain c;
    c.broker_id = "zerodha";
    c.underlying = "NIFTY";
    c.expiry = expiry;
    c.spot = 24000;
    c.timestamp_ms = at.toMSecsSinceEpoch();
    const double years = *option_years_left(expiry, ExpiryVenue::India, at);
    const QString root = "NIFTY" + parse_option_expiry(expiry).toString("yyMMdd");
    qint64 token = 1;
    for (int k = 23000; k <= 25000; k += 100) {
        OptionChainRow r;
        r.strike = k;
        r.lot_size = kLot;
        r.ce_token = token++;
        r.pe_token = token++;
        r.ce_symbol = root + QString::number(k) + "CE";
        r.pe_symbol = root + QString::number(k) + "PE";
        r.ce_quote.ltp = pricing::bs_call(c.spot, k, years, kRate, sigma);
        r.pe_quote.ltp = pricing::bs_put(c.spot, k, years, kRate, sigma);
        c.rows.append(r);
    }
    chain_math::price(c, years, kRate);
    return c;
}

/// A leg taken from the chain at its price.
StrategyLeg leg(const OptionChain& c, double strike, InstrumentType type, int lots) {
    StrategyLeg l;
    l.type = type;
    l.strike = strike;
    l.expiry = c.expiry;
    l.lots = lots;
    l.lot_size = kLot;
    for (const auto& r : c.rows) {
        if (r.strike != strike)
            continue;
        const bool call = type == InstrumentType::CE;
        l.instrument_token = call ? r.ce_token : r.pe_token;
        l.symbol = call ? r.ce_symbol : r.pe_symbol;
        l.entry_price = call ? r.ce_quote.ltp : r.pe_quote.ltp;
        l.iv_at_entry = call ? r.ce_iv : r.pe_iv;
    }
    return l;
}

/// A leg that stands on its own (no chain behind it).
StrategyLeg plain(double strike, InstrumentType type, int lots, double entry, const QString& expiry = "29-DEC-26") {
    StrategyLeg l;
    l.type = type;
    l.strike = strike;
    l.expiry = expiry;
    l.lots = lots;
    l.lot_size = 1;
    l.entry_price = entry;
    l.iv_at_entry = 0.2;
    return l;
}

Strategy strategy_of(const QVector<StrategyLeg>& legs) {
    Strategy s;
    s.legs = legs;
    return s;
}

analytics::PayoffComputeOptions options_at(const QDateTime& now) {
    analytics::PayoffComputeOptions o;
    o.risk_free_rate = kRate;
    o.now = now;
    return o;
}

const PayoffPoint& at_spot(const QVector<PayoffPoint>& curve, double spot) {
    qsizetype best = 0;
    for (qsizetype i = 0; i < curve.size(); ++i)
        if (std::abs(curve[i].spot - spot) < std::abs(curve[best].spot - spot))
            best = i;
    return curve[best];
}

bool near(double a, double b, double tol) {
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tol;
}

QString text(double a, double b) {
    return QStringLiteral("%1, wanted %2").arg(a, 0, 'g', 12).arg(b, 0, 'g', 12);
}

const QDateTime kNow = ist(2026, 12, 22, 15, 30); // seven days before the expiry of 29 December

} // namespace

class TestStrategyAnalytics : public QObject {
    Q_OBJECT
  private slots:
    // ── Which contract a leg is ──
    void a_symbol_names_its_underlying() {
        QVERIFY(chain_math::symbol_names("NIFTY29DEC2624000CE", "NIFTY"));
        QVERIFY(chain_math::symbol_names("NSE:NIFTY26D2924000CE", "NIFTY"));
        QVERIFY(chain_math::symbol_names("SPY   261218C00600000", "SPY"));
        QVERIFY(chain_math::symbol_names("SPX261218C06000000", "^SPX"));
        QVERIFY(chain_math::symbol_names("NIFTYNXT5029DEC2668000CE", "NIFTYNXT50"));
        QVERIFY(chain_math::symbol_names("M&M29DEC263000CE", "M&M"));
        QVERIFY(!chain_math::symbol_names("NIFTYNXT5029DEC2668000CE", "NIFTY"));
        QVERIFY(!chain_math::symbol_names("BANKNIFTY29DEC2654000CE", "NIFTY"));
        QVERIFY(!chain_math::symbol_names("M&MFIN29DEC26300CE", "M&M"));
        QVERIFY(!chain_math::symbol_names("GLW261218C00050000", "GL"));
        QVERIFY(!chain_math::symbol_names("NIFTY", "NIFTY"));
        QVERIFY(!chain_math::symbol_names("", "NIFTY"));
        QVERIFY(!chain_math::symbol_names("NIFTY29DEC2624000CE", ""));
    }

    void a_leg_is_found_by_its_contract_not_by_its_strike() {
        const OptionChain dec = nifty_chain("29-DEC-26", kNow);
        const OptionChain jan = nifty_chain("26-JAN-27", kNow);
        const StrategyLeg l = leg(dec, 24100, InstrumentType::CE, 1);
        const auto* row = chain_math::leg_row(dec, l);
        QVERIFY(row);
        QCOMPARE(row->strike, 24100.0);
        QVERIFY(!chain_math::leg_row(jan, l)); // the same strike a month later costs more

        StrategyLeg other = l; // saved with another broker: other token, other spelling
        other.symbol = "NSE:NIFTY26D2924100CE";
        other.instrument_token = 101123;
        other.expiry = "2026-12-29";
        QCOMPARE(chain_math::leg_row(dec, other), row);
        QVERIFY(!chain_math::leg_row(jan, other));

        StrategyLeg bank = other;
        bank.symbol = "BANKNIFTY29DEC2624100CE";
        QVERIFY(!chain_math::leg_row(dec, bank));

        StrategyLeg what_if = l; // a strike the chain did not carry: no contract
        what_if.symbol.clear();
        what_if.instrument_token = 0;
        QVERIFY(!chain_math::leg_row(dec, what_if));

        StrategyLeg far = other;
        far.strike = 31000;
        QVERIFY(!chain_math::leg_row(dec, far));

        StrategyLeg future = l;
        future.type = InstrumentType::FUT;
        QVERIFY(!chain_math::leg_row(dec, future));

        OptionChain gap = dec; // the strike is there, its call is not
        for (auto& r : gap.rows) {
            if (r.strike == 24100) {
                r.ce_token = 0;
                r.ce_symbol.clear();
            }
        }
        QVERIFY(!chain_math::leg_row(gap, other));
    }

    // ── The curves ──
    void todays_curve_starts_from_todays_prices() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 1), leg(c, 24000, InstrumentType::PE, 1)});
        const double premium = kLot * (s.legs[0].entry_price + s.legs[1].entry_price);
        auto o = options_at(kNow);
        o.current_spot = c.spot;
        const auto curve = analytics::compute_payoff(s, o);
        const PayoffPoint& mid = at_spot(curve, 24000); // the strike is one of the points
        QCOMPARE(mid.spot, 24000.0);
        QVERIFY2(near(mid.pnl_target, 0, 1e-3), qPrintable(text(mid.pnl_target, 0)));
        QVERIFY2(near(mid.pnl_expiry, -premium, 1e-6), qPrintable(text(mid.pnl_expiry, -premium)));

        // Three days on: between the two, and exactly the model's value.
        o.days_to_target = 3;
        const double years = 4.0 / 365.0;
        const double then = kLot * (pricing::bs_call(24000, 24000, years, kRate, 0.12) +
                                    pricing::bs_put(24000, 24000, years, kRate, 0.12));
        const PayoffPoint later = at_spot(analytics::compute_payoff(s, o), 24000);
        QVERIFY2(near(later.pnl_target, then - premium, 1e-2), qPrintable(text(later.pnl_target, then - premium)));
        QVERIFY(later.pnl_target < 0 && later.pnl_target > later.pnl_expiry);

        // At and past the expiry both are the same.
        for (int days : {7, 400}) {
            o.days_to_target = days;
            for (const PayoffPoint& p : analytics::compute_payoff(s, o))
                QCOMPARE(p.pnl_target, p.pnl_expiry);
        }
    }

    void the_curve_shows_every_strike_and_breakeven() {
        const auto o = [] {
            auto x = options_at(kNow);
            x.current_spot = 100;
            return x;
        }();
        // Breakevens 45 % away from the spot.
        const auto curve = analytics::compute_payoff(
            strategy_of({plain(100, InstrumentType::CE, 1, 25), plain(100, InstrumentType::PE, 1, 20)}), o);
        QVERIFY(curve.first().spot < 55 && curve.last().spot > 145);
        QVERIFY(std::is_sorted(curve.cbegin(), curve.cend(),
                               [](const PayoffPoint& a, const PayoffPoint& b) { return a.spot < b.spot; }));
        // The peak of a narrow butterfly lies between two even steps.
        const auto fly = analytics::compute_payoff(
            strategy_of({plain(99.9, InstrumentType::CE, 1, 1), plain(100.05, InstrumentType::CE, -2, 0.98),
                         plain(100.2, InstrumentType::CE, 1, 0.97)}),
            o);
        double best = -1e9;
        for (const PayoffPoint& p : fly)
            best = std::max(best, p.pnl_expiry);
        QVERIFY2(near(best, 0.15 - 0.01, 1e-9), qPrintable(text(best, 0.14)));
    }

    void a_leg_nobody_can_value() {
        const Strategy unread = strategy_of({plain(100, InstrumentType::CE, 1, 3, "soon")});
        auto o = options_at(kNow);
        o.current_spot = 100;
        const auto curve = analytics::compute_payoff(unread, o);
        QVERIFY(!curve.isEmpty());
        QVERIFY(std::isnan(curve.first().pnl_target)); // no time to an unknown date
        QVERIFY(near(at_spot(curve, 100).pnl_expiry, -3, 1e-9));

        Strategy no_iv = strategy_of({plain(100, InstrumentType::CE, 1, 3)});
        no_iv.legs[0].iv_at_entry = 0;
        QVERIFY(std::isnan(analytics::compute_payoff(no_iv, o).first().pnl_target));
        o.fallback_iv = 0.3;
        QVERIFY(std::isfinite(analytics::compute_payoff(no_iv, o).first().pnl_target));

        Strategy no_lot = strategy_of({plain(100, InstrumentType::CE, 1, 3)});
        no_lot.legs[0].lot_size = 0;
        QVERIFY(analytics::compute_payoff(no_lot, o).isEmpty()); // not "no profit, no loss"
        Strategy blank = strategy_of({plain(0, InstrumentType::CE, 1, 0)});
        QVERIFY(analytics::compute_payoff(blank, o).isEmpty());
        QVERIFY(analytics::compute_payoff({}, o).isEmpty());
        Strategy off = strategy_of({plain(100, InstrumentType::CE, 1, 3)});
        off.legs[0].is_active = false;
        QVERIFY(analytics::compute_payoff(off, o).isEmpty());
    }

    void live_volatility_replaces_the_one_at_entry() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow, 0.20);
        Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 1), leg(c, 24000, InstrumentType::PE, -1)});
        s.legs[0].iv_at_entry = 0.10;
        s.legs[1].iv_at_entry = 0.10;
        s.legs[1].symbol = "BANKNIFTY29DEC2624000PE"; // not in this chain: keeps its own
        const Strategy live = analytics::with_chain_ivs(s, c);
        QVERIFY(near(live.legs[0].iv_at_entry, 0.20, 1e-6));
        QCOMPARE(live.legs[1].iv_at_entry, 0.10);
    }

    // ── Bounds and breakevens ──
    void breakevens_outside_the_chart() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const auto a = analytics::compute_all(
            strategy_of({plain(24000, InstrumentType::CE, 1, 9000), plain(24000, InstrumentType::PE, 1, 8000)}), c,
            options_at(kNow));
        QCOMPARE(a.breakevens.size(), 2);
        QVERIFY(near(a.breakevens[0], 7000, 1e-5) && near(a.breakevens[1], 41000, 1e-5));
        QCOMPARE(a.max_profit, std::numeric_limits<double>::infinity());
        QVERIFY(near(a.max_loss, -17000, 1e-6));
    }

    void two_breakevens_close_together() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        // Wings 50 points away, debit 45: profit only within 5 points of the middle.
        const auto a = analytics::compute_all(
            strategy_of({plain(23950, InstrumentType::CE, 1, 100), plain(24000, InstrumentType::CE, -2, 50),
                         plain(24050, InstrumentType::CE, 1, 45)}),
            c, options_at(kNow));
        QCOMPARE(a.breakevens.size(), 2);
        QVERIFY2(near(a.breakevens[0], 23995, 1e-5), qPrintable(text(a.breakevens[0], 23995)));
        QVERIFY(near(a.breakevens[1], 24005, 1e-5));
        QVERIFY(near(a.max_profit, 5, 1e-6) && near(a.max_loss, -45, 1e-6));
        QVERIFY(a.pop > 0 && a.pop < 0.02);
    }

    void a_short_put_can_lose_its_whole_strike() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const auto put =
            analytics::compute_all(strategy_of({plain(23000, InstrumentType::PE, -1, 50)}), c, options_at(kNow));
        QVERIFY(near(put.max_loss, -22950, 1e-6) && near(put.max_profit, 50, 1e-6));
        const auto call =
            analytics::compute_all(strategy_of({plain(25000, InstrumentType::CE, -1, 50)}), c, options_at(kNow));
        QCOMPARE(call.max_loss, -std::numeric_limits<double>::infinity());
        QCOMPARE(call.breakevens, QVector<double>({call.breakevens.value(0)}));
        QVERIFY(near(call.breakevens.value(0), 25050, 1e-5));
    }

    void a_leg_entered_at_nothing() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const auto a =
            analytics::compute_all(strategy_of({plain(24000, InstrumentType::CE, 1, 0)}), c, options_at(kNow));
        QCOMPARE(a.breakevens.size(), 1); // the strike, not every price below it
        QVERIFY(near(a.breakevens[0], 24000, 1e-5));

        // The same from a sampled curve.
        QVector<PayoffPoint> curve;
        for (int i = 0; i <= 4; ++i)
            curve.append({90.0 + 5 * i, 0, std::max(0.0, 5.0 * i - 10)}); // zero up to 100
        QCOMPARE(analytics::compute_breakevens(curve), QVector<double>({100.0}));
        curve = {{90, 0, -5}, {95, 0, 0}, {100, 0, 0}, {105, 0, 0}, {110, 0, 5}};
        QCOMPARE(analytics::compute_breakevens(curve), QVector<double>({95.0, 105.0}));
        curve = {{90, 0, -5}, {100, 0, 5}};
        QCOMPARE(analytics::compute_breakevens(curve), QVector<double>({95.0}));
        QVERIFY(analytics::compute_breakevens({}).isEmpty());
        QCOMPARE(analytics::compute_breakevens({{90, 0, -5}, {100, 0, 0}}), QVector<double>({100.0}));
    }

    void a_calendar_keeps_the_later_legs_time_value() {
        const OptionChain dec = nifty_chain("29-DEC-26", kNow);
        const OptionChain jan = nifty_chain("26-JAN-27", kNow);
        const Strategy s =
            strategy_of({leg(dec, 24000, InstrumentType::CE, -1), leg(jan, 24000, InstrumentType::CE, 1)});
        const auto a = analytics::compute_all(s, dec, options_at(kNow));
        // At the strike on 29 December the near call is worthless, the later one has four weeks left.
        const double later = pricing::bs_call(24000, 24000, 28.0 / 365.0, kRate, 0.12);
        const double peak = kLot * (later - s.legs[1].entry_price + s.legs[0].entry_price);
        QVERIFY2(near(a.max_profit, peak, 0.01 * peak), qPrintable(text(a.max_profit, peak)));
        QVERIFY(std::isfinite(a.max_loss) && a.max_loss < 0);
        QCOMPARE(a.breakevens.size(), 2);
        QVERIFY(a.breakevens[0] < 24000 && a.breakevens[1] > 24000);
        QVERIFY(a.pop > 0.2 && a.pop < 0.9);
    }

    void a_future_moves_one_to_one() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        StrategyLeg future;
        future.type = InstrumentType::FUT;
        future.symbol = "NIFTY29DEC26FUT";
        future.lots = 1;
        future.lot_size = kLot;
        future.entry_price = 24050;
        const StrategyLeg put = leg(c, 23800, InstrumentType::PE, 1);
        const auto a = analytics::compute_all(strategy_of({future, put}), c, options_at(kNow));
        QCOMPARE(a.max_profit, std::numeric_limits<double>::infinity());
        const double loss = -kLot * (24050 - 23800 + put.entry_price);
        QVERIFY2(near(a.max_loss, loss, 1e-6), qPrintable(text(a.max_loss, loss)));
        QVERIFY(near(a.premium_paid, kLot * put.entry_price, 1e-9)); // a future costs no premium
        QVERIFY(a.combined.valid);
        const double delta = chain_math::leg_row(c, put)->pe_greeks.delta;
        QVERIFY(near(a.combined.delta, kLot * (1 + delta), 1e-9));
    }

    // ── Probability of profit ──
    void probability_runs_to_the_expiry() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 1), leg(c, 24000, InstrumentType::PE, 1)});
        const auto a = analytics::compute_all(s, c, options_at(kNow));
        const double premium = s.legs[0].entry_price + s.legs[1].entry_price;
        const double t = 7.0 / 365.0;
        const double sd = 0.12 * std::sqrt(t);
        const double mu = std::log(24000.0) + (kRate - 0.5 * 0.12 * 0.12) * t;
        const auto below = [&](double S) { return pricing::normal_cdf((std::log(S) - mu) / sd); };
        const double want = below(24000 - premium) + 1 - below(24000 + premium);
        QVERIFY2(near(a.pop, want, 1e-5), qPrintable(text(a.pop, want)));
        // Selling it: the other outcomes.
        Strategy sold = s;
        for (auto& l : sold.legs)
            l.lots = -1;
        QVERIFY(near(analytics::compute_all(sold, c, options_at(kNow)).pop, 1 - want, 1e-5));
    }

    void no_probability_without_the_right_chain() {
        const OptionChain dec = nifty_chain("29-DEC-26", kNow);
        const Strategy s = strategy_of({leg(dec, 24000, InstrumentType::CE, 1)});
        QVERIFY(std::isfinite(analytics::compute_all(s, dec, options_at(kNow)).pop));
        const auto other_expiry = analytics::compute_all(s, nifty_chain("26-JAN-27", kNow), options_at(kNow));
        QVERIFY(std::isnan(other_expiry.pop) && !other_expiry.combined.valid);
        QVERIFY(std::isfinite(other_expiry.max_loss)); // the payoff at expiry needs no chain
        OptionChain bank = dec;
        bank.underlying = "BANKNIFTY";
        for (auto& r : bank.rows)
            r.ce_symbol.prepend("BANK");
        QVERIFY(std::isnan(analytics::compute_all(s, bank, options_at(kNow)).pop));
        OptionChain no_iv = dec;
        for (auto& r : no_iv.rows) {
            r.ce_iv = r.pe_iv = 0;
            r.ce_greeks = r.pe_greeks = {};
        }
        QVERIFY(std::isnan(analytics::compute_all(s, no_iv, options_at(kNow)).pop)); // not at an assumed 20 %
    }

    void after_the_expiry_it_is_decided() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const Strategy s = strategy_of({leg(c, 23500, InstrumentType::CE, 1)});
        const auto o = options_at(ist(2026, 12, 29, 16, 0));
        QCOMPARE(analytics::compute_all(s, c, o).pop, s.legs[0].entry_price < 500 ? 1.0 : 0.0);
        const Strategy lost = strategy_of({leg(c, 24500, InstrumentType::CE, 1)});
        QCOMPARE(analytics::compute_all(lost, c, o).pop, 0.0);
    }

    void the_time_is_the_chains_when_none_is_given() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 1)});
        analytics::PayoffComputeOptions o;
        o.risk_free_rate = kRate;
        QCOMPARE(analytics::compute_all(s, c, o).pop, analytics::compute_all(s, c, options_at(kNow)).pop);
    }

    // ── Position Greeks and premium ──
    void greeks_are_for_the_whole_position() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 2), leg(c, 23800, InstrumentType::PE, -1)});
        const auto& call = chain_math::leg_row(c, s.legs[0])->ce_greeks;
        const auto& put = chain_math::leg_row(c, s.legs[1])->pe_greeks;
        OptionGreeks g = analytics::combined_greeks(s, c);
        QVERIFY(g.valid);
        QVERIFY(near(g.delta, kLot * (2 * call.delta - put.delta), 1e-9));
        QVERIFY(near(g.vega, kLot * (2 * call.vega - put.vega), 1e-6));

        StrategyLeg strange = s.legs[1]; // not in this chain
        strange.expiry = "26-JAN-27";
        strange.symbol = "NIFTY27012623800PE";
        s.legs.append(strange);
        QVERIFY(!analytics::combined_greeks(s, c).valid); // the other two are not this position
        s.legs[2].is_active = false;
        QVERIFY(analytics::combined_greeks(s, c).valid);
        QVERIFY(!analytics::combined_greeks({}, c).valid);
    }

    void nothing_is_claimed_without_a_lot_size() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        Strategy s = strategy_of({leg(c, 24000, InstrumentType::CE, 1)});
        s.legs[0].lot_size = 0;
        const auto a = analytics::compute_all(s, c, options_at(kNow));
        QVERIFY(std::isnan(a.max_loss) && std::isnan(a.max_profit) && std::isnan(a.premium_paid) && std::isnan(a.pop));
        QVERIFY(!a.combined.valid && a.breakevens.isEmpty());
    }

    void premium_paid_and_received() {
        const OptionChain c = nifty_chain("29-DEC-26", kNow);
        const Strategy spread =
            strategy_of({leg(c, 24000, InstrumentType::CE, -1), leg(c, 24100, InstrumentType::CE, 1)});
        const double credit = kLot * (spread.legs[0].entry_price - spread.legs[1].entry_price);
        const auto a = analytics::compute_all(spread, c, options_at(kNow));
        QVERIFY(credit > 0 && near(a.premium_paid, -credit, 1e-9));
        QVERIFY(near(a.max_profit, credit, 1e-6) && near(a.max_loss, credit - kLot * 100, 1e-6));
    }
};

QTEST_APPLESS_MAIN(TestStrategyAnalytics)
#include "tst_strategy_analytics.moc"
