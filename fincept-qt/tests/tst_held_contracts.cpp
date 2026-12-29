// What an account holds in the derivatives book: read from its rows, valued at its own prices, and moved.

#include "services/options/BookMath.h"
#include "services/options/HeldMapping.h"
#include "services/options/OptionModels.h"

#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::services::options;
namespace bk = book;
using fincept::trading::contract_parts;

namespace {

constexpr double kSpot = 24000, kRate = 0.067;
const QDateTime kNow(QDate(2026, 12, 22), QTime(5, 30), QTimeZone::UTC); // 11:00 in India

bool near(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

held::Row row(const QString& symbol, double quantity, double entry, const QString& exchange = QStringLiteral("NFO")) {
    held::Row r;
    r.account = QStringLiteral("Mine");
    r.account_id = QStringLiteral("a1");
    r.symbol = symbol;
    r.exchange = exchange;
    r.product = QStringLiteral("NRML");
    r.currency = QStringLiteral("INR");
    r.quantity = quantity;
    r.entry = entry;
    return r;
}

bk::BookPosition position(const held::Row& r) {
    return held::book_position(r, contract_parts(r.symbol));
}

/// The market as HeldContracts gives it, with options of `iv` on an underlying at kSpot.
bk::MarketView market_of(const QVector<bk::BookPosition>& positions, double iv) {
    bk::MarketView m;
    m.today = QDate(2026, 12, 22);
    bk::UnderlyingQuote spot;
    spot.spot = kSpot;
    m.underlyings.insert(QStringLiteral("NIFTY"), spot);
    for (const bk::BookPosition& p : positions) {
        const bk::BookLeg& leg = p.legs.first();
        if (!leg.is_option())
            continue;
        bk::ContractQuote q;
        q.as_of = kNow;
        q.underlying = kSpot;
        q.rate = kRate;
        q.ends = option_expiry_moment(leg.expiry, ExpiryVenue::India);
        q.price = models::bsm_full(leg.type == bk::LegType::Call, kSpot, leg.strike,
                                   kNow.msecsTo(q.ends) / (365.0 * 86'400'000.0), kRate, 0.0, iv)
                      .price;
        m.contracts.insert(leg.contract, q);
    }
    return m;
}

} // namespace

class TestHeldContracts : public QObject {
    Q_OBJECT
  private slots:
    void rows_become_positions() {
        bk::BookPosition p = position(row(QStringLiteral("NIFTY29DEC2624000CE"), -150, 180));
        QCOMPARE(p.kind, QStringLiteral("option"));
        QCOMPARE(p.underlying, QStringLiteral("NIFTY"));
        QCOMPARE(p.multiplier, 1.0); // an Indian position counts units, not lots
        QCOMPARE(p.legs.first().type, bk::LegType::Call);
        QCOMPARE(p.legs.first().quantity, -150.0);
        QCOMPARE(p.legs.first().strike, 24000.0);
        QCOMPARE(p.legs.first().expiry, QDate(2026, 12, 29));
        QCOMPARE(p.legs.first().contract, QStringLiteral("NFO:NIFTY29DEC2624000CE"));

        held::Row us = row(QStringLiteral("AAPL  270115P00190000"), 2, 3.1, QString());
        p = position(us);
        QCOMPARE(p.legs.first().type, bk::LegType::Put);
        QCOMPARE(p.legs.first().strike, 190.0);
        QCOMPARE(p.multiplier, 100.0);

        held::Row gold = row(QStringLiteral("GOLD05FEB27FUT"), 1, 98000, QStringLiteral("MCX"));
        gold.multiplier = 100; // a lot is a kilogram, the price is for ten grams
        p = position(gold);
        QCOMPARE(p.kind, QStringLiteral("future"));
        QCOMPARE(p.multiplier, 100.0);

        p = position(row(QStringLiteral("RELIANCE"), 500, 1400, QStringLiteral("NSE")));
        QCOMPARE(p.kind, QStringLiteral("stock"));
        QCOMPARE(p.underlying, QStringLiteral("RELIANCE"));
        QCOMPARE(p.legs.first().quantity, 500.0);
        // Two products of one contract are two rows.
        held::Row intraday = row(QStringLiteral("RELIANCE"), 500, 1400, QStringLiteral("NSE"));
        intraday.product = QStringLiteral("MIS");
        QVERIFY(position(intraday).id != p.id);
    }

