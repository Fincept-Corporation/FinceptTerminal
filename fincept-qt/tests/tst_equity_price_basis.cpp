// Unit tests for the units and shares behind Equity Research's figures:
//   src/services/equity/AsTradedBars.h      bars as they traded, not dividend-adjusted
//   src/services/equity/LiveQuoteOverlay.h  a profile at a newer price
//   src/services/equity/PerShareBasis.h     statement totals per quoted share
//   src/services/equity/StreamQuote.h       a broker's live price
//   src/services/equity/EquityValuationModels.cpp  implied price at an EV multiple, country premium,
//                                                  from the value of the firm to that of a share
//
// Every expected number is worked out by hand in the comment beside it. The company figures are
// real ones (USD unless noted), rounded.

#include "services/equity/AsTradedBars.h"
#include "services/equity/EquityValuationModels.h"
#include "services/equity/LiveQuoteOverlay.h"
#include "services/equity/PerShareBasis.h"
#include "services/equity/StreamQuote.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

#include <cmath>
#include <limits>

using namespace fincept::services::equity;

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

bool pb_near(double a, double b, double tol = 1e-4) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b));
}

StockInfo pb_profile() {
    StockInfo s;
    s.symbol = QStringLiteral("ACME");
    s.current_price = 100;
    s.price_time = 1000;
    s.market_cap = 1000;
    s.enterprise_value = 1200; // net debt 200
    s.pe_ratio = 20;
    s.forward_pe = 18;
    s.peg_ratio = 2;
    s.price_to_book = 4;
    s.ev_to_revenue = 3;  // revenue 400
    s.ev_to_ebitda = 12;  // EBITDA 100
    s.dividend_yield = 2; // 2.00 a share
    s.shares_outstanding = 10;
    s.book_value = 25;
    s.week52_high = 120;
    s.week52_low = 80;
    s.target_mean = 130;
    s.roe = 0.2;
    return s;
}

QuoteData pb_quote(double price, qint64 at = 2000) {
    QuoteData q;
    q.symbol = QStringLiteral("ACME");
    q.price = price;
    q.market_time = at;
    return q;
}

} // namespace

class TestEquityPriceBasis : public QObject {
    Q_OBJECT
  private slots:
    void bars_as_traded();
    void bars_without_a_traded_close();
    void profile_follows_the_quote();
    void profile_keeps_its_own_when_the_quote_does_not_fit();
    void profile_after_a_split();
    void quoted_share_factor();
    void per_quoted_share_figures();
    void price_at_an_ev_multiple();
    void country_premium();
    void firm_value_needs_net_debt();
    void a_brokers_price();
};

void TestEquityPriceBasis::bars_as_traded() {
    // Adjusted close 100, traded close 125: every price of the bar × 1.25.
    const QJsonArray in{QJsonObject{{"timestamp", 1.0},
                                    {"open", 98.0},
                                    {"high", 101.0},
                                    {"low", 97.0},
                                    {"close", 100.0},
                                    {"volume", 5000.0},
                                    {"price_close", 125.0}},
                        QJsonObject{{"timestamp", 2.0},
                                    {"open", 126.0},
                                    {"high", 128.0},
                                    {"low", 124.0},
                                    {"close", 127.0},
                                    {"volume", 6000.0}}};
    const QJsonArray out = as_traded_bars(in);
    QCOMPARE(out.size(), 2);
    const QJsonObject a = out[0].toObject();
    QCOMPARE(a["open"].toDouble(), 122.5);
    QCOMPARE(a["high"].toDouble(), 126.25);
    QCOMPARE(a["low"].toDouble(), 121.25);
    QCOMPARE(a["close"].toDouble(), 125.0);
    QCOMPARE(a["adj_close"].toDouble(), 100.0);
    QCOMPARE(a["volume"].toDouble(), 5000.0);
    QVERIFY(!a.contains("price_close"));
    QCOMPARE(out[1].toObject(), in[1].toObject()); // nothing paid since: the bar as it came

    // A close at the day's high stays there: 100.1 × (123.4567 / 100.1) need not be 123.4567.
    const QJsonObject top = as_traded_bars({QJsonObject{
        {"open", 99.0}, {"high", 100.1}, {"low", 98.0}, {"close", 100.1}, {"price_close", 123.4567}}})[0]
                                .toObject();
    QVERIFY(top["high"].toDouble() >= top["close"].toDouble());
    QCOMPARE(top["close"].toDouble(), 123.4567);
}

