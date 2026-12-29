// FairValueRanges: each estimate on the price axis of the quote, and none that its inputs do not
// carry. Expected figures are worked out by hand (Python for the quantiles).

#include "services/equity/FairValueRanges.h"

#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <optional>
#include <random>

using namespace fincept::services::equity;
using Kind = FairValueRow::Kind;
using Fact = FairValueFact::Kind;
using Reason = FairValueGap::Reason;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

FairValueInputs company(double price) {
    FairValueInputs in;
    in.info.symbol = QStringLiteral("ME");
    in.info.current_price = price;
    return in;
}

PeerData peer(const char* symbol, double pe, double ev_to_ebitda = 0) {
    PeerData p;
    p.symbol = QString::fromLatin1(symbol);
    p.pe_ratio = pe;
    p.ev_to_ebitda = ev_to_ebitda;
    return p;
}

/// Multiples 8.0, 8.1 … 18.0, the last week at 12.0.
QVector<multiples::Multiples> past() {
    QVector<multiples::Multiples> out;
    for (int i = 0; i <= 100; ++i) {
        multiples::Multiples m;
        m.pe = m.ev_ebitda = 8 + 0.1 * i;
        if (i != 40)
            out.append(m);
    }
    multiples::Multiples now;
    now.pe = now.ev_ebitda = 12;
    out.append(now);
    return out;
}

const FairValueRow* row(const FairValueRanges& r, Kind kind) {
    for (const FairValueRow& x : r.rows) {
        if (x.kind == kind)
            return &x;
    }
    return nullptr;
}

std::optional<FairValueGap> left_out(const FairValueRanges& r, Kind kind) {
    for (const FairValueGap& g : r.left_out) {
        if (g.kind == kind)
            return g;
    }
    return std::nullopt;
}

/// The reason; -1 = it is not left out.
Reason why(const FairValueRanges& r, Kind kind) {
    const std::optional<FairValueGap> g = left_out(r, kind);
    return g ? g->reason : static_cast<Reason>(-1);
}

/// A copy: the list is often a temporary.
std::optional<FairValueFact> fact(const QVector<FairValueFact>& facts, Fact kind) {
    for (const FairValueFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return std::nullopt;
}

} // namespace

class TstFairValueRanges : public QObject {
    Q_OBJECT
  private slots:
    void peers_multiples_scale_the_price() {
        FairValueInputs in = company(200);
        in.info.pe_ratio = 25;
        // The group's own entry of the company is of an earlier price: it is neither a peer nor used.
        in.peers = {peer("A", 40), peer("me", 23), peer("B", 10), peer("C", 30), peer("D", 20), peer("E", 0)};
        const FairValueRanges r = fair_value_ranges(in);
        QCOMPARE(r.rows.size(), 1);
        const FairValueRow* p = row(r, Kind::PeerEarnings);
        QVERIFY(p);
        QCOMPARE(p->n, 4); // without itself and the one that makes a loss
        NEAR(p->multiple, 25, 1e-12);
        NEAR(p->own, 25, 1e-12);
        NEAR(p->low, 80, 1e-9);
        NEAR(p->box_low, 140, 1e-9);
        NEAR(p->mid, 200, 1e-9);
        NEAR(p->box_high, 260, 1e-9);
        NEAR(p->high, 320, 1e-9);
        NEAR(p->gap, 0, 1e-12);
    }