    void when_trading_ends() {
        const auto mcx_close = [](const QDate& d) { return QDateTime(d, QTime(18, 25), QTimeZone::UTC); };
        const auto end = [&](const char* symbol, const char* exchange) {
            return held::contract_end(*contract_parts(QString::fromLatin1(symbol)), QString::fromLatin1(exchange),
                                      mcx_close);
        };
        QCOMPARE(end("NIFTY29DEC2624000CE", "NFO"), QDateTime(QDate(2026, 12, 29), QTime(10, 0), QTimeZone::UTC));
        QCOMPARE(end("SENSEX31DEC2680000PE", "BFO"), QDateTime(QDate(2026, 12, 31), QTime(10, 0), QTimeZone::UTC));
        QCOMPARE(end("USDINR29DEC2690CE", "CDS"), QDateTime(QDate(2026, 12, 29), QTime(7, 0), QTimeZone::UTC));
        QCOMPARE(end("GOLD25JAN2798000CE", "MCX"), QDateTime(QDate(2027, 1, 25), QTime(18, 25), QTimeZone::UTC));
        QCOMPARE(end("AAPL  270115P00190000", ""), QDateTime(QDate(2027, 1, 15), QTime(21, 0), QTimeZone::UTC));
        QVERIFY(!end("NIFTY26DEC24000CE", "NFO").isValid()); // a broker's name that does not say the day
        QVERIFY(held::on_a_future(QStringLiteral("MCX")) && !held::on_a_future(QStringLiteral("BFO")));
    }

    void greeks_follow_from_the_accounts_price() {
        const QVector<bk::BookPosition> book{position(row(QStringLiteral("NIFTY29DEC2624000CE"), -150, 200)),
                                             position(row(QStringLiteral("NIFTY29DEC26FUT"), 75, 24100)),
                                             position(row(QStringLiteral("NIFTY26JAN2723000PE"), 75, 90))};
        bk::MarketView m = market_of(book, 0.14);
        m.futures.insert(QStringLiteral("NFO:NIFTY29DEC26FUT"), 24050);
        const auto results = bk::value_book(book, m);
        const bk::LegResult& call = results[0].legs.first();
        QCOMPARE(call.source, bk::MarkSource::Held);
        QVERIFY(near(call.iv, 0.14, 1e-6));
        const double years =
            kNow.msecsTo(option_expiry_moment(QDate(2026, 12, 29), ExpiryVenue::India)) / 31'536'000'000.0;
        const auto g = models::bsm_full(true, kSpot, 24000, years, kRate, 0, 0.14);
        QVERIFY(near(call.delta, -150 * g.delta, 1e-6));
        QVERIFY(near(call.theta, -150 * g.theta / 365, 1e-6));
        QVERIFY(near(call.vega, -150 * g.vega / 100, 1e-6));
        QVERIFY(near(call.pnl, -150 * (g.price - 200), 1e-6));
        QCOMPARE(results[1].total.delta, 75.0);
        QCOMPARE(results[1].total.pnl, 75.0 * -50);

        const auto sum = bk::summarise(book, results, m.today);
        QCOMPARE(sum.by_underlying.size(), 1);
        QVERIFY(near(sum.by_underlying[0].delta, results[0].total.delta + 75 + results[2].total.delta, 1e-9));
        QCOMPARE(sum.stale, 0);
    }

    void what_cannot_be_known_is_said() {
        const QVector<bk::BookPosition> book{position(row(QStringLiteral("NIFTY29DEC2620000CE"), 75, 3900))};
        bk::MarketView m = market_of(book, 0.14);
        bk::ContractQuote& q = m.contracts[book[0].legs.first().contract];
        // Traded a little under what exercise is worth: no volatility, but it moves like the index.
        q.price = 3990;
        bk::PositionResult r = bk::value_position(book[0], m);
        QCOMPARE(r.total.source, bk::MarkSource::Held);
        QVERIFY(std::isnan(r.total.iv));
        QCOMPARE(r.total.delta, 75.0);
        QCOMPARE(r.total.vega, 0.0);
        // No price of the index: a value, no Greeks, and the total says that something is missing.
        q.underlying = market::kNoValue;
        r = bk::value_position(book[0], m);
        QCOMPARE(r.total.source, bk::MarkSource::HeldNoGreeks);
        QCOMPARE(r.total.pnl, 75.0 * 90);
        QCOMPARE(r.total.delta, 0.0);
        QVERIFY(r.stale);
        QCOMPARE(bk::after_move(book[0], r, {}).unknown, 1);
        // The day it expires is not known, or it is over.
        q.underlying = kSpot;
        q.ends = {};
        QCOMPARE(bk::value_position(book[0], m).total.source, bk::MarkSource::HeldNoGreeks);
        q.ends = kNow.addSecs(-60);
        QCOMPARE(bk::value_position(book[0], m).total.source, bk::MarkSource::HeldNoGreeks);
        // No price at all.
        q.price = market::kNoValue;
        QCOMPARE(bk::value_position(book[0], m).total.source, bk::MarkSource::Entry);
    }