void TestEquityPriceBasis::bars_without_a_traded_close() {
    QVERIFY(as_traded_bars({}).isEmpty());
    // Zero, negative, null: no close to go by, so the bar stays and only the key goes.
    for (const QJsonValue& bad : {QJsonValue(0.0), QJsonValue(-3.0), QJsonValue(QJsonValue::Null)}) {
        QJsonObject bar{{"open", 9.0}, {"high", 11.0}, {"low", 8.0}, {"close", 10.0}};
        const QJsonObject plain = bar;
        bar.insert("price_close", bad);
        QCOMPARE(as_traded_bars({bar})[0].toObject(), plain);
    }
    // A bar without an open keeps not having one.
    const QJsonObject b =
        as_traded_bars({QJsonObject{{"open", QJsonValue::Null}, {"close", 10.0}, {"price_close", 12.0}}})[0].toObject();
    QVERIFY(b["open"].isNull());
    QCOMPARE(b["close"].toDouble(), 12.0);
}

void TestEquityPriceBasis::profile_follows_the_quote() {
    const StockInfo s = with_live_quote(pb_profile(), pb_quote(110));
    QCOMPARE(s.current_price, 110.0);
    QCOMPARE(s.price_time, qint64(2000));
    QVERIFY(pb_near(s.market_cap, 1100));
    QVERIFY(pb_near(s.enterprise_value, 1300)); // 1100 + the same net debt of 200
    QVERIFY(pb_near(s.pe_ratio, 22));
    QVERIFY(pb_near(s.forward_pe, 19.8));
    QVERIFY(pb_near(s.peg_ratio, 2.2));
    QVERIFY(pb_near(s.price_to_book, 4.4));
    QVERIFY(pb_near(s.ev_to_revenue, 3.25));     // 1300 / 400
    QVERIFY(pb_near(s.ev_to_ebitda, 13));        // 1300 / 100
    QVERIFY(pb_near(s.dividend_yield, 1.81818)); // 2.00 / 110
    // Not made of the price.
    QCOMPARE(s.shares_outstanding, 10.0);
    QCOMPARE(s.book_value, 25.0);
    QCOMPARE(s.target_mean, 130.0);
    QCOMPARE(s.roe, 0.2);

    // Two steps end where one does.
    const StockInfo t = with_live_quote(with_live_quote(pb_profile(), pb_quote(95)), pb_quote(110, 3000));
    QVERIFY(pb_near(t.enterprise_value, 1300));
    QVERIFY(pb_near(t.ev_to_ebitda, 13));

    // A bank with more cash than market cap and debt (HSBC): market cap 267.58, EV −68.3.
    StockInfo bank = pb_profile();
    bank.market_cap = 267.58;
    bank.enterprise_value = -68.3;
    bank.ev_to_revenue = -1; // revenue 68.3
    bank = with_live_quote(bank, pb_quote(110));
    QVERIFY(pb_near(bank.enterprise_value, -41.542)); // −68.3 + 26.758
    QVERIFY(pb_near(bank.ev_to_revenue, -0.608228));  // −41.542 / 68.3

    // A new high or low of the year shows at once.
    QuoteData q = pb_quote(125);
    q.high = 126;
    q.low = 79;
    const StockInfo r = with_live_quote(pb_profile(), q);
    QCOMPARE(r.week52_high, 126.0);
    QCOMPARE(r.week52_low, 79.0);
}

