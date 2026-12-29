// The trade journal: fills told apart (JournalKeys), what they cost and the trades they make
// (JournalTrades).

#include "services/trade_journal/JournalKeys.h"
#include "services/trade_journal/JournalTrades.h"

#include <QTest>

#include <algorithm>

using namespace fincept::services::journal;
using fincept::trading::ProductType;
using fincept::trading::charges::BrokeragePlan;

namespace {

constexpr int kIst = 19800;

qint64 ist(const char* time) {
    QDateTime t = QDateTime::fromString(QString::fromLatin1(time), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    t.setTimeZone(QTimeZone::fromSecondsAheadOfUtc(kIst));
    return t.toMSecsSinceEpoch();
}

const qint64 kLater = ist("2027-02-01 12:00:00");

/// A fill on India's clock. `side`: 'B' or 'S'.
Fill fill(const char* time, char side, double quantity, double price, const char* symbol = "TCS",
          const char* exchange = "NSE", const char* product = "CNC") {
    static int number = 0;
    Fill f;
    f.account_id = QStringLiteral("a1");
    f.broker_id = QStringLiteral("zerodha");
    f.symbol = QString::fromLatin1(symbol);
    f.exchange = QString::fromLatin1(exchange);
    f.product = QString::fromLatin1(product);
    f.buy = side == 'B';
    f.quantity = quantity;
    f.price = price;
    f.currency = QStringLiteral("INR");
    f.time_ms = ist(time);
    f.utc_offset_s = kIst;
    f.source = kFromBroker;
    f.fill_id = QString::number(++number);
    f.order_id = QStringLiteral("o") + f.fill_id;
    f.key = QStringLiteral("k") + f.fill_id;
    return f;
}

QVector<Trade> trades_of(const QVector<Fill>& fills, qint64 now = kLater) {
    return build_trades(fills, QVector<FillCost>(fills.size()), now); // without costs
}

PlanFor plan(const BrokeragePlan& p) {
    return [p](const Fill&) { return p; };
}

} // namespace

class TstJournalTrades : public QObject {
    Q_OBJECT

  private slots:
    // ── Trades ──
    void a_round_trip_with_partial_exits() {
        const auto t =
            trades_of({fill("2026-12-01 09:20:00", 'B', 100, 100), fill("2026-12-02 10:00:00", 'B', 50, 130),
                       fill("2026-12-03 11:00:00", 'S', 30, 120), fill("2026-12-07 15:00:00", 'S', 120, 140)});
        QCOMPARE(t.size(), 1);
        QVERIFY(t[0].state == TradeState::Closed && t[0].is_long);
        QCOMPARE(t[0].legs.size(), 4);
        QCOMPARE(t[0].avg_entry, 110.0);
        QCOMPARE(t[0].avg_exit, 136.0);
        QCOMPARE(t[0].max_quantity, 150.0);
        QCOMPARE(t[0].gross, 150 * 26.0);
        QCOMPARE(t[0].open_day(), QDate(2026, 12, 1));
        QCOMPARE(t[0].close_day(), QDate(2026, 12, 7));
        QVERIFY(t[0].product == ProductType::Delivery);
        QVERIFY(t[0].charges_missing); // nobody said what they cost
    }

    void an_open_position_shows_what_was_booked() {
        const auto t =
            trades_of({fill("2026-12-01 09:20:00", 'B', 100, 100), fill("2026-12-02 10:00:00", 'S', 40, 110)});
        QCOMPARE(t.size(), 1);
        QVERIFY(t[0].state == TradeState::Open);
        QCOMPARE(t[0].open_quantity, 60.0);
        QCOMPARE(t[0].gross, 400.0);
        QVERIFY(!t[0].has_result());
    }

    void through_zero_makes_two_trades() {
        const auto t = trades_of({fill("2026-12-01 09:20:00", 'S', 50, 200, "NIFTY29DEC26FUT", "NFO", "NRML"),
                                  fill("2026-12-02 10:00:00", 'B', 125, 190, "NIFTY29DEC26FUT", "NFO", "NRML"),
                                  fill("2026-12-03 10:00:00", 'S', 75, 195, "NIFTY29DEC26FUT", "NFO", "NRML")});
        QCOMPARE(t.size(), 2);
        QVERIFY(!t[0].is_long && t[1].is_long);
        QCOMPARE(t[0].gross, 500.0);
        QCOMPARE(t[1].gross, 375.0);
        QCOMPARE(t[1].entry_quantity, 75.0);
        QCOMPARE(t[0].expiry, QDate(2026, 12, 29));
        QVERIFY(t[0].key != t[1].key);
    }

