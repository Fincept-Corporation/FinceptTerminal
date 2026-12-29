// PredictionEdge: the event as a whole, the price of a trade, the last trades and the holders of a
// prediction market. The expected figures were worked out by hand and with a separate script.

#include "services/prediction/PredictionEdge.h"

#include <QTimeZone>
#include <QtTest>

#include <cmath>

using namespace fincept::services::prediction;
using Kind = EdgeFact::Kind;
using Scale = LabelScale::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

const QDate kToday(2026, 12, 28);

EventQuestion ask(const QString& label, double chance, bool closed = false, const QString& question = {}) {
    EventQuestion q;
    q.id = label;
    q.label = label;
    q.question = question;
    q.chance = chance;
    q.closed = closed;
    return q;
}

QStringList labels(const EventBoard& b) {
    QStringList out;
    for (const EventQuestion& q : b.open)
        out.append(q.label);
    return out;
}

PredictionOrderBook book(const QVector<OrderLevel>& bids, const QVector<OrderLevel>& asks) {
    PredictionOrderBook b;
    b.bids = bids;
    b.asks = asks;
    return b;
}

PredictionOrderBook usual_book() {
    return book({{0.58, 100}, {0.55, 300}}, {{0.60, 100}, {0.62, 200}, {0.65, 500}});
}

TradingFee fee(double rate, double exponent = 1) {
    TradingFee f;
    f.known = true;
    f.rate = rate;
    f.exponent = exponent;
    return f;
}

PredictionTrade trade(const QString& side, const QString& outcome, double price, double size, qint64 ms) {
    PredictionTrade t;
    t.side = side;
    t.outcome = outcome;
    t.price = price;
    t.size = size;
    t.ts_ms = ms;
    return t;
}