void TestEquityPriceBasis::profile_keeps_its_own_when_the_quote_does_not_fit() {
    QuoteData other = pb_quote(110);
    other.symbol = QStringLiteral("OTHER");
    QCOMPARE(with_live_quote(pb_profile(), other).current_price, 100.0);
    QCOMPARE(with_live_quote(pb_profile(), pb_quote(0)).market_cap, 1000.0);
    QCOMPARE(with_live_quote(pb_profile(), pb_quote(110, 500)).current_price, 100.0); // an older trade
    QCOMPARE(with_live_quote(pb_profile(), QuoteData{}).current_price, 100.0);
    // The source did not say when: taken as new (a broker's stream).
    QCOMPARE(with_live_quote(pb_profile(), pb_quote(110, 0)).current_price, 110.0);
    // A profile without a price of its own: the quote's price, and nothing to scale by.
    StockInfo bare = pb_profile();
    bare.current_price = 0;
    bare = with_live_quote(bare, pb_quote(110));
    QCOMPARE(bare.current_price, 110.0);
    QCOMPARE(bare.market_cap, 1000.0);
}

void TestEquityPriceBasis::profile_after_a_split() {
    // 2-for-1 and 3-for-2 overnight, and a consolidation: the profile is on the old shares.
    for (double price : {51.0, 66.7, 1000.0}) {
        const StockInfo s = with_live_quote(pb_profile(), pb_quote(price));
        QCOMPARE(s.current_price, price);
        for (double v : {s.market_cap, s.enterprise_value, s.pe_ratio, s.price_to_book, s.book_value,
                         s.shares_outstanding, s.dividend_yield, s.week52_high, s.week52_low, s.target_mean})
            QCOMPARE(v, 0.0); // not known until the next profile
        QCOMPARE(s.roe, 0.2);
    }
    QVERIFY(pb_near(with_live_quote(pb_profile(), pb_quote(135)).market_cap, 1350)); // a big day is still a move
}

void TestEquityPriceBasis::quoted_share_factor() {
    // HSBC in New York: 267.58bn / 78.41 = 3.4126bn receipts, 17.1482bn ordinary shares: 5 each.
    QVERIFY(pb_near(quoted_per_ordinary_share(267.58e9 / 78.41, 17.1482e9), 0.199005));
    // Berkshire B: 1,248.9bn / 587.84 = 2.1246bn B shares, 1,418,900 A shares on the balance sheet.
    QVERIFY(pb_near(quoted_per_ordinary_share(1248.9e9 / 587.84, 1418900), 1497.33));
    // Shell in London (3,836p): 5.5983bn against 5.6991bn, buybacks since June: the same share.
    QCOMPARE(quoted_per_ordinary_share(214.75e9 / 38.36, 5.6991e9), 1.0);
    // Alphabet's two classes together: 12.294bn both ways.
    QCOMPARE(quoted_per_ordinary_share(3.601e12 / 292.91, 12.294e9), 1.0);
    QCOMPARE(quoted_per_ordinary_share(80, 100), 1.0);
    QCOMPARE(quoted_per_ordinary_share(125, 100), 1.0);
    QVERIFY(pb_near(quoted_per_ordinary_share(79, 100), 0.79));
    // One count missing: no factor, never "1".
    for (double bad : {0.0, -5.0, kNan, std::numeric_limits<double>::infinity()}) {
        QVERIFY(std::isnan(quoted_per_ordinary_share(bad, 100)));
        QVERIFY(std::isnan(quoted_per_ordinary_share(100, bad)));
    }
}

