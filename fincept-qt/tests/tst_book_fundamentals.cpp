// BookFundamentals: looking through the holdings to the companies, against figures worked out by hand,
// and the units of a real London row (price in pence, loss per share in pounds).

#include "services/portfolio/BookFundamentals.h"

#include <QSet>
#include <QtTest>

#include <cmath>
#include <random>

using namespace fincept::portfolio;
using fincept::services::InfoData;
using Kind = FundamentalFact::Kind;
using Owned = OwnedHolding::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

/// A row as the batched fundamentals deliver it: what was not reported is NaN, not zero.
InfoData row(const char* type) {
    InfoData i;
    i.quote_type = QString::fromLatin1(type);
    i.currency = QStringLiteral("USD");
    i.pe_ratio = i.forward_pe = i.price_to_book = i.dividend_yield = i.avg_volume = kNan;
    i.profit_margin = i.debt_to_equity = i.roe = i.current_ratio = kNan;
    return i;
}

struct Sample {
    QVector<HoldingWithQuote> holdings;
    QHash<QString, InfoData> info;
    void add(const char* symbol, double value, double price, const InfoData& i) {
        HoldingWithQuote h;
        h.symbol = QString::fromLatin1(symbol);
        h.market_value = h.market_value_local = value;
        h.current_price = price;
        h.quantity = value / price;
        holdings.append(h);
        info.insert(h.symbol, i);
    }
    BookFundamentals book() const { return book_fundamentals(holdings, info); }
};

