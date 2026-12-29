// The crypto screen's reading of the exchange daemon's order listings and look-ups, and the
// sizing rules of its order ticket.

#include "screens/crypto_trading/CryptoOrderListing.h"
#include "screens/crypto_trading/CryptoTicketMath.h"
#include "services/crypto/Perpetuals.h"

#include <QJsonDocument>
#include <QTest>

#include <limits>

using namespace fincept::screens::crypto;

namespace {

QJsonObject order(const QString& id, const QString& symbol, const QString& kind = QStringLiteral("order"),
                  double amount = 1.0, const QString& side = QStringLiteral("sell")) {
    return QJsonObject{{"id", id},
                       {"symbol", symbol},
                       {"side", side},
                       {"type", "limit"},
                       {"amount", amount},
                       {"kind", kind},
                       {"conditional", kind != QLatin1String("order")}};
}

QStringList ids(const QJsonArray& rows) {
    QStringList out;
    for (const auto& v : rows)
        out << v.toObject().value("id").toString();
    return out;
}

QJsonObject failed(const QString& kind, const QString& scope, const QString& error, const QString& code = {}) {
    return QJsonObject{{"kind", kind}, {"scope", scope}, {"error", error}, {"code", code}};
}

} // namespace

class TestCryptoOrders : public QObject {
    Q_OBJECT
  private slots:
    // ── Listings ──
    void merging_keeps_each_order_once() {
        const QJsonArray market{order("1", "BTC/USDT:USDT"), order("2", "BTC/USDT:USDT", "trigger")};
        const QJsonArray account{order("2", "BTC/USDT:USDT", "trigger"), order("3", "BTC/USDT:USDT")};
        QCOMPARE(ids(merge_open_orders(market, account)), QStringList({"1", "2", "3"}));
        QCOMPARE(merge_open_orders({}, {}).size(), 0);
        QCOMPARE(ids(merge_open_orders(market, {})), QStringList({"1", "2"}));
        QCOMPARE(ids(merge_open_orders({}, account)), QStringList({"2", "3"}));
    }

    void a_stop_repeated_in_the_normal_list_keeps_its_own_kind() {
        // Only its own kind cancels it, whichever list came first.
        const QJsonArray plain{order("7", "BTC/USDT:USDT", "order")};
        const QJsonArray stop{order("7", "BTC/USDT:USDT", "trigger")};
        for (const auto& merged : {merge_open_orders(plain, stop), merge_open_orders(stop, plain)}) {
            QCOMPARE(merged.size(), 1);
            QCOMPARE(open_order_kind(merged.first().toObject()), QStringLiteral("trigger"));
        }
    }

    void two_legs_under_one_id_are_two_orders() {
        const QJsonArray rows{order("7", "BTC/USDT", "trigger", 1.0, "sell"),
                              order("7", "BTC/USDT", "trigger", 1.0, "buy")};
        QCOMPARE(merge_open_orders(rows, rows).size(), 2);
    }

    void ids_may_be_numbers() {
        QJsonObject a = order("", "BTC/USDT");
        a["id"] = 1234567890;
        QCOMPARE(merge_open_orders({a}, {a}).size(), 1);
        QVERIFY(open_order_line(a).contains(QLatin1String("(id 1234567890)")));
    }

    void the_market_gets_its_own_rows_from_both_listings() {
        const QJsonArray market{order("1", "BTC/USDT:USDT")};
        const QJsonArray account{order("1", "BTC/USDT:USDT"), order("2", "BTC/USDT:USDT", "trigger"),
                                 order("3", "ETH/USDT:USDT")};
        const OpenOrderSplit s = split_open_orders(market, account, "BTC/USDT:USDT");
        QCOMPARE(ids(s.here), QStringList({"1", "2"}));
        QCOMPARE(ids(s.elsewhere), QStringList({"3"}));
    }

    void without_a_market_every_order_is_in_scope() {
        const OpenOrderSplit s = split_open_orders({}, {order("1", "BTC/USDT"), order("2", "ETH/USDT")}, QString());
        QCOMPARE(ids(s.here), QStringList({"1", "2"}));
        QVERIFY(s.elsewhere.isEmpty());
    }

    void spot_and_contract_of_one_pair_are_different_markets() {
        const OpenOrderSplit s =
            split_open_orders({}, {order("1", "BTC/USDT"), order("2", "BTC/USDT:USDT")}, "BTC/USDT");
        QCOMPARE(ids(s.here), QStringList({"1"}));
        QCOMPARE(ids(s.elsewhere), QStringList({"2"}));
    }