void TestEquityPriceBasis::per_quoted_share_figures() {
    // HSBC: common equity 196.8bn over 3.4126bn receipts = 57.67 a receipt; the price of 78.41
    // is 1.36 times that. Per ordinary share it was 11.48, a P/B of 6.8.
    const double f = quoted_per_ordinary_share(267.58e9 / 78.41, 17.1482e9);
    const double book = per_quoted_share(196.8e9, 17.1482e9, f);
    QVERIFY(pb_near(book, 57.6693));
    QVERIFY(pb_near(78.41 / book, 1.35965));
    // TSMC in Taiwan dollars: 6,998bn over 1,805.5bn / 348.11 = 5.18658bn receipts.
    const double tsm = quoted_per_ordinary_share(1805.5e9 / 348.11, 25.9324e9);
    QVERIFY(pb_near(per_quoted_share(6998e9, 25.9324e9, tsm), 1349.25));
    // Berkshire: 761.4bn over 2.1246bn B shares.
    const double brk = quoted_per_ordinary_share(1248.9e9 / 587.84, 1418900);
    QVERIFY(pb_near(per_quoted_share(761.4e9, 1418900, brk), 358.38));
    // An ordinary listing divides by the shares of the accounts themselves.
    QVERIFY(pb_near(per_quoted_share(198.4e9, 5.6991e9, 1.0), 34.8125));
    QVERIFY(per_quoted_share(-50, 10, 1.0) == -5.0); // negative equity is a figure
    QVERIFY(std::isnan(per_quoted_share(100, 10, kNan)));
    QVERIFY(std::isnan(per_quoted_share(100, 0, 1.0)));
    QVERIFY(std::isnan(per_quoted_share(kNan, 10, 1.0)));
}

void TestEquityPriceBasis::price_at_an_ev_multiple() {
    using valuation::price_at_ev_multiple;
    // Price 50, market cap 1000, EV 1500 (net debt 500), 10× EBITDA of 150. At 12× the EV is
    // 1800, the market cap 1300, the price 65 — scaling the price would say 60.
    QVERIFY(pb_near(price_at_ev_multiple(50, 1000, 1500, 10, 12), 65));
    QVERIFY(pb_near(price_at_ev_multiple(50, 1000, 1500, 10, 8), 35)); // 1200 − 500 = 700
    // Net cash 200: 8× EBITDA of 100 → 10× = 1000, plus the cash 1200, price 60 (not 62.50).
    QVERIFY(pb_near(price_at_ev_multiple(50, 1000, 800, 8, 10), 60));
    QVERIFY(pb_near(price_at_ev_multiple(50, 1000, 1500, 10, 10), 50));
    // 900 of debt on 100 of equity: at 8× the 800 do not cover it.
    QCOMPARE(price_at_ev_multiple(50, 100, 1000, 10, 8), 0.0);
    // The price keeps its own unit (pence) next to totals in pounds.
    QVERIFY(pb_near(price_at_ev_multiple(5000, 1000, 1500, 10, 12), 6500));
    QVERIFY(std::isnan(price_at_ev_multiple(50, 1000, 1500, -10, 12))); // a loss at EBITDA level
    QVERIFY(std::isnan(price_at_ev_multiple(50, 1000, 1500, 10, kNan)));
    QVERIFY(std::isnan(price_at_ev_multiple(50, 0, 1500, 10, 12)));
    QVERIFY(std::isnan(price_at_ev_multiple(50, 1000, -68, 10, 12)));
}

