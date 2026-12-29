// tst_arena_accounting.cpp
//
// What an Alpha Arena account is worth (ArenaAccounting.h). A price that has not arrived is
// unknown, not zero; the standings of an ended competition are what the accounts hold.
//
// (The test class is declared before any raw string literal: moc can miss a Q_OBJECT class that
// follows one. No raw string is passed to a macro.)

#include "services/alpha_arena/ArenaAccounting.h"

#include <QObject>
#include <QTest>

using namespace fincept::arena;

class TstArenaAccounting : public QObject {
    Q_OBJECT

  private slots:
    void current_price();
    void short_position();
    void missing_price_is_not_zero();
    void last_known_price_before_entry_price();
    void one_missing_price_among_several();
    void empty_account();
    void prices_of_a_stored_round();
    void final_equity();
    void past_competition();
    void closing_a_position();
    void a_liquidation_costs_the_margin_and_no_more();
};

/// 0.1 BTC bought at 50,000 with 5x leverage: margin 1,000.
static PositionRow taa_position(const QString& coin, const QString& side, double qty, double entry, double leverage,
                                double funding = 0) {
    PositionRow p;
    p.coin = coin;
    p.side = side;
    p.qty = qty;
    p.entry_price = entry;
    p.leverage = leverage;
    p.funding_accrued = funding;
    return p;
}

static const QString kTaaBtc = QStringLiteral("BTC");
static const QString kTaaEth = QStringLiteral("ETH");
static const QString kTaaLong = QStringLiteral("long");

void TstArenaAccounting::current_price() {
    const auto v =
        arena_account_view(9000, {taa_position(kTaaBtc, kTaaLong, 0.1, 50000, 5, 3)}, {{kTaaBtc, 51000}}, {});
    QCOMPARE(v.upnl.value(kTaaBtc), 97.0); // 0.1 * 1,000 - 3 funding
    QCOMPARE(v.margin_used, 1000.0);
    QCOMPARE(v.equity, 10097.0);
    QVERIFY(v.not_current.isEmpty());
}

void TstArenaAccounting::short_position() {
    const auto v = arena_account_view(9000, {taa_position(kTaaBtc, QStringLiteral("short"), 0.1, 50000, 5)},
                                      {{kTaaBtc, 51000}}, {});
    QCOMPARE(v.upnl.value(kTaaBtc), -100.0);
    QCOMPARE(v.equity, 9900.0);
}

void TstArenaAccounting::missing_price_is_not_zero() {
    const QVector<PositionRow> book = {taa_position(kTaaBtc, kTaaLong, 0.1, 50000, 5)};
    const auto v = arena_account_view(9000, book, {}, {});
    QCOMPARE(v.equity, 10000.0); // at a price of zero it was 5,000
    QCOMPARE(v.not_current, QStringList{kTaaBtc});
    // A zero in the feed is a gap as well.
    QCOMPARE(arena_account_view(9000, book, {{kTaaBtc, 0.0}}, {}).equity, 10000.0);
}

void TstArenaAccounting::last_known_price_before_entry_price() {
    const QVector<PositionRow> book = {taa_position(kTaaBtc, kTaaLong, 0.1, 50000, 5)};
    const auto v = arena_account_view(9000, book, {}, {{kTaaBtc, 48000}});
    QCOMPARE(v.equity, 9800.0);
    QCOMPARE(v.not_current, QStringList{kTaaBtc});
    // A current price replaces it.
    const auto now = arena_account_view(9000, book, {{kTaaBtc, 52000}}, {{kTaaBtc, 48000}});
    QCOMPARE(now.equity, 10200.0);
    QVERIFY(now.not_current.isEmpty());
}

void TstArenaAccounting::one_missing_price_among_several() {
    const QVector<PositionRow> book = {taa_position(kTaaBtc, kTaaLong, 0.1, 50000, 5),
                                       taa_position(kTaaEth, kTaaLong, 1, 3000, 3)};
    const auto v = arena_account_view(8000, book, {{kTaaBtc, 51000}}, {});
    QCOMPARE(v.not_current, QStringList{kTaaEth});
    QCOMPARE(v.upnl.value(kTaaBtc), 100.0);
    QCOMPARE(v.upnl.value(kTaaEth), 0.0);
    QCOMPARE(v.equity, 8000.0 + 1000 + 100 + 1000);
}

void TstArenaAccounting::empty_account() {
    const auto v = arena_account_view(10000, {}, {}, {});
    QCOMPARE(v.equity, 10000.0);
    QVERIFY(v.not_current.isEmpty()); // cash has no price to miss: its equity may be stored
}

void TstArenaAccounting::prices_of_a_stored_round() {
    const QString json = QStringLiteral(R"({"BTC":{"mid":94126.5,"oi":1},"ETH":{"mid":0},"SOL":{"oi":2},"X":7})");
    const auto mids = arena_mids_from_snapshot(json);
    QCOMPARE(mids.size(), 1);
    QCOMPARE(mids.value(kTaaBtc), 94126.5);
    QVERIFY(arena_mids_from_snapshot(QString()).isEmpty());
    QVERIFY(arena_mids_from_snapshot(QStringLiteral("not json")).isEmpty());
}

void TstArenaAccounting::final_equity() {
    const double last_round = 10120.0;
    // Closed out: cash, whatever the last round said.
    QCOMPARE(arena_final_equity(true, 10073.4, &last_round, 10000), 10073.4);
    // Ended with an open book: the last stored equity.
    QCOMPARE(arena_final_equity(false, 9000, &last_round, 10000), 10120.0);
    QCOMPARE(arena_final_equity(false, 9000, nullptr, 10000), 10000.0);
}

void TstArenaAccounting::past_competition() {
    QCOMPARE(arena_past_upnl(0, std::nullopt), std::optional<double>(0.0));
    QCOMPARE(arena_past_upnl(0, 55.0), std::optional<double>(0.0)); // closed after the last round
    QCOMPARE(arena_past_upnl(2, -31.5), std::optional<double>(-31.5));
    QVERIFY(!arena_past_upnl(2, std::nullopt).has_value()); // not known is not 0.00
}

void TstArenaAccounting::closing_a_position() {
    // Margin 1,000, a gain of 150, a fee of 2: the fee is not in the recorded result.
    for (const bool liquidated : {false, true}) {
        const auto s = arena_settle_close(1000, 150, 2, liquidated);
        QCOMPARE(s.credit, 1148.0);
        QCOMPARE(s.realized, 150.0);
    }
    // A stop that slips beyond the margin is the account's loss.
    QCOMPARE(arena_settle_close(1000, -1100, 2, false).credit, -102.0);
    QCOMPARE(arena_settle_close(1000, -1100, 2, false).realized, -1100.0);
}

void TstArenaAccounting::a_liquidation_costs_the_margin_and_no_more() {
    const auto s = arena_settle_close(1000, -1250, 2, true);
    QCOMPARE(s.credit, 0.0);
    QCOMPARE(s.realized, -998.0);                  // with the fee of 2: the margin
    QCOMPARE(1000.0 + s.realized - 2.0, s.credit); // the books agree
    QCOMPARE(arena_settle_close(1000, -900, 2, true).credit, 98.0);
}

QTEST_APPLESS_MAIN(TstArenaAccounting)
#include "tst_arena_accounting.moc"