    // ── Wording ──
    void order_types_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("type");
        QTest::addColumn<bool>("conditional");
        QTest::addColumn<QString>("text");
        QTest::newRow("limit") << "order" << "limit" << false << "LIMIT";
        QTest::newRow("market") << "order" << "market" << false << "MARKET";
        QTest::newRow("post only") << "order" << "post_only" << false << "POST ONLY";
        QTest::newRow("no type") << "order" << "" << false << "";
        // A stop that will place a limit order once triggered is not a limit order in the book.
        QTest::newRow("trigger limit") << "trigger" << "limit" << true << "TRIGGER LIMIT";
        QTest::newRow("trigger market") << "trigger" << "market" << true << "TRIGGER MARKET";
        QTest::newRow("trigger unnamed") << "trigger" << "" << true << "TRIGGER";
        QTest::newRow("own words") << "trigger" << "STOP_MARKET" << true << "STOP MARKET";
        QTest::newRow("kraken words") << "order" << "stop-loss-limit" << true << "STOP LOSS LIMIT";
        // A stop in the normal list (Kraken, Hyperliquid …) with the bare type "market".
        QTest::newRow("plain list stop") << "order" << "market" << true << "TRIGGER MARKET";
        QTest::newRow("okx algo") << "trigger" << "conditional" << true << "TP / SL";
        QTest::newRow("okx oco") << "trigger" << "oco" << true << "TP / SL";
        QTest::newRow("okx trailing") << "trailing" << "move_order_stop" << true << "TRAILING STOP";
        QTest::newRow("trailing") << "trailing" << "market" << true << "TRAILING STOP";
        QTest::newRow("bitget loss") << "tpsl:loss_plan" << "market" << true << "STOP LOSS";
        QTest::newRow("bitget position loss") << "tpsl:pos_loss" << "" << true << "STOP LOSS";
        QTest::newRow("bitget profit") << "tpsl:profit_plan" << "market" << true << "TAKE PROFIT";
        QTest::newRow("bitget position profit") << "tpsl:pos_profit" << "limit" << true << "TAKE PROFIT";
        QTest::newRow("tpsl") << "tpsl" << "market" << true << "TP / SL";
    }
    void order_types() {
        QFETCH(QString, kind);
        QFETCH(QString, type);
        QFETCH(bool, conditional);
        QFETCH(QString, text);
        QJsonObject o = order("1", "BTC/USDT", kind);
        o["type"] = type;
        o["conditional"] = conditional;
        QCOMPARE(open_order_type_text(o), text);
    }

    void an_order_line_shows_the_exact_numbers() {
        QJsonObject o = order("42", "PEPE/USDT", "order", 1250000.5, "buy");
        o["price"] = 0.00001234;
        QCOMPARE(open_order_line(o), QStringLiteral("BUY LIMIT 1250000.5 PEPE/USDT at 0.00001234 (id 42)"));
        o = order("43", "BTC/USDT:USDT", "trigger", 0.5);
        o["type"] = "market";
        o["trigger_price"] = 58000;
        QCOMPARE(open_order_line(o),
                 QStringLiteral("SELL TRIGGER MARKET 0.5 BTC/USDT:USDT, triggers at 58000 (id 43)"));
        o["price"] = 57950.5;
        o["type"] = "limit";
        QCOMPARE(open_order_line(o),
                 QStringLiteral("SELL TRIGGER LIMIT 0.5 BTC/USDT:USDT, triggers at 58000, limit 57950.5 (id 43)"));
    }

    void a_missing_size_is_said_not_shown_as_zero() {
        QJsonObject o = order("44", "BTC/USDT:USDT", "tpsl:pos_loss", 0.0);
        o["trigger_price"] = 58000;
        QCOMPARE(open_order_line(o),
                 QStringLiteral("SELL STOP LOSS (size not given) BTC/USDT:USDT, triggers at 58000 (id 44)"));
        o["amount"] = QJsonValue::Null;
        QVERIFY(open_order_line(o).contains(QLatin1String("(size not given)")));
    }

    void numbers_as_text_are_read_too() {
        QCOMPARE(plain_number_text(QJsonValue(QStringLiteral("0.10"))), QStringLiteral("0.1"));
        QCOMPARE(plain_number_text(QJsonValue(QStringLiteral("0"))), QString());
        QCOMPARE(plain_number_text(QJsonValue()), QString());
        QCOMPARE(plain_number_text(QJsonValue(1e-9)), QStringLiteral("0.000000001"));
        QCOMPARE(plain_number_text(QJsonValue(123456789012.0)), QStringLiteral("123456789012"));
    }

    // ── What a listing leaves out ──
    void a_complete_listing_has_no_gaps() {
        QVERIFY(listing_gaps(QJsonObject{{"orders", QJsonArray()}, {"partial", false}, {"truncated", false}}, "OKX")
                    .isEmpty());
        QVERIFY(listing_gaps(QJsonObject(), "OKX").isEmpty());
    }

    void one_cause_is_one_sentence() {
        const QJsonObject reply{
            {"partial", true},
            {"errors", QJsonArray{failed("trigger", "usdt", "timed out"), failed("tpsl", "usdt", "timed out"),
                                  failed("position", "inverse", "not allowed")}}};
        const QStringList gaps = listing_gaps(reply, "BITGET");
        QCOMPARE(gaps.size(), 2);
        QCOMPARE(gaps.at(0), QStringLiteral("BITGET did not return its stop and trigger orders (USDT contracts), "
                                            "take-profit and stop-loss orders (USDT contracts): timed out"));
        QCOMPARE(gaps.at(1),
                 QStringLiteral("BITGET did not return its positions (coin-margined contracts): not allowed"));
    }

    void lists_given_one_market_at_a_time_are_named() {
        const QJsonObject reply{{"partial", true},
                                {"errors", QJsonArray{failed("order", "spot", "raw text", "NOT_LISTABLE")}}};
        const QStringList gaps = listing_gaps(reply, "MEXC");
        QCOMPARE(gaps.size(), 1);
        QVERIFY(gaps.first().contains(QLatin1String("one market at a time")));
        QVERIFY(gaps.first().contains(QLatin1String("open orders (spot)")));
        QVERIFY(!gaps.first().contains(QLatin1String("raw text")));
    }

    void a_full_page_may_hide_more() {
        const QStringList gaps = listing_gaps(QJsonObject{{"truncated", true}}, "BYBIT");
        QCOMPARE(gaps.size(), 1);
        QVERIFY(gaps.first().contains(QLatin1String("there may be more")));
    }

    void partial_without_a_reason_is_still_partial() {
        QCOMPARE(listing_gaps(QJsonObject{{"partial", true}}, "GATE").size(), 1);
        QCOMPARE(listing_gaps(QJsonObject{{"partial", true}, {"errors", QJsonArray{failed("order", "", "")}}}, "GATE")
                     .first(),
                 QStringLiteral("GATE did not return its open orders: no reason given"));
    }

    void a_long_error_is_cut() {
        const QStringList gaps =
            listing_gaps(QJsonObject{{"errors", QJsonArray{failed("order", "", QString(5000, 'x'))}}}, "GATE");
        QVERIFY(gaps.first().size() < 300);
        QVERIFY(gaps.first().endsWith(QStringLiteral("…")));
    }

    // ── Looking an unconfirmed order up ──
    void look_up_results() {
        QCOMPARE(order_lookup_result({}), OrderLookup::Failed);
        QCOMPARE(order_lookup_result(QJsonObject{{"error", "timed out"}}), OrderLookup::Failed);
        QCOMPARE(order_lookup_result(QJsonObject{{"found", true}, {"complete", false}}), OrderLookup::Found);
        QCOMPARE(order_lookup_result(QJsonObject{{"found", false}, {"supported", false}, {"complete", true}}),
                 OrderLookup::Unsupported);
        QCOMPARE(order_lookup_result(QJsonObject{{"found", false}, {"supported", true}, {"complete", true}}),
                 OrderLookup::NotThere);
        QCOMPARE(order_lookup_result(QJsonObject{{"found", false}, {"supported", true}, {"complete", false}}),
                 OrderLookup::Incomplete);
        // An older daemon says nothing about completeness: that is not "it is not there".
        QCOMPARE(order_lookup_result(QJsonObject{{"found", false}}), OrderLookup::Incomplete);
    }

    // ── Ticket sizing ──
    void leverage_applies_where_it_really_does() {
        QCOMPARE(effective_leverage(true, 10), 10);
        QCOMPARE(effective_leverage(false, 10), 1); // spot
        QCOMPARE(effective_leverage(true, 0), 1);
        QCOMPARE(effective_leverage(true, -3), 1);
    }

    void a_size_leaves_room_for_its_fee() {
        // 1,000 at 1x, price 100, 0.1 %: 9.99 units cost 999.00 + 0.999 fee.
        QCOMPARE(affordable_size(1000, 1, 100, 0.001, 100), 9.99000999);
        for (int lev : {1, 2, 10, 50, 100}) {
            for (int pct : {25, 50, 75, 100}) {
                const double size = affordable_size(2000, lev, 63210.5, 0.0007, pct);
                const double cost = size * 63210.5 / lev + size * 63210.5 * 0.0007;
                QVERIFY2(cost <= 2000.0 * pct / 100.0, qPrintable(QStringLiteral("%1x %2%").arg(lev).arg(pct)));
                QVERIFY(cost > 2000.0 * pct / 100.0 * 0.999);
            }
        }
    }

    void nothing_can_be_sized_from_nothing() {
        const double inf = std::numeric_limits<double>::infinity();
        const double nan = std::numeric_limits<double>::quiet_NaN();
        QCOMPARE(affordable_size(0, 1, 100, 0, 100), 0.0);
        QCOMPARE(affordable_size(-5, 1, 100, 0, 100), 0.0);
        QCOMPARE(affordable_size(100, 1, 0, 0, 100), 0.0);
        QCOMPARE(affordable_size(100, 1, -1, 0, 100), 0.0);
        QCOMPARE(affordable_size(100, 1, 100, 0, 0), 0.0);
        QCOMPARE(affordable_size(nan, 1, 100, 0, 50), 0.0);
        QCOMPARE(affordable_size(inf, 1, 100, 0, 50), 0.0);
        QCOMPARE(affordable_size(100, 1, nan, 0, 50), 0.0);
        QCOMPARE(affordable_size(100, 1, 100, nan, 100), 1.0); // unknown fee: the size without one
        QCOMPARE(affordable_size(100, 0, 100, -1, 100), 1.0);  // leverage and fee never below 1x / zero
    }

    void a_size_from_risk_loses_that_much_at_the_stop() {
        for (const bool buy : {true, false}) {
            const double entry = 60000.0, stop = buy ? 58800.0 : 61200.0, fee = 0.0006;
            const double size = size_for_risk(100.0, buy, entry, stop, fee);
            const double lost = size * (1200.0 + fee * (entry + stop));
            QVERIFY(lost <= 100.0 && lost > 99.99);
        }
        QCOMPARE(size_for_risk(100.0, true, 50.0, 45.0, 0.0), 20.0);
        QCOMPARE(size_for_risk(100.0, true, 50.0, 45.0, -1.0), 20.0); // a rebate is not counted on
        // A stop on the wrong side, at the entry, or missing: no size.
        QCOMPARE(size_for_risk(100.0, true, 50.0, 55.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(100.0, false, 50.0, 45.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(100.0, true, 50.0, 50.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(100.0, true, 50.0, 0.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(100.0, true, 0.0, 45.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(0.0, true, 50.0, 45.0, 0.0), 0.0);
        QCOMPARE(size_for_risk(std::numeric_limits<double>::quiet_NaN(), true, 50.0, 45.0, 0.0), 0.0);
    }

    void what_an_exchange_does_not_report_is_unknown() {
        using namespace fincept::services::crypto;
        const auto read = [](const char* text) {
            return read_perpetual(QJsonDocument::fromJson(QByteArray(text)).object());
        };
        const Perpetual p = read(R"({"symbol":"BTC/USDT:USDT","mark_price":50000,"index_price":null,"percentage":-1.5,
            "funding_rate":0.0001,"funding_hours":8,"next_funding_timestamp":1798473600000,"open_interest":100,
            "open_interest_value":5000000,"quote_volume":2000000})");
        QVERIFY(p.price == 50000.0 && std::isnan(p.index) && p.next_funding_ms == 1798473600000);
        QVERIFY(std::fabs(p.funding_per_year() - 10.95) < 1e-9); // 3 a day, 365 days
        QVERIFY(p.in_dollars());
        const Perpetual hourly = read(R"({"symbol":"BTC/USDC:USDC","funding_rate":0.0001,"funding_hours":1})");
        QVERIFY(std::fabs(hourly.funding_per_year() - 87.6) < 1e-9);
        const Perpetual silent = read(R"({"symbol":"ETH/BTC:BTC","funding_rate":0.0001,"funding_hours":null})");
        QVERIFY(std::isnan(silent.funding_per_year()) && !silent.in_dollars()); // never taken for eight hours
        QVERIFY(std::isnan(silent.open_interest) && silent.next_funding_ms == 0);

        PerpetualList list;
        list.first_interest = {{p.symbol, 80.0}};
        list.compared_with_ms = list.read_ms = 1000;
        QVERIFY(std::isnan(list.interest_change(p))); // the first look has nothing to compare with
        list.read_ms = 61000;
        QVERIFY(std::fabs(list.interest_change(p) - 25.0) < 1e-9);
        QVERIFY(std::isnan(list.interest_change(hourly)) && std::isnan(list.interest_change(silent)));

        Perpetual shorts_pay = hourly;
        shorts_pay.funding = -0.0001;
        const FundingMood mood = funding_mood({p, hourly, shorts_pay, silent});
        QVERIFY(mood.longs_pay == 3 && mood.shorts_pay == 1);
        QVERIFY(std::fabs(mood.median_per_year - 10.95) < 1e-9); // of the three whose rhythm is known
        QVERIFY(std::isnan(funding_mood({}).median_per_year));
    }

    void a_ladder_spreads_the_whole_quantity() {
        const auto even = ladder(1.0, 60000, 58000, 5, false);
        QCOMPARE(even.size(), 5);
        QCOMPARE(even.first().price, 60000.0);
        QCOMPARE(even[2].price, 59000.0);
        QCOMPARE(even.last().price, 58000.0);
        for (const Rung& r : even)
            QCOMPARE(r.size, 0.2);
        QCOMPARE(average_price(even), 59000.0);

        const auto growing = ladder(1.0, 100, 90, 4, true); // 1 + 2 + 3 + 4 parts
        QCOMPARE(growing.first().size, 0.1);
        QCOMPARE(growing.last().size, 0.4);
        QVERIFY(average_price(growing) < 95.0);
        // Never more than was asked for, however the parts round.
        for (const double total : {0.1, 1.0, 0.12345678, 7.0}) {
            for (int count = 2; count <= 20; ++count) {
                for (const bool grows : {false, true}) {
                    double sum = 0.0;
                    for (const Rung& r : ladder(total, 0.00001234, 0.00001111, count, grows)) {
                        QVERIFY(r.price <= 0.00001234 && r.price >= 0.00001111);
                        sum += r.size;
                    }
                    QVERIFY2(sum <= total + 1e-12 && sum > total - count * 1.1e-8,
                             qPrintable(QString::number(sum, 'g', 12)));
                }
            }
        }
        QVERIFY(ladder(1.0, 100, 100, 5, false).isEmpty()); // nowhere to spread it
        QVERIFY(ladder(1.0, 100, 0, 5, false).isEmpty());
        QVERIFY(ladder(1.0, 0, 100, 5, false).isEmpty());
        QVERIFY(ladder(0.0, 100, 90, 5, false).isEmpty());
        QVERIFY(ladder(1.0, 100, 90, 1, false).isEmpty());
        QCOMPARE(average_price({}), 0.0);
    }

    void a_stop_beyond_the_liquidation_price_is_noticed() {
        QVERIFY(!liquidated_before(100.0, 91.0, 10)); // liquidated near 90.5
        QVERIFY(liquidated_before(100.0, 90.0, 10));
        QVERIFY(liquidated_before(100.0, 110.0, 10)); // a short
        QVERIFY(!liquidated_before(100.0, 50.0, 1));  // nothing borrowed
        QVERIFY(!liquidated_before(0.0, 50.0, 10));
    }

    void orders_elsewhere_follow_those_of_the_market() {
        const QJsonArray market{order("1", "BTC/USDT:USDT"), order("2", "BTC/USDT:USDT", "trigger")};
        // An older look at the account: order 9 of this market has gone since, order 5 is elsewhere.
        const QJsonArray account{order("9", "BTC/USDT:USDT"), order("5", "ETH/USDT"), order("1", "BTC/USDT:USDT")};
        QCOMPARE(ids(rows_with_elsewhere(market, account, "BTC/USDT:USDT")), QStringList({"1", "2", "5"}));
        QCOMPARE(ids(rows_with_elsewhere({}, account, "BTC/USDT:USDT")), QStringList({"5"}));
        QCOMPARE(ids(rows_with_elsewhere(market, {}, "BTC/USDT:USDT")), QStringList({"1", "2"}));
        // Asked for as "BTC/USD", answered as "BTC/USDT:USDT": still each order once.
        QCOMPARE(ids(rows_with_elsewhere(market, {order("1", "BTC/USDT:USDT")}, "BTC/USD")), QStringList({"1", "2"}));
    }

    void a_held_amount_is_never_rounded_up() {
        QCOMPARE(held_size(1.0, 25), 0.25);
        QCOMPARE(held_size(0.123456789, 100), 0.12345678);
        QCOMPARE(held_size(0.123456789, 150), 0.12345678);
        QCOMPARE(held_size(0.0, 50), 0.0);
        QCOMPARE(held_size(-1.0, 50), 0.0);
        QCOMPARE(held_size(1.0, 0), 0.0);
        QVERIFY(held_size(0.3, 33) <= 0.3 * 0.33);
    }
};

QTEST_APPLESS_MAIN(TestCryptoOrders)
#include "tst_crypto_orders.moc"