    void a_move_reprices() {
        const QVector<bk::BookPosition> book{position(row(QStringLiteral("NIFTY26JAN2724500CE"), -75, 260)),
                                             position(row(QStringLiteral("NIFTY29DEC26FUT"), 75, 24100))};
        bk::MarketView m = market_of(book, 0.14);
        m.futures.insert(QStringLiteral("NFO:NIFTY29DEC26FUT"), 24050);
        const auto r = bk::value_book(book, m);
        QVERIFY(near(bk::after_move(book[0], r[0], {}).pnl, r[0].total.pnl, 1e-6));
        QVERIFY(near(bk::after_move(book[0], r[0], {}).delta, r[0].total.delta, 1e-6));

        const bk::Moved moved = bk::after_move(book[0], r[0], {-5, 6, 10});
        const double years = r[0].legs.first().years - 10 / 365.0;
        const auto g = models::bsm_full(true, 0.95 * kSpot, 24500, years, kRate, 0, 0.20);
        QVERIFY(near(moved.pnl, -75 * (g.price - 260), 1e-6));
        QVERIFY(near(moved.delta, -75 * g.delta, 1e-6));
        QVERIFY(near(moved.dollar_delta, -75 * g.delta * 0.95 * kSpot, 1e-3));
        QVERIFY(near(bk::after_move(book[1], r[1], {-5, 6, 10}).pnl, 75 * (0.95 * 24050 - 24100), 1e-6));

        // Past its expiry it is worth what exercise pays, whatever the volatility.
        const bk::Moved over = bk::after_move(book[0], r[0], {5, 50, 400});
        QVERIFY(near(over.pnl, -75 * (1.05 * kSpot - 24500 - 260), 1e-6));
        QCOMPARE(over.delta, -75.0);
        QVERIFY(near(bk::after_move(book[0], r[0], {-200, 0, 0}).pnl, 75 * 260, 1.0)); // nothing falls below zero
    }

    void a_market_price_off_the_model_converges() {
        // Marked at the mid of a chain, 10 above the model at the chain's volatility: the difference is there
        // today, half of it at half time and none at expiry.
        bk::BookPosition p = position(row(QStringLiteral("NIFTY26JAN2724000CE"), 1, 0));
        bk::PositionResult r;
        bk::LegResult leg;
        leg.source = bk::MarkSource::ChainMid;
        leg.spot = kSpot;
        leg.years = 0.1;
        leg.iv = 0.15;
        leg.mark = models::bsm_full(true, kSpot, 24000, 0.1, 0, 0, 0.15).price + 10;
        r.legs = {leg};
        QVERIFY(near(bk::after_move(p, r, {}).pnl, leg.mark, 1e-9));
        QVERIFY(near(bk::after_move(p, r, {0, 0, 18.25}).pnl,
                     models::bsm_full(true, kSpot, 24000, 0.05, 0, 0, 0.15).price + 5, 1e-6));
        QCOMPARE(bk::after_move(p, r, {1, 0, 36.5}).pnl, 240.0);
    }

    void the_payoff_of_an_underlying() {
        // A bull spread for 60 points on 75: breakeven at 24060.
        const QVector<bk::BookPosition> book{position(row(QStringLiteral("NIFTY29DEC2624000CE"), 75, 160)),
                                             position(row(QStringLiteral("NIFTY29DEC2624200CE"), -75, 100)),
                                             position(row(QStringLiteral("BANKNIFTY29DEC2652000CE"), 30, 500))};
        const bk::MarketView m = market_of(book, 0.14);
        const auto r = bk::value_book(book, m);
        const bk::PayoffLines lines = bk::payoff_lines(book, r, QStringLiteral("NIFTY"));
        QCOMPARE(lines.spot, kSpot);
        QVERIFY(near(lines.days, 7.0 + 4.5 / 24, 1e-6)); // to 15:30 on the 29th
        QCOMPARE(lines.breakevens.size(), 1);
        QVERIFY(near(lines.breakevens[0], 24060, 1.0));
        QVERIFY(near(lines.first_end.first(), -75 * 60, 1e-6));
        QVERIFY(near(lines.first_end.last(), 75 * 140, 1e-6));
        const int middle = int(lines.underlying.size()) / 2;
        QVERIFY(near(lines.underlying[middle], kSpot, 1e-6));
        QVERIFY(near(lines.today[middle], r[0].total.pnl + r[1].total.pnl, 1e-6));
        QCOMPARE(lines.unknown, 0);
        QVERIFY(bk::payoff_lines(book, r, QStringLiteral("SENSEX")).underlying.isEmpty());
        QVERIFY(bk::payoff_lines({}, {}, QStringLiteral("NIFTY")).underlying.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TestHeldContracts)
#include "tst_held_contracts.moc"