    void products_are_separate_positions() {
        const auto t = trades_of({fill("2026-12-01 09:20:00", 'B', 10, 100),
                                  fill("2026-12-01 09:30:00", 'S', 10, 105, "TCS", "NSE", "MIS"),
                                  fill("2026-12-01 14:30:00", 'B', 10, 101, "TCS", "NSE", "MIS")});
        QCOMPARE(t.size(), 2);
        QVERIFY(t[0].state == TradeState::Open && t[0].is_long);
        QVERIFY(t[1].state == TradeState::Closed && !t[1].is_long);
        QCOMPARE(t[1].gross, 40.0);
        QVERIFY(t[1].product == ProductType::Intraday);
    }

    // Bought intraday, a part sold, the rest converted to delivery and sold two days later.
    void an_intraday_position_left_open_is_carried_on() {
        const QVector<Fill> fills{fill("2026-12-01 09:20:00", 'B', 100, 100, "TCS", "NSE", "MIS"),
                                  fill("2026-12-01 14:00:00", 'S', 40, 104, "TCS", "NSE", "MIS"),
                                  fill("2026-12-03 10:00:00", 'S', 60, 110)};
        const auto t = trades_of(fills);
        QCOMPARE(t.size(), 2);
        QVERIFY(t[0].product == ProductType::Intraday && t[1].product == ProductType::Delivery);
        QCOMPARE(t[0].gross, 160.0);
        QCOMPARE(t[0].max_quantity, 40.0);
        QCOMPARE(t[1].gross, 600.0);
        QVERIFY(t[0].state == TradeState::Closed && t[1].state == TradeState::Closed);
        QVERIFY(t[0].key != t[1].key); // both begin with the same fill
        // While that day runs it is one open intraday position.
        const auto now = trades_of({fills[0], fills[1]}, ist("2026-12-01 14:30:00"));
        QCOMPARE(now.size(), 1);
        QVERIFY(now[0].state == TradeState::Open);
        QCOMPARE(now[0].open_quantity, 60.0);
        // A contract goes on as a carried position, short as well.
        const auto future = trades_of({fill("2026-12-01 09:20:00", 'S', 75, 200, "NIFTY29DEC26FUT", "NFO", "MIS"),
                                       fill("2026-12-04 10:00:00", 'B', 75, 180, "NIFTY29DEC26FUT", "NFO", "NRML")});
        QCOMPARE(future.size(), 1);
        QVERIFY(future[0].product == ProductType::Margin);
        QCOMPARE(future[0].gross, 1500.0);
    }

    // A file that names no product: what was bought and sold on one day is intraday.
    void without_a_product_the_day_decides() {
        const auto t = trades_of({fill("2026-12-01 09:20:00", 'B', 100, 100, "TCS", "NSE", ""),
                                  fill("2026-12-02 09:20:00", 'S', 30, 110, "TCS", "NSE", ""),
                                  fill("2026-12-02 11:20:00", 'B', 30, 105, "TCS", "NSE", ""),
                                  fill("2026-12-04 09:20:00", 'S', 100, 120, "TCS", "NSE", "")});
        QCOMPARE(t.size(), 2);
        QCOMPARE(t[0].gross, 2000.0);
        QVERIFY(t[0].product == ProductType::Delivery && t[0].is_long);
        QCOMPARE(t[1].gross, 150.0);
        QVERIFY(t[1].product == ProductType::Intraday && !t[1].is_long);
        // For a contract the product stays unknown.
        const auto option = trades_of({fill("2026-12-01 09:20:00", 'B', 75, 100, "NIFTY29DEC2625000CE", "NFO", ""),
                                       fill("2026-12-01 09:50:00", 'S', 75, 110, "NIFTY29DEC2625000CE", "NFO", "")});
        QCOMPARE(option.size(), 1);
        QVERIFY(!option[0].product);
        QCOMPARE(option[0].gross, 750.0);
    }