/// 40 % a profitable company, 30 % one that loses money, 20 % a fund, 10 % a coin.
Sample mixed() {
    Sample s;
    InfoData a = row("EQUITY");
    a.pe_ratio = 25;
    a.forward_pe = 20;
    a.price_to_sales = 5;
    a.price_to_book = 8;
    a.dividend_yield = 0.005;
    a.profit_margin = 0.20;
    a.revenue_growth = 0.10;
    a.earnings_growth = 0.15;
    a.debt_to_equity = 250;
    a.target_mean_price = 110;
    a.avg_volume = 1'000;
    s.add("A", 4'000, 100, a);
    InfoData b = row("EQUITY");
    b.forward_pe = -40;
    b.price_to_sales = 2;
    b.price_to_book = 3;
    b.profit_margin = -0.10;
    b.revenue_growth = -0.05;
    b.debt_to_equity = 30;
    b.target_mean_price = 45;
    b.avg_volume = 100;
    s.add("B", 3'000, 50, b);
    InfoData c = row("ETF");
    c.pe_ratio = 20;
    c.dividend_yield = 0.015;
    c.avg_volume = 1e6;
    s.add("C", 2'000, 200, c);
    InfoData d = row("CRYPTOCURRENCY");
    d.pe_ratio = 3; // nonsense for a coin
    d.avg_volume = 4e10;
    s.add("D", 1'000, 100'000, d);
    return s;
}

const FundamentalFact* find(const QVector<FundamentalFact>& facts, Kind kind) {
    for (const FundamentalFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

/// `n` equal companies, each changed by `edit`.
template <class Edit>
BookFundamentals equal(int n, Edit edit) {
    Sample s;
    for (int k = 0; k < n; ++k) {
        InfoData i = row("EQUITY");
        i.pe_ratio = 20;
        i.price_to_sales = 2;
        i.profit_margin = 0.1;
        i.dividend_yield = 0.01;
        i.revenue_growth = 0.05;
        i.debt_to_equity = 50;
        i.avg_volume = 1e6;
        edit(k, i);
        s.add(qPrintable(QStringLiteral("S%1").arg(k)), 1'000, 10, i);
    }
    return s.book();
}

} // namespace

class TstBookFundamentals : public QObject {
    Q_OBJECT
  private slots:
    void the_whole_book() {
        const BookFundamentals b = mixed().book();
        QCOMPARE(b.holdings.size(), 4);
        NEAR(b.companies, 0.7, 1e-12);
        NEAR(b.funds, 0.2, 1e-12);
        NEAR(b.other, 0.1, 1e-12);
        NEAR(b.unknown, 0, 0);
        // 0.4 / 25 − 0.3 × (0.10 / 2) + 0.2 / 20 = 0.016 − 0.015 + 0.010 on 90 % of the money.
        NEAR(b.earnings.value, 0.011 / 0.9, 1e-12);
        NEAR(b.earnings.coverage, 0.9, 1e-12);
        QCOMPARE(b.earnings.holdings, 3);
        NEAR(b.price_to_earnings(), 0.9 / 0.011, 1e-9);
        NEAR(b.next_earnings.value, (0.4 / 20 - 0.3 / 40) / 0.7, 1e-12);
        NEAR(b.next_price_to_earnings(), 56, 1e-9);
        // The two that report both: 0.0125 after 0.001.
        NEAR(b.expected_growth.value, 11.5, 1e-9);
        NEAR(b.expected_growth.coverage, 0.7, 1e-12);
        NEAR(b.sales.value, (0.4 / 5 + 0.3 / 2) / 0.7, 1e-12);
        NEAR(b.book.value, (0.4 / 8 + 0.3 / 3) / 0.7, 1e-12);
        NEAR(b.dividends.value, (0.4 * 0.005 + 0.2 * 0.015) / 0.9, 1e-12); // B pays none, D has none
        NEAR(b.margin.value, 0.001 / 0.23, 1e-12);
        NEAR(b.payout.value, 0.005 / 0.011, 1e-9);
        NEAR(b.target_gap.value, (0.4 * 0.10 - 0.3 * 0.10) / 0.7, 1e-12);
    }

    void how_long_it_takes_to_sell() {
        const BookFundamentals b = mixed().book();
        // A: 40 shares of 200 a day; B: 60 of 20; the coin is counted in money.
        NEAR(b.holdings[0].days_to_sell, 0.2, 1e-12);
        NEAR(b.holdings[1].days_to_sell, 3, 1e-12);
        NEAR(b.holdings[3].days_to_sell, 1'000 / 8e9, 1e-18);
        QCOMPARE(b.slowest, QStringLiteral("B"));
        NEAR(b.slowest_days, 3, 1e-12);
        NEAR(b.sold_in_a_day, 0.7 + 0.3 / 3, 1e-12);
    }

    void a_loss_in_pence_and_pounds() {
        // Vodafone in November 2026: 116.95 p, 22 p lost per share reported as 0.22 pounds.
        InfoData v = row("EQUITY");
        v.currency = QStringLiteral("GBp");
        v.forward_pe = 11.714355;
        v.price_to_sales = 0.7608;
        v.price_to_book = 0.6417;
        v.profit_margin = -0.14085;
        v.trailing_eps = -0.22;
        v.target_mean_price = 122.45576;
        Sample s;
        s.add("VOD.L", 1'000, 116.95, v);
        NEAR(s.book().earnings.value, -0.14085 / 0.7608, 1e-12);
        QVERIFY(std::isnan(s.book().price_to_earnings()));
        QVERIFY(std::isnan(s.book().expected_growth.value)); // from a loss there is no growth rate
        NEAR(s.book().target_gap.value, 122.45576 / 116.95 - 1, 1e-12);
        const double by_sales = s.book().earnings.value;
        s.info["VOD.L"].price_to_sales = kNan;
        NEAR(s.book().earnings.value, -22 / 116.95, 1e-12);
        NEAR(s.book().earnings.value, by_sales, 0.005); // the two ways agree
    }

    void mistakes_in_the_data_are_not_figures() {
        InfoData i = row("EQUITY");
        i.pe_ratio = 0.087; // off by a hundred
        i.price_to_book = -4;
        i.price_to_sales = 0;
        i.dividend_yield = 3.4;
        i.target_mean_price = 5'000;
        Sample s;
        s.add("X", 1'000, 50, i);
        const BookFundamentals b = s.book();
        QCOMPARE(b.earnings.holdings, 0);
        QVERIFY(std::isnan(b.earnings.value));
        QCOMPARE(b.book.holdings, 0);
        QCOMPARE(b.sales.holdings, 0);
        QCOMPARE(b.dividends.holdings, 0);
        QCOMPARE(b.target_gap.holdings, 0);
    }

    void nothing_reported_yet() {
        Sample s = mixed();
        s.info.clear();
        const BookFundamentals b = s.book();
        QCOMPARE(b.holdings.size(), 4);
        NEAR(b.unknown, 1, 1e-12);
        QVERIFY(std::isnan(b.earnings.value) && std::isnan(b.sold_in_a_day));
        const QVector<FundamentalFact> f = fundamental_facts(b);
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::LittleKnown);
        NEAR(f.first().a, 1, 1e-12);
        QVERIFY(fundamental_facts({}).isEmpty());
        QVERIFY(book_fundamentals({}, {}).holdings.isEmpty());
    }

    void holdings_without_a_value_do_not_count() {
        Sample s = mixed();
        s.holdings[1].market_value = kNan;
        s.holdings[3].market_value = 0;
        const BookFundamentals b = s.book();
        QCOMPARE(b.holdings.size(), 2);
        NEAR(b.holdings[0].weight, 2.0 / 3, 1e-12);
        s.holdings[0].market_value = s.holdings[2].market_value = -5;
        QVERIFY(s.book().holdings.isEmpty());
    }

    void how_the_money_is_spread() {
        // Sales growth of 1, 2, 3 and 4 % with 10, 20, 30 and 40 % of the money.
        Sample s;
        for (int k = 1; k <= 4; ++k) {
            InfoData i = row("EQUITY");
            i.revenue_growth = 0.01 * k;
            s.add(qPrintable(QStringLiteral("S%1").arg(k)), 1'000.0 * k, 10, i);
        }
        const MoneySpread m = s.book().sales_growth;
        NEAR(m.low, 0.015, 1e-12); // on the border of the first two
        NEAR(m.q1, 0.02, 1e-12);
        NEAR(m.median, 0.03, 1e-12);
        NEAR(m.q3, 0.04, 1e-12);
        NEAR(m.high, 0.04, 1e-12);
        NEAR(m.coverage, 1, 1e-12);
        QCOMPARE(m.holdings, 4);
        QVERIFY(std::isnan(s.book().debt.median));
    }

    void where_the_earnings_come_from() {
        const QVector<EarningsPart> p = earnings_parts(mixed().book());
        QCOMPARE(p.size(), 3);
        QCOMPARE(p[0].symbol, QStringLiteral("A"));
        NEAR(p[0].share, 0.016 / 0.011, 1e-9);
        NEAR(p[0].weight, 0.4 / 0.9, 1e-12);
        QCOMPARE(p[2].symbol, QStringLiteral("B"));
        NEAR(p[2].share, -0.015 / 0.011, 1e-9);
        Sample s = mixed();
        s.info["A"].pe_ratio = 100; // now the losses are larger than the profits
        QVERIFY(earnings_parts(s.book()).isEmpty());
        QVERIFY(find(fundamental_facts(s.book()), Kind::TogetherLose));
        QVERIFY(!find(fundamental_facts(s.book()), Kind::LossMakers)); // said already
    }

    // ── What is worth saying ─────────────────────────────────────────────────

    void the_facts_of_the_mixed_book() {
        const QVector<FundamentalFact> f = fundamental_facts(mixed().book());
        QCOMPARE(f.first().kind, Kind::Price);
        NEAR(f.first().b, 1.1 / 0.9, 1e-9);
        const FundamentalFact* loss = find(f, Kind::LossMakers);
        QVERIFY(loss);
        NEAR(loss->a, 0.3, 1e-12);
        QCOMPARE(loss->n, 1);
        QCOMPARE(loss->name, QStringLiteral("B"));
        QVERIFY(!find(f, Kind::SalesShrink) && !find(f, Kind::SalesGrow)); // two companies have no middle
        const FundamentalFact* debt = find(f, Kind::Indebted);
        QVERIFY(debt);
        NEAR(debt->a, 4.0 / 7, 1e-12);
        QCOMPARE(debt->name, QStringLiteral("A"));
        QVERIFY(!find(f, Kind::SlowToSell) && !find(f, Kind::QuickToSell)); // three days: neither
        QVERIFY(!find(f, Kind::LittleKnown) && !find(f, Kind::Payout));
    }

    void sales_that_grow_or_shrink() {
        const auto book = [](int shrinking) {
            return equal(5, [shrinking](int k, InfoData& i) { i.revenue_growth = k < shrinking ? -0.02 : 0.01 * k; });
        };
        const QVector<FundamentalFact> grow = fundamental_facts(book(1)); // −2, 1, 2, 3, 4 %
        QVERIFY(find(grow, Kind::SalesGrow));
        NEAR(find(grow, Kind::SalesGrow)->a, 0.02, 1e-12);
        NEAR(find(grow, Kind::SalesGrow)->b, 0.2, 1e-12);
        const QVector<FundamentalFact> shrink = fundamental_facts(book(2));
        QVERIFY(find(shrink, Kind::SalesShrink) && !find(shrink, Kind::SalesGrow));
        NEAR(find(shrink, Kind::SalesShrink)->b, 0.4, 1e-12);
    }

    void few_companies_can_earn_most() {
        // Ten equal holdings, two of them at five times the earnings yield: 10 of 18 parts from 20 %.
        const BookFundamentals b = equal(10, [](int k, InfoData& i) { i.pe_ratio = k < 2 ? 10 : 50; });
        const QVector<FundamentalFact> said = fundamental_facts(b);
        const FundamentalFact* f = find(said, Kind::FewEarners);
        QVERIFY(f);
        QCOMPARE(f->n, 2);
        QCOMPARE(f->name, QStringLiteral("S0, S1"));
        NEAR(f->a, 0.2, 1e-12);
        NEAR(f->b, 10.0 / 18, 1e-12);
        const BookFundamentals even = equal(10, [](int, InfoData&) {});
        QVERIFY(!find(fundamental_facts(even), Kind::FewEarners));
    }

    void paying_out_more_than_is_earned() {
        const BookFundamentals b = equal(5, [](int, InfoData& i) { i.dividend_yield = 0.06; });
        NEAR(find(fundamental_facts(b), Kind::Payout)->a, 1.2, 1e-9);
        // With losses there is nothing to pay out of: no quotient, no statement.
        const BookFundamentals none = equal(5, [](int, InfoData& i) {
            i.pe_ratio = kNan;
            i.profit_margin = -0.1;
        });
        QVERIFY(std::isnan(none.payout.value));
        QVERIFY(!find(fundamental_facts(none), Kind::Payout));
    }

    void slow_and_quick_to_sell() {
        const auto book = [](double volume) {
            return equal(5, [volume](int k, InfoData& i) { i.avg_volume = k == 3 ? volume : 1e6; });
        };
        const QVector<FundamentalFact> slow = fundamental_facts(book(25)); // 100 shares, 5 a day
        const FundamentalFact* s = find(slow, Kind::SlowToSell);
        QVERIFY(s);
        QCOMPARE(s->name, QStringLiteral("S3"));
        NEAR(s->a, 20, 1e-9);
        NEAR(s->b, 0.8 + 0.2 / 20, 1e-9);
        QVERIFY(find(fundamental_facts(book(1e6)), Kind::QuickToSell));
    }

    void a_thin_sample_is_not_spoken_of() {
        // One of five reports sales growth, debt and a target: 20 % of the money.
        const BookFundamentals b = equal(5, [](int k, InfoData& i) {
            if (k == 0) {
                i.target_mean_price = 20;
                return;
            }
            i.revenue_growth = i.debt_to_equity = i.pe_ratio = i.price_to_sales = kNan;
        });
        const QVector<FundamentalFact> f = fundamental_facts(b);
        QVERIFY(!find(f, Kind::Price) && !find(f, Kind::SalesGrow) && !find(f, Kind::Targets));
        NEAR(find(f, Kind::LittleKnown)->a, 0.8, 1e-9);
    }

    void any_book_gives_sound_facts() {
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> u(0, 1);
        const char* types[] = {"EQUITY", "EQUITY", "EQUITY", "ETF", "CRYPTOCURRENCY", ""};
        for (int run = 0; run < 400; ++run) {
            Sample s;
            const int n = static_cast<int>(12 * u(rng));
            for (int k = 0; k < n; ++k) {
                InfoData i = row(types[rng() % 6]);
                const auto maybe = [&](double v) { return u(rng) < 0.7 ? v : kNan; };
                i.pe_ratio = maybe(200 * u(rng) - 20);
                i.forward_pe = maybe(200 * u(rng) - 40);
                i.price_to_sales = maybe(20 * u(rng));
                i.price_to_book = maybe(20 * u(rng));
                i.profit_margin = maybe(2 * u(rng) - 1);
                i.dividend_yield = maybe(0.1 * u(rng));
                i.revenue_growth = maybe(3 * u(rng) - 1);
                i.debt_to_equity = maybe(500 * u(rng));
                i.target_mean_price = maybe(100 * u(rng));
                i.avg_volume = maybe(1e4 * u(rng));
                s.add(qPrintable(QStringLiteral("S%1").arg(k)), 1'000 * u(rng), 1 + 99 * u(rng), i);
            }
            const BookFundamentals b = s.book();
            if (!b.holdings.isEmpty())
                NEAR(b.companies + b.funds + b.other + b.unknown, 1, 1e-9);
            for (const BookFigure* f : {&b.earnings, &b.sales, &b.dividends, &b.margin, &b.payout, &b.target_gap})
                QVERIFY(f->coverage >= 0 && f->coverage <= 1 + 1e-9);
            const MoneySpread& m = b.sales_growth;
            if (m.holdings > 0)
                QVERIFY(m.low <= m.q1 && m.q1 <= m.median && m.median <= m.q3 && m.q3 <= m.high);
            double last = std::numeric_limits<double>::infinity();
            QSet<int> seen;
            const QVector<FundamentalFact> facts = fundamental_facts(b);
            for (const FundamentalFact& f : facts) {
                QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                last = f.weight;
                QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                seen.insert(static_cast<int>(f.kind));
            }
            QVERIFY(
                !(seen.contains(static_cast<int>(Kind::Price)) && seen.contains(static_cast<int>(Kind::TogetherLose))));
        }
    }
};

QTEST_APPLESS_MAIN(TstBookFundamentals)
#include "tst_book_fundamentals.moc"