const EdgeFact* find(const QVector<EdgeFact>& facts, Kind kind) {
    for (const EdgeFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstPredictionEdge : public QObject {
    Q_OBJECT
  private slots:
    void reads_a_label_data();
    void reads_a_label();
    void an_event_where_one_wins();
    void an_event_where_several_can_happen();
    void an_event_without_all_prices();
    void answers_in_their_natural_order();
    void limits_that_contain_each_other();
    void deadlines();
    void names_stay_by_chance();
    void whole_questions_are_shortened();

    void a_trade_through_the_book();
    void the_other_side();
    void more_than_is_on_offer();
    void a_book_that_says_nothing();
    void selling_it_back();
    void what_it_earns_until_the_end();
    void the_kelly_stake();
    void what_is_worth_buying();

    void trades_in_terms_of_the_first_outcome();
    void trades_that_do_not_count();
    void who_holds_the_contracts();

    void facts_of_a_normal_market();
    void facts_of_a_trade_that_cannot_win();
    void facts_do_not_repeat_each_other();
    void nothing_to_say();
};

// ── The whole event ──────────────────────────────────────────────────────────

void TstPredictionEdge::reads_a_label_data() {
    QTest::addColumn<QString>("label");
    QTest::addColumn<int>("kind");
    QTest::addColumn<double>("at");
    QTest::addColumn<int>("side");
    const auto row = [](const char* label, Scale kind, double at, int side) {
        QTest::newRow(*label ? label : "(empty)") << QString::fromUtf8(label) << int(kind) << at << side;
    };
    const auto day = [](int y, int m, int d) { return double(QDate(y, m, d).toJulianDay()); };
    row("$120,000", Scale::Number, 120'000, 0);
    row("↑ $150,000", Scale::Number, 150'000, 1);
    row("↓ 80k", Scale::Number, 80'000, -1);
    row("Above 4.5%", Scale::Number, 4.5, 1);
    row("4.25% to 4.50%", Scale::Number, 4.25, 0);
    row("$97,000 to 98,999.99", Scale::Number, 97'000, 0);
    row("90–94", Scale::Number, 90, 0);
    row("90 - 94", Scale::Number, 90, 0);
    row("<90", Scale::Number, 90, -1);
    row("≥ 100", Scale::Number, 100, 1);
    row("100+", Scale::Number, 100, 1);
    row("$1M+", Scale::Number, 1'000'000, 1);
    row("100 or more", Scale::Number, 100, 1);
    row("5 or fewer", Scale::Number, 5, -1);
    row("$1.5 trillion", Scale::Number, 1.5e12, 0);
    row("-1.0% to -0.5%", Scale::Number, -1, 0);
    row("53° to 54°", Scale::Number, 53, 0);
    row("1 (25 bps)", Scale::Number, 1, 0);
    row("3 cuts", Scale::Number, 3, 0);
    row("25 bps decrease", Scale::Number, -25, 0);
    row("50+ bps decrease", Scale::Number, -50, -1);
    row("25+ bps increase", Scale::Number, 25, 1);
    row("Cut >25bps", Scale::Number, -25, -1);
    row("Hike 25bps", Scale::Number, 25, 0);
    row("No change", Scale::Number, 0, 0);
    row("Fed maintains rate", Scale::Number, 0, 0);
    // Dates; without a year the next one is meant.
    row("March 31", Scale::Date, day(2027, 3, 31), 0);
    row("December 31", Scale::Date, day(2026, 12, 31), 0);
    row("December 1", Scale::Date, day(2026, 12, 1), 0); // just past is not next year's
    row("31 March 2028", Scale::Date, day(2028, 3, 31), 0);
    row("by June 30, 2027", Scale::Date, day(2027, 6, 30), -1);
    row("Before Jan 1, 2027", Scale::Date, day(2027, 1, 1), -1);
    row("October", Scale::Date, day(2027, 10, 1), 0);
    row("Q2 2027", Scale::Date, day(2027, 4, 1), 0);
    row("2028", Scale::Date, day(2028, 1, 1), 0);
    row("2030 or later", Scale::Date, day(2030, 1, 1), 1);
    row("Jan 5-11", Scale::Date, day(2027, 1, 5), 0);
    // Neither.
    row("Candidate A", Scale::None, 0, 0);
    row("20somethings", Scale::None, 0, 0);
    row("1st place", Scale::None, 0, 0);
    row("3-1", Scale::None, 0, 0);
    row("February 31", Scale::None, 0, 0);
    row("Other", Scale::None, 0, 0);
    row("", Scale::None, 0, 0);
}

void TstPredictionEdge::reads_a_label() {
    QFETCH(QString, label);
    QFETCH(int, kind);
    QFETCH(double, at);
    QFETCH(int, side);
    const LabelScale s = label_scale(label, kToday);
    QCOMPARE(int(s.kind), kind);
    if (s.kind == Scale::None)
        return;
    NEAR(s.at, at, std::abs(at) * 1e-12);
    QCOMPARE(s.side, side);
}

void TstPredictionEdge::an_event_where_one_wins() {
    const QVector<EventQuestion> q{ask("C", 0.12), ask("A", 0.62), ask("D", 0.09), ask("B", 0.21),
                                   ask("Gone", 0, true)};
    const EventBoard b = event_board(q, Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(b), QStringList({"A", "B", "C", "D"}));
    QCOMPARE(b.closed, 1);
    QCOMPARE(b.unpriced, 0);
    QVERIFY(!b.decided);
    NEAR(b.sum, 1.04, 1e-12);
    NEAR(b.surplus(), 0.04, 1e-12);
    NEAR(b.fair(0), 0.596153846153846, 1e-12);
    QCOMPARE(b.favourite(), 0);
    QCOMPARE(b.favourite(1), 1);
    QCOMPARE(b.favourite(9), -1);
    QVERIFY(std::isnan(b.fair(9)));

    // A closed question that came true ends it: the other prices are no chances any more.
    QVector<EventQuestion> over = q;
    over[1].closed = true;
    over[1].chance = 1;
    const EventBoard done = event_board(over, Exclusivity::OnlyOne, kToday);
    QVERIFY(done.decided);
    QVERIFY(std::isnan(done.surplus()));
}

void TstPredictionEdge::an_event_where_several_can_happen() {
    const QVector<EventQuestion> q{ask("A", 0.62), ask("B", 0.55)};
    for (const Exclusivity e : {Exclusivity::Several, Exclusivity::Unknown}) {
        const EventBoard b = event_board(q, e, kToday);
        NEAR(b.sum, 1.17, 1e-12); // a sum, but no surcharge
        QVERIFY(std::isnan(b.surplus()));
        QVERIFY(std::isnan(b.fair(0)));
    }
}

void TstPredictionEdge::an_event_without_all_prices() {
    // 0, NaN and nonsense are no prices; what is missing may be theirs, so there is no gap to report.
    const QVector<EventQuestion> q{ask("A", 0.5), ask("B", 0.2), ask("C", 0), ask("D", qQNaN()), ask("E", 1.7)};
    const EventBoard b = event_board(q, Exclusivity::OnlyOne, kToday);
    QCOMPARE(b.open.size(), 2);
    QCOMPARE(b.unpriced, 3);
    QVERIFY(std::isnan(b.surplus()));
    // Beyond 1 already without them, there is a surcharge whatever they cost.
    const EventBoard dear = event_board({ask("A", 0.7), ask("B", 0.4), ask("C", 0)}, Exclusivity::OnlyOne, kToday);
    NEAR(dear.surplus(), 0.1, 1e-12);

    QCOMPARE(event_board({}, Exclusivity::OnlyOne, kToday).open.size(), 0);
    QVERIFY(std::isnan(event_board({}, Exclusivity::OnlyOne, kToday).sum));
    const EventBoard one = event_board({ask("A", 0.5)}, Exclusivity::OnlyOne, kToday);
    QVERIFY(std::isnan(one.surplus())); // one answer adds up to nothing
}

void TstPredictionEdge::answers_in_their_natural_order() {
    const EventBoard b = event_board({ask("No change", 0.38), ask("25 bps decrease", 0.55),
                                      ask("25+ bps increase", 0.02), ask("50+ bps decrease", 0.05)},
                                     Exclusivity::OnlyOne, kToday);
    QCOMPARE(b.order, EventBoard::Order::Numbers);
    QCOMPARE(labels(b), QStringList({"50+ bps decrease", "25 bps decrease", "No change", "25+ bps increase"}));
    QVERIFY(!b.ladder);
    QVERIFY(b.contradictions.isEmpty());
    // 5 % below it, 60 % with it: the middle of the chance lies in the second answer.
    QCOMPARE(b.middle_from, 1);
    QCOMPARE(b.middle_to, 1);
    QCOMPARE(b.favourite(), 1);
    QCOMPARE(b.favourite(1), 2);

    // Counted things share their word, a catch-all goes last and has no place on the scale.
    const EventBoard seats =
        event_board({ask("Other", 0.4), ask("10 seats", 0.3), ask("1 seat", 0.2), ask("5 seats", 0.1)},
                    Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(seats), QStringList({"1 seat", "5 seats", "10 seats", "Other"}));
    QCOMPARE(seats.middle_from, -1);

    // Round numbers that could be years.
    const EventBoard level =
        event_board({ask("2050", 0.2), ask("1950", 0.3), ask("2000", 0.5)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(level.order, EventBoard::Order::Numbers);
    QCOMPARE(labels(level), QStringList({"1950", "2000", "2050"}));

    // The same number twice is no order.
    const EventBoard twice = event_board({ask("5", 0.2), ask("5", 0.4)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(twice.order, EventBoard::Order::ByChance);
}

void TstPredictionEdge::limits_that_contain_each_other() {
    const EventBoard b = event_board(
        {ask("Above 4.75%", 0.38), ask("Above 4%", 0.90), ask("Above 4.5%", 0.35), ask("Above 4.25%", 0.70)},
        Exclusivity::Several, kToday);
    QVERIFY(b.ladder);
    QCOMPARE(labels(b), QStringList({"Above 4%", "Above 4.25%", "Above 4.5%", "Above 4.75%"}));
    QCOMPARE(b.middle_from, 1);
    QCOMPARE(b.middle_to, 2);
    // Above 4.75 % cannot be likelier than above 4.5 %.
    QCOMPARE(b.contradictions.size(), 1);
    QCOMPARE(b.contradictions.first(), qMakePair(2, 3));

    // One cent is noise.
    const EventBoard close = event_board({ask("Above 1", 0.40), ask("Above 2", 0.41)}, Exclusivity::Several, kToday);
    QVERIFY(close.contradictions.isEmpty());
    QCOMPARE(close.middle_from, -1); // an even chance lies below every limit

    // Limits up and down: neighbours are only compared with their own kind.
    const EventBoard hit =
        event_board({ask("↑ 110k", 0.20), ask("↓ 70k", 0.15), ask("↑ 100k", 0.45), ask("↓ 80k", 0.40)},
                    Exclusivity::Several, kToday);
    QCOMPARE(labels(hit), QStringList({"↓ 70k", "↓ 80k", "↑ 100k", "↑ 110k"}));
    QVERIFY(!hit.ladder);
    QVERIFY(hit.contradictions.isEmpty());
    QCOMPARE(hit.middle_from, -1);
}

void TstPredictionEdge::deadlines() {
    const auto by = [](const char* label, double chance) {
        return ask(label, chance, false, QStringLiteral("Will it happen by %1?").arg(QLatin1String(label)));
    };
    const EventBoard b =
        event_board({by("June 30", 0.55), by("December 31", 0.08), by("March 31", 0.30)}, Exclusivity::Several, kToday);
    QCOMPARE(b.order, EventBoard::Order::Dates);
    QCOMPARE(labels(b), QStringList({"December 31", "March 31", "June 30"}));
    QVERIFY(b.ladder); // the word is in the question, not in the label
    QCOMPARE(b.middle_from, 1);
    QCOMPARE(b.middle_to, 2);
    const EventBoard wrong = event_board({by("June 30", 0.25), by("March 31", 0.30)}, Exclusivity::Several, kToday);
    QCOMPARE(wrong.contradictions.size(), 1);

    // Days on which it happens exclude each other; "Never" lies beyond the last one.
    const EventBoard on =
        event_board({ask("2028", 0.3), ask("Never", 0.4), ask("2027", 0.3)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(on), QStringList({"2027", "2028", "Never"}));
    QVERIFY(!on.ladder);
    QCOMPARE(on.middle_from, 1);
    const EventBoard late =
        event_board({ask("2028", 0.2), ask("Not before 2030", 0.6), ask("2027", 0.2)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(late), QStringList({"2027", "2028", "Not before 2030"}));
    QCOMPARE(late.middle_from, -1); // beyond the last date
}

void TstPredictionEdge::names_stay_by_chance() {
    const EventBoard b =
        event_board({ask("20somethings", 0.2), ask("Team B", 0.3), ask("Team A", 0.5)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(b.order, EventBoard::Order::ByChance);
    QCOMPARE(labels(b), QStringList({"Team A", "Team B", "20somethings"}));
    QCOMPARE(b.middle_from, -1);
    const EventBoard years =
        event_board({ask("Party A 2028", 0.2), ask("Party B 2028", 0.3)}, Exclusivity::OnlyOne, kToday);
    QCOMPARE(years.order, EventBoard::Order::ByChance);
}

void TstPredictionEdge::whole_questions_are_shortened() {
    const auto whole = [](const QString& text, double chance) { return ask(text, chance, false, text); };
    const EventBoard race =
        event_board({whole("Will Party A win the vote?", 0.3), whole("Will Party B win the vote?", 0.6)},
                    Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(race), QStringList({"B", "A"}));
    // What is left is read like any label: deadlines come in their order, the word "by" is in the question.
    const EventBoard when =
        event_board({whole("Will it happen by June 30, 2027?", 0.5), whole("Will it happen by March 31, 2027?", 0.2)},
                    Exclusivity::Unknown, kToday);
    QCOMPARE(labels(when), QStringList({"March 31", "June 30"}));
    QVERIFY(when.ladder);
    // One question that is the start of another keeps both whole.
    const QStringList kept{"Will it happen?", "Will it happen by June?"};
    const EventBoard same = event_board({whole(kept[0], 0.5), whole(kept[1], 0.2)}, Exclusivity::Unknown, kToday);
    QCOMPARE(same.open.size(), 2);
    QVERIFY(!same.open[0].label.isEmpty() && !same.open[1].label.isEmpty());
    // Short names are left alone.
    const EventBoard named =
        event_board({ask("Party A", 0.3, false, "Will Party A win?"), ask("Party B", 0.6, false, "Will Party B win?")},
                    Exclusivity::OnlyOne, kToday);
    QCOMPARE(labels(named), QStringList({"Party B", "Party A"}));
}

// ── A trade ──────────────────────────────────────────────────────────────────

void TstPredictionEdge::a_trade_through_the_book() {
    const TradeCost c = trade_cost(usual_book(), true, 250, fee(0.07));
    QVERIFY(c.complete());
    NEAR(c.paid, 153, 1e-9); // 100 at 0.60, 150 at 0.62
    NEAR(c.fee, 4.1538, 1e-9);
    NEAR(c.average(), 0.612, 1e-12);
    NEAR(c.best, 0.60, 1e-12);
    NEAR(c.worst, 0.62, 1e-12);
    NEAR(c.break_even(), 0.6286152, 1e-12);
    NEAR(c.if_right(), 92.8462, 1e-9);
    NEAR(c.if_wrong(), -157.1538, 1e-9);
    NEAR(c.expected(0.7), 175 - 157.1538, 1e-9);
    NEAR(c.expected(c.break_even()), 0, 1e-9);

    const TradeCost free = trade_cost(usual_book(), true, 250, fee(0));
    NEAR(free.break_even(), 0.612, 1e-12);
    const TradeCost unknown = trade_cost(usual_book(), true, 250, {});
    QVERIFY(std::isnan(unknown.fee));
    NEAR(unknown.break_even(), 0.612, 1e-12); // without a fee, and the caller can tell
    // Exponent 2: 100 × 0.25 × 0.24².
    NEAR(trade_cost(usual_book(), true, 100, fee(0.25, 2)).fee, 1.44, 1e-12);
}

void TstPredictionEdge::the_other_side() {
    // Bids for the first at 0.58 and 0.55 are offers of the second at 0.42 and 0.45.
    const TradeCost c = trade_cost(usual_book(), false, 200, fee(0));
    NEAR(c.paid, 87, 1e-9);
    NEAR(c.average(), 0.435, 1e-12);
    NEAR(c.worst, 0.45, 1e-12);
    const auto steps = offer_steps(usual_book(), false, fee(0));
    QCOMPARE(steps.size(), 2);
    NEAR(steps[1].total, 400, 1e-9);
}

void TstPredictionEdge::more_than_is_on_offer() {
    const TradeCost c = trade_cost(usual_book(), true, 1000, fee(0));
    QVERIFY(!c.complete());
    NEAR(c.filled, 800, 1e-9);
    NEAR(c.wanted, 1000, 1e-9);
    NEAR(c.paid, 60 + 124 + 325, 1e-9);
    // The figures are those of the 800.
    NEAR(c.if_right(), 800 - 509, 1e-9);
}

void TstPredictionEdge::a_book_that_says_nothing() {
    for (const double size : {0.0, -5.0, qQNaN(), qInf()}) {
        const TradeCost c = trade_cost(usual_book(), true, size, fee(0));
        QCOMPARE(c.filled, 0.0);
        QVERIFY(std::isnan(c.break_even()));
        QVERIFY(std::isnan(c.if_right()));
        QVERIFY(!c.complete());
    }
    QVERIFY(offer_steps({}, true, fee(0)).isEmpty());
    // Crossed: caught between two updates.
    QVERIFY(offer_steps(book({{0.61, 5}}, {{0.60, 5}}), true, fee(0)).isEmpty());
    // One side is enough to buy from it.
    QCOMPARE(offer_steps(book({}, {{0.60, 5}}), true, fee(0)).size(), 1);
    QVERIFY(offer_steps(book({}, {{0.60, 5}}), false, fee(0)).isEmpty());
    // Broken levels are left out and the order of the rest is put right.
    const auto steps =
        offer_steps(book({}, {{0.65, 5}, {0.60, 10}, {0, 9}, {1, 9}, {qQNaN(), 9}, {0.7, 0}, {0.7, -1}}), true, fee(0));
    QCOMPARE(steps.size(), 2);
    NEAR(steps[0].price, 0.60, 0);
    NEAR(steps[1].total, 15, 0);
}

void TstPredictionEdge::selling_it_back() {
    NEAR(exit_value(usual_book(), true, 150, fee(0.07)), 82.92855, 1e-9);
    NEAR(exit_value(usual_book(), false, 250, fee(0.07)), 92.8462, 1e-9);
    QVERIFY(std::isnan(exit_value(usual_book(), true, 401, fee(0)))); // 400 are bid for
    QVERIFY(std::isnan(exit_value(book({}, {{0.6, 5}}), true, 1, fee(0))));
    QVERIFY(std::isnan(exit_value(usual_book(), true, 0, fee(0))));
}

void TstPredictionEdge::what_it_earns_until_the_end() {
    const TradeCost c = trade_cost(usual_book(), true, 250, fee(0.07));
    const QDateTime now(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::utc());
    const HoldingReturn r = holding_return(c, now, now.addDays(73));
    NEAR(r.days, 73, 1e-9);
    NEAR(r.if_right, 0.590798313499260, 1e-9);
    NEAR(r.per_year, 2.95399156749630, 1e-9); // a fifth of a year
    QVERIFY(std::isnan(holding_return(c, now, now.addDays(6)).per_year));
    NEAR(holding_return(c, now, now.addDays(6)).if_right, 0.590798313499260, 1e-9);
    const HoldingReturn past = holding_return(c, now, now.addDays(-3));
    NEAR(past.days, 0, 0);
    QVERIFY(std::isnan(past.per_year));
    QVERIFY(std::isnan(holding_return(c, now, {}).days));
    QVERIFY(std::isnan(holding_return({}, now, now.addDays(73)).if_right));
}

void TstPredictionEdge::the_kelly_stake() {
    const KellyStake k = kelly_stake(0.7, 0.6286152);
    NEAR(k.full, 0.192212497657416, 1e-9);
    NEAR(k.half, 0.096106248828708, 1e-9);
    NEAR(k.stake, k.half, 0);
    const KellyStake sure = kelly_stake(0.8, 0.6286152);
    NEAR(sure.half, 0.230737499219139, 1e-9);
    NEAR(sure.stake, kKellyCap, 0); // no estimate is that good
    // No edge, no stake.
    NEAR(kelly_stake(0.6, 0.6286152).full, 0, 0);
    NEAR(kelly_stake(0.6286152, 0.6286152).stake, 0, 0);
    NEAR(kelly_stake(0.99, 1.02).full, 0, 0); // cannot win
    NEAR(kelly_stake(1, 0.5).full, 1, 0);
    QVERIFY(std::isnan(kelly_stake(qQNaN(), 0.5).full));
    QVERIFY(std::isnan(kelly_stake(0.5, qQNaN()).stake));
    QVERIFY(std::isnan(kelly_stake(1.2, 0.5).full));
}

void TstPredictionEdge::what_is_worth_buying() {
    const auto steps = offer_steps(usual_book(), true, fee(0.07));
    NEAR(steps[0].break_even, 0.6168, 1e-12);
    NEAR(steps[1].break_even, 0.636492, 1e-12);
    NEAR(steps[2].break_even, 0.665925, 1e-12);
    const WorthBuying a = worth_buying(steps, 0.635); // above the price of the second offer, below its break-even
    NEAR(a.contracts, 100, 0);
    NEAR(a.cost, 61.68, 1e-9);
    NEAR(a.expected, 1.82, 1e-9);
    const WorthBuying b = worth_buying(steps, 0.65);
    NEAR(b.contracts, 300, 0);
    NEAR(b.cost, 188.9784, 1e-9);
    NEAR(b.expected, 6.0216, 1e-9);
    NEAR(worth_buying(steps, 0.5).contracts, 0, 0);
    NEAR(worth_buying(steps, qQNaN()).contracts, 0, 0);
    NEAR(worth_buying({}, 0.9).cost, 0, 0);
}

// ── The last trades ──────────────────────────────────────────────────────────

void TstPredictionEdge::trades_in_terms_of_the_first_outcome() {
    const QVector<PredictionTrade> tape{
        trade("SELL", "No", 0.41, 30, 4000), // newest first, as the exchange sends them
        trade("BUY", "no", 0.42, 200, 3000),
        trade("sell", "Yes", 0.59, 50, 2000),
        trade("BUY", "Yes", 0.60, 100, 1000),
    };
    const TradeFlow f = trade_flow(tape, "Yes", "No");
    QCOMPARE(f.sums.prints, 4);
    QCOMPARE(f.left_out, 0);
    NEAR(f.sums.buy, 130, 1e-9); // 100 bought, 30 of the other side sold
    NEAR(f.sums.sell, 250, 1e-9);
    NEAR(f.net(), -120, 1e-9);
    NEAR(f.sums.vwap, 0.587368421052632, 1e-12);
    NEAR(f.sums.first, 0.60, 1e-12);
    NEAR(f.sums.last, 0.59, 1e-12);
    QCOMPARE(f.from_ms, 1000);
    QCOMPARE(f.to_ms, 4000);
    QCOMPARE(f.prints.size(), 4);
    QVERIFY(!f.prints[2].bought);
    NEAR(f.prints[2].price, 0.58, 1e-12);
    // By money: 84.00 for the No, not 116 at the turned-round price.
    NEAR(f.largest[0].money, 84, 1e-9);
    NEAR(f.largest[1].money, 60, 1e-9);
    NEAR(f.largest_share(), 200.0 / 380, 1e-12);
}

void TstPredictionEdge::trades_that_do_not_count() {
    const TradeFlow f = trade_flow({trade("BUY", "Maybe", 0.5, 10, 1000), trade("BUY", "", 0.5, 10, 1000),
                                    trade("HOLD", "Yes", 0.5, 10, 1000), trade("BUY", "Yes", 0.5, 10, 0),
                                    trade("BUY", "Yes", 1.5, 10, 1000), trade("BUY", "Yes", qQNaN(), 10, 1000),
                                    trade("BUY", "Yes", 0.5, -1, 1000), trade("BUY", "Yes", 0.5, 7, 1000)},
                                   "Yes", "No");
    QCOMPARE(f.sums.prints, 1);
    QCOMPARE(f.left_out, 7);
    NEAR(f.largest_share(), 1, 0);
    const TradeFlow none = trade_flow({}, "Yes", "No");
    QCOMPARE(none.sums.prints, 0);
    QVERIFY(std::isnan(none.largest_share()));
    QCOMPARE(none.to_ms, 0);
    // A market with two teams.
    const TradeFlow teams = trade_flow({trade("BUY", "Away", 0.3, 10, 1000)}, "Home", "Away");
    NEAR(teams.sums.sell, 10, 0);
    NEAR(teams.prints[0].price, 0.7, 1e-12);
}

// ── The holders ──────────────────────────────────────────────────────────────

void TstPredictionEdge::who_holds_the_contracts() {
    const auto h = [](bool first, double contracts, double entry) {
        HolderPosition p;
        p.first = first;
        p.contracts = contracts;
        p.entry = entry;
        return p;
    };
    const QVector<HolderPosition> list{h(true, 3000, 0.5), h(true, 5000, 0.4),     h(true, 1000, 0), h(true, 1000, 0.8),
                                       h(false, 900, 0.3), h(false, qQNaN(), 0.3), h(false, 0, 0.3)};
    const HolderRead r = holder_read(list, 20'000);
    QCOMPARE(r.first.listed, 4);
    QVERIFY(r.first.of_all);
    NEAR(r.first.contracts, 10'000, 0);
    NEAR(r.first.largest, 0.25, 1e-12);
    NEAR(r.first.top_ten, 0.5, 1e-12);
    QCOMPARE(r.first.with_entry, 3);
    NEAR(r.first.entry, 0.477777777777778, 1e-12);
    NEAR(r.first.entry_cover, 0.9, 1e-12);
    NEAR(r.first.entry_low, 0.4, 0);
    NEAR(r.first.entry_high, 0.8, 0);
    QCOMPARE(r.second.listed, 1);
    NEAR(r.second.largest, 0.045, 1e-12);

    // Without the open interest, or with one that cannot be right, the listed ones are the base ...
    for (const double outstanding : {qQNaN(), 0.0, 9000.0}) {
        const HolderRead alone = holder_read(list, outstanding);
        QVERIFY(!alone.first.of_all);
        NEAR(alone.first.largest, 0.5, 1e-12);
        QVERIFY(std::isnan(alone.first.top_ten)); // ... and all of them would always be 100 %
    }
    const HolderRead none = holder_read({}, 100);
    QCOMPARE(none.first.listed, 0);
    QVERIFY(std::isnan(none.first.largest));
    QVERIFY(std::isnan(none.first.entry));
}

// ── What stands out ──────────────────────────────────────────────────────────

namespace {
/// A usual market: four candidates with 4 % on top, a trade of 250, a tape and holders.
EdgeView usual_view() {
    EdgeView v;
    v.board =
        event_board({ask("A", 0.62), ask("B", 0.21), ask("C", 0.12), ask("D", 0.09)}, Exclusivity::OnlyOne, kToday);
    const auto steps = offer_steps(usual_book(), true, fee(0.07));
    v.cost = trade_cost(usual_book(), true, 250, fee(0.07));
    v.exit = exit_value(usual_book(), true, 250, fee(0.07));
    v.chance = 0.70;
    v.days = 73;
    v.worth = worth_buying(steps, v.chance);
    v.price = 0.59;
    v.now_ms = 100'000'000;
    QVector<PredictionTrade> tape;
    for (int i = 0; i < 30; ++i)
        tape.append(trade(i % 5 ? "BUY" : "SELL", "Yes", 0.55 + i * 0.001, 10, 99'000'000 + i * 1000));
    v.flow = trade_flow(tape, "Yes", "No");
    QVector<HolderPosition> holders;
    for (int i = 0; i < 12; ++i) {
        HolderPosition p;
        p.contracts = 100;
        p.entry = 0.40;
        holders.append(p);
    }
    v.holders = holder_read(holders, 1500);
    return v;
}
} // namespace

void TstPredictionEdge::facts_of_a_normal_market() {
    const auto facts = edge_facts(usual_view());
    const EdgeFact* over = find(facts, Kind::Surcharge);
    QVERIFY(over);
    NEAR(over->a, 1.04, 1e-12);
    NEAR(over->b, 0.04, 1e-12);
    QCOMPARE(over->n, 4);
    const EdgeFact* first = find(facts, Kind::Favourite);
    QVERIFY(first);
    QCOMPARE(first->name, QStringLiteral("A"));
    QCOMPARE(first->name2, QStringLiteral("B"));
    const EdgeFact* worth = find(facts, Kind::WorthUpTo);
    QVERIFY(worth);
    NEAR(worth->a, 800, 0); // every offer breaks even below 70 %
    // 0.70 / 0.6286152 - 1 in a fifth of a year.
    const EdgeFact* year = find(facts, Kind::EarnsPerYear);
    QVERIFY(year);
    NEAR(year->a, 0.113558819449482, 1e-12);
    NEAR(year->b, 0.567794097247409, 1e-12);
    const EdgeFact* moved = find(facts, Kind::SizeMovesPrice);
    QVERIFY(moved);
    NEAR(moved->a, 0.612, 1e-12);
    // 250 sold back: 100 at 0.58, 150 at 0.55, less the fee.
    const EdgeFact* exit = find(facts, Kind::CostlyExit);
    QVERIFY(exit);
    NEAR(exit->b, 157.1538 - (140.5 - 0.07 * (24.36 + 37.125)), 1e-9);
    const EdgeFact* pressed = find(facts, Kind::OneSided);
    QVERIFY(pressed);
    NEAR(pressed->a, 0.8, 1e-12);
    QCOMPARE(pressed->m, 1);
    NEAR(pressed->b, 0.029, 1e-12);
    const EdgeFact* big = find(facts, Kind::Concentrated);
    QVERIFY(big);
    NEAR(big->a, 1000.0 / 1500, 1e-12);
    const EdgeFact* ahead = find(facts, Kind::EntryAhead);
    QVERIFY(ahead);
    NEAR(ahead->a, 0.40, 1e-12);
    NEAR(ahead->b, 0.59, 1e-12);
    for (int i = 1; i < facts.size(); ++i)
        QVERIFY(facts[i - 1].weight >= facts[i].weight);
}

void TstPredictionEdge::facts_of_a_trade_that_cannot_win() {
    EdgeView v;
    v.cost = trade_cost(book({}, {{0.985, 100}}), true, 50, fee(1.5)); // the fee eats more than the last cents
    QVERIFY(v.cost.break_even() > 1);
    v.chance = 0.99;
    const auto facts = edge_facts(v);
    QCOMPARE(facts.first().kind, Kind::CannotWin);
    QVERIFY(!find(facts, Kind::NoEdge)); // that is the same statement again, weaker
    QVERIFY(!find(facts, Kind::SmallPrize));
}

void TstPredictionEdge::facts_do_not_repeat_each_other() {
    // Below its break-even at any size.
    EdgeView v = usual_view();
    v.chance = 0.55;
    v.worth = worth_buying(offer_steps(usual_book(), true, fee(0.07)), v.chance);
    auto facts = edge_facts(v);
    QVERIFY(find(facts, Kind::NoEdge));
    QVERIFY(!find(facts, Kind::WorthUpTo));
    QVERIFY(!find(facts, Kind::EarnsPerYear));
    // The first hundred are worth it, the whole order is not: only the first is said.
    v.chance = 0.62;
    v.worth = worth_buying(offer_steps(usual_book(), true, fee(0.07)), v.chance);
    facts = edge_facts(v);
    QVERIFY(find(facts, Kind::WorthUpTo));
    QVERIFY(!find(facts, Kind::NoEdge));
    QVERIFY(!find(facts, Kind::EarnsPerYear));
    // A few days are no year.
    v = usual_view();
    v.days = 5;
    QVERIFY(!find(edge_facts(v), Kind::EarnsPerYear));

    // One trade that makes the whole pressure is not a crowd.
    v = usual_view();
    QVector<PredictionTrade> tape;
    for (int i = 0; i < 25; ++i)
        tape.append(trade(i % 2 ? "BUY" : "SELL", "Yes", 0.58, 10, 99'000'000 + i * 1000));
    tape.append(trade("BUY", "Yes", 0.59, 900, 99'900'000));
    v.flow = trade_flow(tape, "Yes", "No");
    facts = edge_facts(v);
    const EdgeFact* one = find(facts, Kind::OneTrade);
    QVERIFY(one);
    NEAR(one->a, 900.0 / 1150, 1e-12);
    NEAR(one->b, 531, 1e-9);
    QVERIFY(!find(facts, Kind::OneSided));

    // A tape that ended days ago says only that.
    v.now_ms = v.flow.to_ms + qint64(72) * 3'600'000;
    facts = edge_facts(v);
    const EdgeFact* old = find(facts, Kind::OldPrice);
    QVERIFY(old);
    NEAR(old->a, 72, 1e-9);
    QVERIFY(!find(facts, Kind::OneTrade));

    // An event on a scale names its middle, not also its favourite.
    v.board =
        event_board({ask("Above 4%", 0.9), ask("Above 5%", 0.3), ask("Above 6%", 0.4)}, Exclusivity::Several, kToday);
    facts = edge_facts(v);
    const EdgeFact* mid = find(facts, Kind::Middle);
    QVERIFY(mid);
    QCOMPARE(mid->name, QStringLiteral("Above 4%"));
    QCOMPARE(mid->name2, QStringLiteral("Above 5%"));
    QVERIFY(!find(facts, Kind::Favourite));
    const EdgeFact* odd = find(facts, Kind::Contradiction);
    QVERIFY(odd);
    QCOMPARE(odd->name2, QStringLiteral("Above 6%"));

    // Extreme prices: what one wrong trade costs, or how rarely the bet has to work.
    v.cost = trade_cost(book({{0.88, 100}}, {{0.90, 100}}), true, 100, fee(0));
    facts = edge_facts(v);
    const EdgeFact* prize = find(facts, Kind::SmallPrize);
    QVERIFY(prize);
    NEAR(prize->a, 9, 1e-9);
    v.cost = trade_cost(book({}, {{0.05, 100}}), true, 100, fee(0));
    facts = edge_facts(v);
    const EdgeFact* shot = find(facts, Kind::LongShot);
    QVERIFY(shot);
    NEAR(shot->a, 20, 1e-9);

    // An open race.
    v.board = event_board({ask("A", 0.24), ask("B", 0.2), ask("C", 0.2), ask("D", 0.18), ask("E", 0.18)},
                          Exclusivity::OnlyOne, kToday);
    facts = edge_facts(v);
    const EdgeFact* race = find(facts, Kind::OpenRace);
    QVERIFY(race);
    QCOMPARE(race->n, 3);
    QVERIFY(!find(facts, Kind::Surcharge)); // it adds up to exactly 1

    // A thin book, worth buying to its end: its size is said once.
    v.cost = trade_cost(usual_book(), true, 5000, fee(0));
    v.chance = 0.9;
    v.worth = worth_buying(offer_steps(usual_book(), true, fee(0)), v.chance);
    facts = edge_facts(v);
    QVERIFY(!find(facts, Kind::WorthUpTo));
    const EdgeFact* thin = find(facts, Kind::ThinBook);
    QVERIFY(thin);
    NEAR(thin->a, 800, 1e-9);
    NEAR(thin->b, 5000, 1e-9);
    QVERIFY(!find(facts, Kind::SizeMovesPrice));
}

void TstPredictionEdge::nothing_to_say() {
    QVERIFY(edge_facts({}).isEmpty());
    // Two answers that several can win, no trade, no tape.
    EdgeView v;
    v.board = event_board({ask("A", 0.62), ask("B", 0.55)}, Exclusivity::Several, kToday);
    QVERIFY(edge_facts(v).isEmpty());
}

QTEST_APPLESS_MAIN(TstPredictionEdge)
#include "tst_prediction_edge.moc"