    void debt_stays_when_the_enterprise_value_moves() {
        // 1500 of enterprise value at 10 × EBITDA is an EBITDA of 150 and a net debt of 500.
        FairValueInputs in = company(200);
        in.info.market_cap = 1000;
        in.info.enterprise_value = 1500;
        in.info.ev_to_ebitda = 10;
        in.peers = {peer("A", 0, 8), peer("B", 0, 12), peer("C", 0, 14)};
        const FairValueRanges r = fair_value_ranges(in);
        const FairValueRow* p = row(r, Kind::PeerEbitda);
        QVERIFY(p);
        NEAR(p->low, 140, 1e-9);         // 8 × 150 − 500 = 700 of 1000
        NEAR(p->mid, 260, 1e-9);         // 12 × 150 − 500 = 1300
        NEAR(p->high, 320, 1e-9);        // 14 × 150 − 500 = 1600
        QVERIFY(std::isnan(p->box_low)); // three peers have no middle half
        // The estimate stands still while the price moves: 220 is a market value of 1100.
        in.info.current_price = 220;
        in.info.market_cap = 1100;
        in.info.enterprise_value = 1600;
        in.info.ev_to_ebitda = 1600.0 / 150;
        NEAR(fair_value_ranges(in).rows.at(0).mid, 260, 1e-9);
        // At three times EBITDA the debt takes all of it: no price, no row.
        in.peers = {peer("A", 0, 3), peer("B", 0, 3.1), peer("C", 0, 3.2)};
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }

    void too_few_peers_are_no_group() {
        FairValueInputs in = company(200);
        in.info.pe_ratio = 25;
        in.peers = {peer("A", 40), peer("B", 10), peer("C", -5), peer("D", 0)};
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
        in.peers.append(peer("E", 20));
        QCOMPARE(fair_value_ranges(in).rows.size(), 1);
        in.info.pe_ratio = 0; // the company itself makes a loss
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }

    void its_own_past_counts_from_the_last_close() {
        FairValueInputs in = company(200);
        in.info.market_cap = 1000;
        in.info.enterprise_value = 1500;
        in.history = past();
        in.last_close = 190;
        const FairValueRanges r = fair_value_ranges(in);
        const FairValueRow* p = row(r, Kind::OwnEarnings);
        QVERIFY(p);
        QCOMPARE(p->n, 101);
        NEAR(p->low, 190 * 8.0 / 12, 1e-9);
        NEAR(p->box_low, 190 * 10.5 / 12, 1e-9);
        NEAR(p->mid, 190 * 13.0 / 12, 1e-9);
        NEAR(p->box_high, 190 * 15.5 / 12, 1e-9);
        NEAR(p->high, 190 * 18.0 / 12, 1e-9);
        NEAR(p->gap, 190 * 13.0 / 12 / 200 - 1, 1e-12);
        // At 190 the market value is 950 and the enterprise value 1450: 13 ÷ 12 of that less 500 of debt.
        const FairValueRow* e = row(r, Kind::OwnEbitda);
        QVERIFY(e);
        NEAR(e->mid, 214.1666666667, 1e-8);
        QVERIFY(!row(r, Kind::OwnBook)); // no book value on file
        in.last_close = 400;             // of before a two for one split
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }

    void a_loss_today_has_no_multiple_to_go_back_to() {
        FairValueInputs in = company(200);
        in.history = past();
        in.history.append(multiples::Multiples());
        in.last_close = 190;
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
        in.history = past().mid(60); // 41 weeks
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }

    void the_model_is_carried_over_in_pence() {
        // A share quoted at 72.5 pence that is 0.85 in the currency of the accounts.
        FairValueInputs in = company(72.5);
        in.price_in_accounts = 0.85;
        in.model_low = 0.68;
        in.model_base = 1.02;
        in.model_high = 1.70;
        const FairValueRanges r = fair_value_ranges(in);
        const FairValueRow* m = row(r, Kind::Model);
        QVERIFY(m);
        NEAR(m->low, 58, 1e-9);
        NEAR(m->mid, 87, 1e-9);
        NEAR(m->high, 145, 1e-9);
        NEAR(m->gap, 0.2, 1e-12);
        const std::optional<FairValueFact> swing = fact(fair_value_facts(r), Fact::Swing);
        QVERIFY(swing);
        NEAR(swing->a, -1.0 / 3, 1e-12);
        NEAR(swing->b, 2.0 / 3, 1e-12);
        in.price_in_accounts = std::nan(""); // no exchange rate yet
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }

    void a_model_without_a_value() {
        FairValueInputs in = company(100);
        in.price_in_accounts = 100;
        in.model_low = -40;
        in.model_base = -10;
        in.model_high = 20;
        FairValueRanges r = fair_value_ranges(in);
        QVERIFY(r.rows.isEmpty());
        QCOMPARE(why(r, Kind::Model), Reason::NoValue);
        in.model_base = 30; // a cautious case below zero ends at zero
        in.model_high = 90;
        r = fair_value_ranges(in);
        QVERIFY(!left_out(r, Kind::Model));
        NEAR(r.rows.at(0).low, 0, 0);
        QCOMPARE(r.rows.at(0).n, 3);
        in.model_low = std::nan("");
        r = fair_value_ranges(in);
        QVERIFY(std::isnan(r.rows.at(0).low)); // the base case alone
        QCOMPARE(r.rows.at(0).n, 1);
        in.model_base = std::nan("");
        QCOMPARE(why(fair_value_ranges(in), Kind::Model), Reason::NotOnFile);
    }

    void a_source_that_is_missing_says_so() {
        // Nothing but a price: ten sources, ten reasons, in the order of the rows.
        const FairValueRanges r = fair_value_ranges(company(100));
        QVERIFY(r.rows.isEmpty());
        QCOMPARE(r.left_out.size(), 10);
        for (int i = 0; i < r.left_out.size(); ++i)
            QCOMPARE(static_cast<int>(r.left_out.at(i).kind), i);
        QCOMPARE(why(r, Kind::PeerForward), Reason::NotOnFile);
        QCOMPARE(why(r, Kind::OwnBook), Reason::NoPast);
        QCOMPARE(why(r, Kind::Targets), Reason::NotOnFile);
        QCOMPARE(why(r, Kind::YearRange), Reason::NotOnFile);
        QVERIFY(fair_value_ranges(company(0)).left_out.isEmpty()); // no price: nothing to compare with
    }

    void a_loss_and_a_negative_book_value() {
        FairValueInputs in = company(100);
        in.history = past();
        in.history.append(multiples::Multiples()); // none of the three today
        in.last_close = 100;
        in.peers = {peer("A", 9, 7), peer("B", 11, 8), peer("C", 12, 9)};
        // The profile has no P/E for a loss, but a margin below zero.
        in.info.profit_margins = -0.12;
        in.info.forward_pe = -8;
        in.info.ebitda_margins = -0.03;
        in.info.price_to_book = -28; // more debt than assets
        FairValueRanges r = fair_value_ranges(in);
        QVERIFY(r.rows.isEmpty());
        QCOMPARE(why(r, Kind::PeerEarnings), Reason::Loss);
        QCOMPARE(why(r, Kind::OwnEarnings), Reason::Loss);
        QCOMPARE(why(r, Kind::PeerForward), Reason::LossExpected);
        QCOMPARE(why(r, Kind::PeerEbitda), Reason::NoEbitda);
        QCOMPARE(why(r, Kind::OwnEbitda), Reason::NoEbitda);
        QCOMPARE(why(r, Kind::PeerBook), Reason::NoBook);
        QCOMPARE(why(r, Kind::OwnBook), Reason::NoBook);
        // Without a sign of a loss the figure is only missing.
        in.info = company(100).info;
        r = fair_value_ranges(in);
        QCOMPARE(why(r, Kind::PeerEarnings), Reason::NotOnFile);
        QCOMPARE(why(r, Kind::OwnEarnings), Reason::NotOnFile);
    }

    void peers_and_weeks_that_are_too_few() {
        FairValueInputs in = company(200);
        in.info.pe_ratio = 25;
        in.info.price_to_book = 4;
        QCOMPARE(why(fair_value_ranges(in), Kind::PeerEarnings), Reason::NoPeers);
        in.peers = {peer("ME", 25)}; // itself is no peer
        QCOMPARE(why(fair_value_ranges(in), Kind::PeerEarnings), Reason::NoPeers);
        in.peers = {peer("A", 40), peer("B", 10), peer("C", -5)};
        FairValueRanges r = fair_value_ranges(in);
        QCOMPARE(why(r, Kind::PeerEarnings), Reason::FewPeers);
        QCOMPARE(left_out(r, Kind::PeerEarnings)->n, 2);
        QCOMPARE(why(r, Kind::PeerBook), Reason::FewPeers); // no peer has one
        QCOMPARE(left_out(r, Kind::PeerBook)->n, 0);
        in.history = past().mid(60);
        in.last_close = 200;
        r = fair_value_ranges(in);
        QCOMPARE(why(r, Kind::OwnEarnings), Reason::ShortPast);
        QCOMPARE(left_out(r, Kind::OwnEarnings)->n, 41);
        in.last_close = 400; // of before a two for one split
        QCOMPARE(why(fair_value_ranges(in), Kind::OwnEarnings), Reason::OldClose);
    }