void TestEquityPriceBasis::country_premium() {
    using valuation::country_premium_over_rate_pct;
    // On the country's own bond there is nothing to add: the yield pays for the default risk.
    QCOMPARE(country_premium_over_rate_pct("India", "INR"), 0.0);
    QCOMPARE(country_premium_over_rate_pct("United Kingdom", "GBP"), 0.0);
    QCOMPARE(country_premium_over_rate_pct("Czech Republic", "CZK"), 0.0);
    // On a dollar or Bund yield all of it.
    QCOMPARE(country_premium_over_rate_pct("India", "USD"), valuation::country_risk_premium_pct("India"));
    QVERIFY(valuation::country_risk_premium_pct("India") > 0.0);
    QCOMPARE(country_premium_over_rate_pct("Italy", "EUR"), valuation::country_risk_premium_pct("Italy"));
    // On another country's bond the difference: a South African miner that reports in pounds.
    QVERIFY(pb_near(country_premium_over_rate_pct("South Africa", "GBP"),
                    valuation::country_risk_premium_pct("South Africa") -
                        valuation::country_risk_premium_pct("United Kingdom")));
    // Never a discount for a safe country on a risky bond.
    QCOMPARE(country_premium_over_rate_pct("Germany", "BRL"), 0.0);
    QCOMPARE(country_premium_over_rate_pct("United States", "USD"), 0.0);
    // Not on file is not zero.
    QVERIFY(std::isnan(country_premium_over_rate_pct("Czech Republic", "EUR")));
    QVERIFY(std::isnan(country_premium_over_rate_pct("", "USD")));
    // A rate in a currency nobody knows holds nothing.
    QCOMPARE(country_premium_over_rate_pct("Chile", ""), valuation::country_risk_premium_pct("Chile"));
}

void TestEquityPriceBasis::firm_value_needs_net_debt() {
    valuation::DcfInputs in;
    in.fcf = 100;
    in.growth = 0.10;
    in.discount = 0.10;
    in.years = 1;
    in.shares = 10;
    // Year 1: 110, today 100. Terminal value 110 ÷ 0.10 = 1100, today 1000. Together 1100.
    in.net_debt = kNan;
    QVERIFY(pb_near(valuation::dcf(in).per_share, 110)); // levered: the shareholders' already
    in.unlevered = true;
    const auto unknown = valuation::dcf(in);
    QVERIFY(!unknown.ok);
    QVERIFY(!unknown.error.isEmpty());
    in.net_debt = 300;
    in.minority = 100;
    QVERIFY(pb_near(valuation::dcf(in).per_share, 70)); // (1100 − 300 − 100) ÷ 10
    in.net_debt = -200;
    QVERIFY(pb_near(valuation::dcf(in).per_share, 120)); // net cash: (1100 + 200 − 100) ÷ 10
}

void TestEquityPriceBasis::a_brokers_price() {
    const QString sym = QStringLiteral("RELIANCE.NS");
    const qint64 morning = 1'766'980'800; // Monday 29 December 2025, 09:30 in India
    fincept::trading::BrokerQuote bq;
    bq.ltp = 1515;
    bq.close = 1500;
    bq.high = 1520;
    bq.low = 1498;
    bq.timestamp = (morning + 60) * 1000 + 250;
    const QuoteData q = quote_from_broker(sym, bq, {}, morning + 61);
    QCOMPARE(q.symbol, sym);
    QCOMPARE(q.market_time, morning + 60);
    QCOMPARE(q.prev_close, 1500.0);
    QCOMPARE(q.change, 15.0);
    QVERIFY(pb_near(q.change_pct, 1.0));

    // No previous close from the broker: the one on screen does, on the same day only.
    bq.close = 0;
    QuoteData polled;
    polled.symbol = sym;
    polled.prev_close = 1510;
    polled.market_time = morning - 600;
    QCOMPARE(quote_from_broker(sym, bq, polled, morning).change, 5.0);
    polled.market_time = morning - 86400;
    QVERIFY(std::isnan(quote_from_broker(sym, bq, polled, morning).change));
    QVERIFY(std::isnan(quote_from_broker(sym, bq, {}, morning).change_pct));

    // The poll that comes a quarter of an hour behind does not take the price back.
    polled.market_time = morning - 840;
    QVERIFY(is_older_quote(polled, q));
    QVERIFY(!is_older_quote(q, polled));
    polled.market_time = 0; // does not say when: shown
    QVERIFY(!is_older_quote(polled, q));
    polled.symbol = QStringLiteral("TCS.NS");
    polled.market_time = 1;
    QVERIFY(!is_older_quote(polled, q));
}

QTEST_GUILESS_MAIN(TestEquityPriceBasis)
#include "tst_equity_price_basis.moc"