    // Shares bought before the journal began: no result, and no short position either.
    void a_sale_of_unknown_shares() {
        const auto t =
            trades_of({fill("2026-12-01 09:20:00", 'B', 10, 100), fill("2026-12-02 09:20:00", 'S', 25, 120),
                       fill("2026-12-02 09:21:00", 'S', 5, 121), fill("2026-12-03 09:20:00", 'S', 7, 125),
                       fill("2026-12-04 09:20:00", 'B', 10, 110), fill("2026-12-07 09:20:00", 'S', 10, 115)});
        QCOMPARE(t.size(), 4);
        QCOMPARE(t[0].gross, 200.0);
        QVERIFY(t[1].state == TradeState::EntryMissing);
        QCOMPARE(t[1].exit_quantity, 20.0); // 15 of the first sale and the 5 of the second
        QVERIFY(!t[1].has_result() && std::isnan(t[1].net) && std::isnan(t[1].avg_entry));
        QVERIFY(t[2].state == TradeState::EntryMissing); // another day
        QVERIFY(t[3].state == TradeState::Closed && t[3].is_long);
        QCOMPARE(t[3].gross, 50.0);
    }

    void a_share_is_one_on_both_exchanges() {
        const auto t = trades_of(
            {fill("2026-12-01 09:20:00", 'B', 10, 100), fill("2026-12-02 09:20:00", 'S', 10, 101, "TCS", "BSE")});
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].gross, 10.0);
    }

    void margin_bought_shares_sold_as_ordinary_ones() {
        const auto t = trades_of({fill("2026-12-01 09:20:00", 'B', 10, 100, "TCS", "NSE", "MTF"),
                                  fill("2026-12-02 09:20:00", 'B', 5, 100), fill("2026-12-03 09:20:00", 'S', 15, 110)});
        QCOMPARE(t.size(), 2);
        QVERIFY(t[0].state == TradeState::Closed && t[0].product == ProductType::MTF);
        QVERIFY(t[1].state == TradeState::Closed && t[1].product == ProductType::Delivery);
        QCOMPARE(t[0].gross + t[1].gross, 150.0);
    }

    void accounts_and_markets_do_not_mix() {
        Fill other = fill("2026-12-02 09:20:00", 'S', 10, 110);
        other.account_id = QStringLiteral("a2");
        const auto t = trades_of({fill("2026-12-01 09:20:00", 'B', 10, 100), other,
                                  fill("2026-12-03 09:20:00", 'S', 10, 110, "TCS", "NASDAQ", "")});
        QCOMPARE(t.size(), 3);
        QVERIFY(t[1].state == TradeState::EntryMissing);
        QVERIFY(t[2].state == TradeState::Open && !t[2].is_long); // elsewhere shares can be sold short
    }

    void one_position_outside_india() {
        Fill in = fill("2026-12-01 20:20:00", 'S', 10, 190, "AAPL", "NASDAQ", "MIS");
        Fill out = fill("2026-12-08 20:20:00", 'B', 10, 180, "AAPL", "ARCA", "CNC");
        in.currency = out.currency = QStringLiteral("USD");
        const auto t = trades_of({in, out});
        QCOMPARE(t.size(), 1);
        QVERIFY(!t[0].product);
        QCOMPARE(t[0].gross, 100.0);
    }

    void the_paper_engine_keeps_products_apart_and_can_be_short() {
        const auto paper = [](Fill f) {
            f.source = kFromPaper;
            f.paper = true;
            return f;
        };
        const auto t = trades_of({paper(fill("2026-12-01 09:20:00", 'S', 10, 100)),
                                  paper(fill("2026-12-01 09:30:00", 'B', 4, 101, "TCS", "NSE", "MIS")),
                                  paper(fill("2026-12-01 15:20:00", 'S', 4, 102, "TCS", "NSE", "MIS")),
                                  paper(fill("2026-12-03 09:20:00", 'B', 10, 95))});
        QCOMPARE(t.size(), 2);
        QCOMPARE(t[0].gross, 50.0);
        QCOMPARE(t[1].gross, 4.0);
        const auto coins = trades_of({paper(fill("2026-12-01 09:20:00", 'B', 0.1, 90000, "BTC/USDT", "", "")),
                                      paper(fill("2026-12-01 23:20:00", 'B', 0.2, 90000, "BTC/USDT", "", "")),
                                      paper(fill("2026-12-03 09:20:00", 'S', 0.3, 91000, "BTC/USDT", "", ""))});
        QCOMPARE(coins.size(), 1);
        QVERIFY(coins[0].state == TradeState::Closed); // 0.1 + 0.2 - 0.3 is nothing
        QVERIFY(std::abs(coins[0].gross - 300) < 1e-6);
    }

    void contract_sizes() {
        Fill in = fill("2026-12-01 09:20:00", 'B', 100, 135000, "GOLDM05FEB27FUT", "MCX", "NRML");
        Fill out = fill("2026-12-02 09:20:00", 'S', 100, 135500, "GOLDM05FEB27FUT", "MCX", "NRML");
        in.multiplier = out.multiplier = 0.1;
        QCOMPARE(trades_of({in, out})[0].gross, 5000.0);
        in.multiplier = out.multiplier = 0;
        const auto unknown = trades_of({in, out});
        QVERIFY(unknown[0].state == TradeState::Closed);
        QVERIFY(!unknown[0].has_result() && std::isnan(unknown[0].gross));
        QCOMPARE(unknown[0].avg_exit, 135500.0);
    }

    void rows_that_are_no_fills() {
        QVERIFY(trades_of({}).isEmpty());
        QVERIFY(trades_of({fill("2026-12-01 09:20:00", 'B', 0, 100), fill("2026-12-01 09:20:00", 'B', qQNaN(), 100)})
                    .isEmpty());
    }

    // The order of the input does not matter; time does.
    void in_any_order() {
        QVector<Fill> fills{fill("2026-12-01 09:20:00", 'B', 100, 100), fill("2026-12-02 10:00:00", 'S', 60, 130),
                            fill("2026-12-03 11:00:00", 'S', 40, 120)};
        std::reverse(fills.begin(), fills.end());
        const auto t = trades_of(fills);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].gross, 2600.0);
        QCOMPARE(fills[t[0].legs[0].fill].price, 100.0);
    }

    // ── Costs ──
    // Two fills of one order pay one capped brokerage, divided by their value.
    void one_order_pays_once() {
        QVector<Fill> f{fill("2026-12-01 09:20:00", 'B', 300, 1000, "TCS", "NSE", "MIS"),
                        fill("2026-12-01 09:20:01", 'B', 100, 1000, "TCS", "NSE", "MIS"),
                        fill("2026-12-01 14:20:00", 'S', 400, 1100, "TCS", "NSE", "MIS")};
        f[1].order_id = f[0].order_id;
        const auto cost = fill_costs(f, plan(fincept::trading::charges::indian_plan()), kLater);
        QCOMPARE(cost[0].items.brokerage, 15.0);
        QCOMPARE(cost[1].items.brokerage, 5.0);
        const auto t = build_trades(f, cost, kLater);
        QCOMPARE(t.size(), 1);
        QVERIFY(std::abs(t[0].charges - 200.62) < 0.005);
        QVERIFY(std::abs(t[0].net - (40000 - 200.62)) < 0.005);
        QVERIFY(t[0].charges_estimated && !t[0].charges_missing);
        QVERIFY(std::abs(t[0].charge_items.total() - t[0].charges) < 1e-9);
    }

    // Delivery orders of the same day are intraday for the tax.
    void bought_and_sold_the_same_day() {
        const BrokeragePlan none;
        const auto tax = [&none](const QVector<Fill>& f, qint64 now = kLater) {
            QList<double> out;
            for (const FillCost& c : fill_costs(f, plan(none), now))
                out.append(qRound(c.items.stt * 100) / 100.0);
            return out;
        };
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 100, 1000), fill("2026-12-01 14:20:00", 'S', 100, 1000)}),
                 (QList<double>{0, 25}));
        // Of 100 bought, 40 were sold again; the other 60 are delivered.
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 100, 1000), fill("2026-12-01 14:20:00", 'S', 40, 1000)}),
                 (QList<double>{60, 10}));
        // An intraday order comes first: the 50 delivered ones are the others.
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 50, 1000),
                      fill("2026-12-01 09:30:00", 'B', 50, 1000, "TCS", "NSE", "MIS"),
                      fill("2026-12-01 14:20:00", 'S', 50, 1000, "TCS", "NSE", "MIS")}),
                 (QList<double>{50, 0, 12.5}));
        // Still open and intraday: it will be closed today.
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 50, 1000, "TCS", "NSE", "MIS")}, ist("2026-12-01 10:00:00")),
                 (QList<double>{0}));
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 50, 1000, "TCS", "NSE", "MIS")}),
                 (QList<double>{50})); // it was not
        QCOMPARE(tax({fill("2026-12-01 09:20:00", 'B', 50, 1000)}, ist("2026-12-01 10:00:00")), (QList<double>{50}));
    }

    void what_the_broker_says_counts() {
        QVector<Fill> f{fill("2026-12-01 09:20:00", 'B', 10, 100), fill("2026-12-03 09:20:00", 'S', 10, 110)};
        f[0].charges = 3.5;
        const auto cost = fill_costs(f, plan({}), kLater);
        QVERIFY(cost[0].kind == FillCost::Kind::Reported && cost[1].kind == FillCost::Kind::Estimated);
        QCOMPARE(cost[0].total, 3.5);
        // Abroad without a plan nothing is known, and that is not the same as free.
        Fill us = fill("2026-12-01 20:20:00", 'B', 10, 190, "AAPL", "NASDAQ", "");
        QVERIFY(fill_costs({us}, {}, kLater)[0].kind == FillCost::Kind::Unknown);
        const auto free = fill_costs({us}, plan({}), kLater); // a broker that takes nothing
        QVERIFY(free[0].kind == FillCost::Kind::Estimated && free[0].total == 0);
        BrokeragePlan per_order;
        per_order.per_order = 1;
        QCOMPARE(fill_costs({us}, plan(per_order), kLater)[0].total, 1.0);
        // Neither is a day before the table of rates.
        QVERIFY(fill_costs({fill("2019-12-02 09:20:00", 'B', 10, 100)}, plan({}), kLater)[0].kind ==
                FillCost::Kind::Unknown);
    }

    void the_depository_is_paid_once_a_day() {
        BrokeragePlan p;
        p.per_delivery_sale = 15.34;
        const auto cost =
            fill_costs({fill("2026-12-01 09:20:00", 'S', 10, 100), fill("2026-12-01 09:40:00", 'S', 10, 100),
                        fill("2026-12-02 09:40:00", 'S', 10, 100)},
                       plan(p), kLater);
        QCOMPARE(cost[0].items.depository, 15.34);
        QCOMPARE(cost[1].items.depository, 0.0);
        QCOMPARE(cost[2].items.depository, 15.34);
    }

    // The booked part of an open trade carries its share of what the entry cost.
    void costs_of_a_partly_closed_trade() {
        QVector<Fill> f{fill("2026-12-01 09:20:00", 'B', 100, 100), fill("2026-12-03 09:20:00", 'S', 25, 110)};
        f[0].charges = 40;
        f[1].charges = 7;
        const auto t = build_trades(f, fill_costs(f, plan({}), kLater), kLater);
        QCOMPARE(t[0].charges, 17.0);
        QCOMPARE(t[0].net, 233.0);
    }

    void expired_contracts() {
        QVector<Fill> f{fill("2026-12-28 09:20:00", 'B', 75, 100, "NIFTY29DEC2625000CE", "NFO", "NRML"),
                        fill("2026-12-29 15:30:00", 'S', 75, 0, "NIFTY29DEC2625000CE", "NFO", "NRML")};
        f[1].source = kAtExpiry;
        const auto cost = fill_costs(f, plan(fincept::trading::charges::indian_plan()), kLater);
        QCOMPARE(cost[1].total, 23.6); // brokerage and its GST, nothing else
        const auto t = build_trades(f, cost, kLater);
        QCOMPARE(t[0].gross, -7500.0);
        QVERIFY(t[0].state == TradeState::Closed);
    }

    // ── Notes and R ──
    void r_in_units_of_the_planned_risk() {
        auto t = trades_of({fill("2026-12-01 09:20:00", 'B', 100, 100), fill("2026-12-03 09:20:00", 'S', 100, 115)})[0];
        QCOMPARE(r_multiple(t, 95.0).value(), 3.0);
        QVERIFY(!r_multiple(t, 105.0)); // above the entry: that is no stop of a purchase
        QVERIFY(!r_multiple(t, 100.0));
        QVERIFY(!r_multiple(t, std::nullopt));
        auto s = trades_of({fill("2026-12-01 09:20:00", 'S', 75, 200, "NIFTY29DEC26FUT", "NFO", "NRML"),
                            fill("2026-12-04 10:00:00", 'B', 75, 210, "NIFTY29DEC26FUT", "NFO", "NRML")})[0];
        QCOMPARE(r_multiple(s, 205.0).value(), -2.0);
        QVERIFY(!r_multiple(trades_of({fill("2026-12-01 09:20:00", 'B', 1, 100)})[0], 95.0)); // still open
    }

    void notes_stay_with_their_trade() {
        const Fill older = fill("2026-11-20 09:20:00", 'B', 10, 90);
        const Fill entry = fill("2026-12-01 09:20:00", 'B', 10, 100);
        const Fill exit = fill("2026-12-03 09:20:00", 'S', 20, 115);
        const Fill next = fill("2026-12-04 09:20:00", 'B', 10, 100);
        Notes notes;
        Note note;
        note.setup = QStringLiteral("breakout");
        note.stop = 95;
        notes.insert({entry.account_id, entry.key}, note);
        Note other;
        other.setup = QStringLiteral("pullback");
        notes.insert({next.account_id, next.key}, other);
        // An import has added a purchase before the one the note was written for.
        const QVector<Fill> fills{older, entry, exit, next};
        auto t = trades_of(fills);
        attach_notes(t, fills, notes);
        QCOMPARE(t.size(), 2);
        QCOMPARE(t[0].note.setup, QString("breakout"));
        QCOMPARE(t[0].note_key, entry.key);
        QCOMPARE(t[1].note.setup, QString("pullback"));
        QVERIFY(t[1].note_key.isEmpty());
        QVERIFY(!t[1].r_multiple);
        // A note of the next trade does not wander to this one when it has none.
        notes.remove({entry.account_id, entry.key});
        const Fill flip = fill("2026-12-08 09:20:00", 'S', 30, 100, "NIFTY29DEC26FUT", "NFO", "NRML");
        const Fill long_leg = fill("2026-12-07 09:20:00", 'B', 10, 100, "NIFTY29DEC26FUT", "NFO", "NRML");
        notes.insert({flip.account_id, flip.key}, note);
        auto two = trades_of({long_leg, flip});
        attach_notes(two, {long_leg, flip}, notes);
        QVERIFY(two[0].note.is_empty());
        QCOMPARE(two[1].note.setup, QString("breakout"));
    }

    // ── Keys ──
    void the_same_answer_has_the_same_keys() {
        QVector<Fill> first{fill("2026-12-01 09:20:00", 'B', 10, 100), fill("2026-12-01 09:21:00", 'S', 10, 101)};
        QVector<Fill> again{first[1], first[0]}; // newest first
        QCOMPARE(assign_keys(first), 0);
        QCOMPARE(assign_keys(again), 0);
        QCOMPARE(first[0].key, again[0].key);
        QCOMPARE(first[1].key, again[1].key);
        QVERIFY(first[0].key != first[1].key);
        // Exchanges number their trades anew every day, each side on its own.
        QVector<Fill> days{first[0], first[0], first[0]};
        days[1].time_ms += 86400'000;
        days[2].buy = false;
        QCOMPARE(assign_keys(days), 0);
        QCOMPARE(QSet<QString>({days[0].key, days[1].key, days[2].key}).size(), 3);
    }

    void without_numbers() {
        Fill f = fill("2026-12-01 09:20:00", 'B', 10, 100);
        f.fill_id.clear();
        QVector<Fill> two{f, f}; // twice the same in the same second: two executions
        QCOMPARE(assign_keys(two), 0);
        QVERIFY(two[0].key != two[1].key);
        QVector<Fill> later{f, f, f};
        assign_keys(later);
        const NewFills found = fills_to_add(two, later);
        QCOMPARE(found.known, 2);
        QCOMPARE(found.fresh.size(), 1);
        // The same list the next morning brings nothing.
        for (Fill& old : later)
            old.time_ms += 86400'000;
        assign_keys(later);
        QCOMPARE(fills_to_add(two, later).fresh.size(), 0);
    }

    void a_number_twice() {
        const Fill f = fill("2026-12-01 09:20:00", 'B', 10, 100);
        QVector<Fill> batch{f, f};
        QCOMPARE(assign_keys(batch), 1); // a file that was joined from two
        QCOMPARE(batch.size(), 1);
        Fill part = f; // one that numbers orders, not executions
        part.quantity = 5;
        QVector<Fill> parts{f, part};
        QCOMPARE(assign_keys(parts), 0);
        QCOMPARE(parts.size(), 2);
        QVERIFY(parts[0].key != parts[1].key);
    }

    // The terminal recorded the day itself; then the broker's file for the month is imported.
    void a_file_does_not_double_what_was_recorded() {
        QVector<Fill> held{fill("2026-12-01 09:20:00", 'B', 75, 100.05, "NIFTY29DEC2625000CE", "NFO"),
                           fill("2026-12-01 09:20:01", 'B', 75, 100.05, "NIFTY29DEC2625000CE", "NFO")};
        assign_keys(held);
        QVector<Fill> file = held;
        file.append(fill("2026-11-30 10:00:00", 'B', 75, 90, "NIFTY29DEC2625000CE", "NFO"));
        for (Fill& f : file) {
            f.source = kFromFile + QStringLiteral("1");
            f.fill_id += QStringLiteral("-x"); // numbered its own way
        }
        file[0].time_ms = ist("2026-12-01 09:20:00");
        file[1].time_ms = ist("2026-12-01 09:20:00"); // times to the minute
        assign_keys(file);
        const NewFills found = fills_to_add(held, file);
        QCOMPARE(found.known, 2);
        QCOMPARE(found.fresh.size(), 1);
        QCOMPARE(found.fresh[0].price, 90.0);
        QCOMPARE(fills_to_add(held, held).fresh.size(), 0);
    }

    // After midnight a broker still lists the day before, and its times got the new date.
    void yesterdays_list_with_todays_date() {
        QVector<Fill> held{fill("2026-12-04 15:20:07", 'B', 10, 100), fill("2026-12-04 15:20:09", 'S', 10, 101)};
        assign_keys(held);
        QVector<Fill> stale = held;
        for (Fill& f : stale)
            f.time_ms += 86400'000; // a Saturday
        assign_keys(stale);
        QCOMPARE(fills_to_add(held, stale).fresh.size(), 0);
        stale[0].order_id = QStringLiteral("another");
        QCOMPARE(fills_to_add(held, stale).fresh.size(), 1);
        stale[1].time_ms += 30 * 86400'000LL; // the number may be used again by then
        assign_keys(stale);
        QCOMPARE(fills_to_add(held, stale).fresh.size(), 2);
    }

    // One broker's two numbers are two fills, however alike they look.
    void different_numbers_of_one_broker() {
        QVector<Fill> held{fill("2026-12-01 09:20:00", 'B', 10, 100)};
        QVector<Fill> batch{held[0], held[0]};
        batch[1].fill_id += QStringLiteral("7");
        assign_keys(held);
        assign_keys(batch);
        const NewFills found = fills_to_add(held, batch);
        QCOMPARE(found.known, 1);
        QCOMPARE(found.fresh.size(), 1);
        // The other time of day: not the same fill of a file either.
        QVector<Fill> file{held[0]};
        file[0].source = kFromFile + QStringLiteral("1");
        file[0].fill_id = QStringLiteral("99");
        file[0].time_ms += 3600'000;
        assign_keys(file);
        QCOMPARE(fills_to_add(held, file).fresh.size(), 1);
        file[0].time_known = false; // only the day is known: then it is
        assign_keys(file);
        QCOMPARE(fills_to_add(held, file).fresh.size(), 0);
    }
};

QTEST_APPLESS_MAIN(TstJournalTrades)
#include "tst_journal_trades.moc"