    void debt_and_the_exchange_rate() {
        FairValueInputs in = company(200);
        in.info.market_cap = 1000;
        in.info.enterprise_value = 1500;
        in.info.ev_to_ebitda = 10;
        in.peers = {peer("A", 0, 3), peer("B", 0, 3.1), peer("C", 0, 3.2)};
        QCOMPARE(why(fair_value_ranges(in), Kind::PeerEbitda), Reason::AllDebt);
        in.info.enterprise_value = 0;
        QCOMPARE(why(fair_value_ranges(in), Kind::PeerEbitda), Reason::NotOnFile);
        in.model_base = 1.02;
        QCOMPARE(why(fair_value_ranges(in), Kind::Model), Reason::NoRate);
    }

    void every_source_is_a_row_or_has_a_reason() {
        std::mt19937 rng(7);
        std::uniform_real_distribution<double> u(0, 1);
        const auto maybe = [&](double value) { return u(rng) < 0.6 ? value : u(rng) < 0.5 ? 0.0 : -value; };
        for (int i = 0; i < 2000; ++i) {
            FairValueInputs in = company(100);
            in.info.pe_ratio = maybe(20);
            in.info.forward_pe = maybe(18);
            in.info.ev_to_ebitda = maybe(11);
            in.info.price_to_book = maybe(3);
            in.info.market_cap = maybe(1000);
            in.info.enterprise_value = maybe(1700);
            in.info.target_mean = maybe(110);
            in.info.week52_low = maybe(80);
            in.info.week52_high = 120;
            in.price_in_accounts = maybe(90);
            in.model_base = maybe(100);
            if (u(rng) < 0.7)
                in.history = past().mid(u(rng) < 0.3 ? 70 : 0);
            in.last_close = maybe(97);
            for (const char* name : {"A", "B", "C", "D"}) {
                if (u(rng) < 0.7)
                    in.peers.append(peer(name, maybe(15 + 10 * u(rng)), maybe(12 * u(rng))));
            }
            const FairValueRanges r = fair_value_ranges(in);
            QCOMPARE(r.rows.size() + r.left_out.size(), 10);
            for (int k = 0; k < 10; ++k)
                QVERIFY((row(r, static_cast<Kind>(k)) != nullptr) != left_out(r, static_cast<Kind>(k)).has_value());
            for (const FairValueRow& x : r.rows)
                QVERIFY(!x.is_estimate() || x.mid > 0); // never a row at zero
        }
    }

    void days_behind_the_yearly_range() {
        QVector<Candle> daily;
        for (int i = 0; i < 400; ++i) {
            Candle c;
            c.timestamp = 86400LL * (19000 + i) + 3600; // a stamp inside the day
            c.close = i == 390 ? 0 : 10;                // one day without a price
            daily.append(c);
        }
        daily.append(daily.last()); // printed twice
        QCOMPARE(days_in_last_year(daily), 364);
        QCOMPARE(days_in_last_year({}), 0);
        FairValueInputs in = company(100);
        in.info.week52_low = 70;
        in.info.week52_high = 130;
        in.year_days = 251;
        QCOMPARE(fair_value_ranges(in).rows.at(0).n, 251);
    }

    void targets_and_the_year() {
        FairValueInputs in = company(100);
        in.info.target_mean = 120;
        in.info.analyst_count = 12;
        in.info.week52_low = 70;
        in.info.week52_high = 130;
        FairValueRanges r = fair_value_ranges(in);
        QCOMPARE(r.rows.size(), 2);
        QCOMPARE(r.rows.at(0).n, 12);
        QVERIFY(std::isnan(r.rows.at(0).low));
        NEAR(r.rows.at(0).gap, 0.2, 1e-12);
        QVERIFY(!r.rows.at(1).is_estimate());
        QVERIFY(std::isnan(r.rows.at(1).mid));
        QVERIFY(fair_value_facts(r).isEmpty()); // one estimate is no picture
        in.info.target_low = 125;               // a mean outside its own range widens it
        in.info.target_high = 150;
        r = fair_value_ranges(in);
        NEAR(r.rows.at(0).low, 120, 0);
        in.info.week52_low = 0;
        QCOMPARE(fair_value_ranges(in).rows.size(), 1);
    }

    void a_far_value_runs_off_the_axis() {
        FairValueInputs in = company(100);
        in.info.pe_ratio = 10;
        in.peers = {peer("A", 9), peer("B", 11), peer("C", 400)};
        FairValueRanges r = fair_value_ranges(in);
        NEAR(r.rows.at(0).high, 4000, 1e-9); // the figure stays what it is
        NEAR(r.axis_high, 2.6 * 110, 1e-9);
        QVERIFY(r.axis_low > 0 && r.axis_low < 90);
        in.peers = {peer("A", 9), peer("B", 11), peer("C", 12)};
        r = fair_value_ranges(in);
        NEAR(r.axis_high, 120 + 0.04 * 30, 1e-9);
        NEAR(r.axis_low, 90 - 0.04 * 30, 1e-9);
    }

    void what_is_said_about_all_of_them() {
        FairValueInputs in = company(100);
        in.price_in_accounts = 100;
        in.model_low = 60;
        in.model_base = 80;
        in.model_high = 95; // wholly below the price
        in.info.pe_ratio = 10;
        in.peers = {peer("A", 9), peer("B", 11), peer("C", 12)}; // 90 to 120, middle 110
        in.info.target_mean = 150;
        in.info.target_low = 130; // wholly above it
        in.info.target_high = 170;
        in.info.week52_low = 50;
        in.info.week52_high = 160;
        const FairValueRanges r = fair_value_ranges(in);
        const QVector<FairValueFact> facts = fair_value_facts(r);
        QCOMPARE(facts.size(), 4);
        QCOMPARE(facts.at(0).kind, Fact::Middle);
        NEAR(facts.at(0).a, 110, 1e-9);
        NEAR(facts.at(0).b, 0.10, 1e-12);
        QCOMPARE(facts.at(0).n, 3); // the year's range is not an estimate
        const std::optional<FairValueFact> inside = fact(facts, Fact::Inside);
        QVERIFY(inside);
        QCOMPARE(inside->n, 1);
        QCOMPARE(inside->m, 3);
        QCOMPARE(inside->over, 1);
        QCOMPARE(inside->under, 1);
        const std::optional<FairValueFact> apart = fact(facts, Fact::Apart); // 80 to 150
        QVERIFY(apart);
        QCOMPARE(r.rows.at(apart->n).kind, Kind::Model);
        QCOMPARE(r.rows.at(apart->m).kind, Kind::Targets);
        in.info.target_mean = 115;
        in.info.target_low = 100;
        QVERIFY(fact(fair_value_facts(fair_value_ranges(in)), Fact::Close)); // 80 to 115
    }

    void nothing_without_a_price() {
        FairValueInputs in = company(0);
        in.info.target_mean = 120;
        in.info.pe_ratio = 10;
        in.peers = {peer("A", 9), peer("B", 11), peer("C", 12)};
        const FairValueRanges r = fair_value_ranges(in);
        QVERIFY(r.rows.isEmpty());
        QVERIFY(std::isnan(r.price));
        QVERIFY(fair_value_facts(r).isEmpty());
        QVERIFY(fair_value_facts(fair_value_ranges(FairValueInputs())).isEmpty());
        in.info.current_price = std::nan("");
        QVERIFY(fair_value_ranges(in).rows.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstFairValueRanges)
#include "tst_fair_value_ranges.moc"
