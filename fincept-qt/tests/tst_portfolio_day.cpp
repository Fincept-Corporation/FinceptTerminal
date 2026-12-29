// PortfolioDay: contributions add up to the book's own day, what cannot be counted is named, and quotes that
// arrive later give the day PortfolioValuation would give with them.

#include "services/portfolio/PortfolioDay.h"
#include "services/portfolio/PortfolioValuation.h"

#include <QHash>
#include <QtTest>

#include <cmath>
#include <optional>

using namespace fincept::portfolio;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs(double(actual) - double(expected)) <= (eps),                                                     \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

HoldingWithQuote holding(const char* symbol, double value, double move, const char* currency = "USD") {
    HoldingWithQuote h;
    h.symbol = QString::fromLatin1(symbol);
    h.name = h.symbol + QStringLiteral(" Inc");
    h.currency = QString::fromLatin1(currency);
    h.priced = h.fx_ok = true;
    h.market_value = value;
    h.day_change_percent = move;
    h.day_change = 1;
    h.day_change_value = value - value / (1 + move / 100);
    h.as_of = QStringLiteral("2026-12-28");
    return h;
}

PortfolioSummary book() {
    PortfolioSummary s;
    s.base_currency = QStringLiteral("USD");
    s.as_of = QStringLiteral("2026-12-28");
    s.holdings = {holding("NVDA", 12'000, -8.1), holding("AAPL", 9'000, 1.2),
                  holding("TLT", 7'000, 0.4),    holding("RELIANCE.NS", 5'000, -0.6, "INR"),
                  holding("GLD", 4'000, 2.5),    holding("KO", 3'000, 0)};
    return s;
}

const qint64 kValued = QDateTime(QDate(2026, 12, 28), QTime(15, 0), QTimeZone::UTC).toSecsSinceEpoch();

using Quotes = QHash<QString, fincept::services::QuoteData>;

void put(Quotes& to, const char* symbol, double price, double change, const char* currency, qint64 fetched,
         const char* day = "2026-12-28") {
    fincept::services::QuoteData q;
    q.symbol = QString::fromLatin1(symbol);
    q.name = q.symbol + QStringLiteral(" Inc");
    q.price = price;
    q.change = change;
    q.change_pct = change / (price - change) * 100;
    q.previous_close = price - change;
    q.currency = QString::fromLatin1(currency);
    q.market_date = QString::fromLatin1(day);
    q.market_time = fetched - 5;
    q.fetched_at = fetched;
    to.insert(q.symbol, q);
}

Quotes quotes_at(qint64 fetched) {
    Quotes out;
    put(out, "NVDA", 182.4, -3.1, "USD", fetched);
    put(out, "VOD.L", 71.3, 0.6, "GBp", fetched);
    put(out, "RELIANCE.NS", 1288, 9.5, "INR", fetched, "2026-12-24");
    put(out, "7203.T", 2950, 12, "JPY", fetched);
    put(out, "SAP.DE", 241.2, -0.8, "EUR", fetched);
    return out;
}

/// The book as PortfolioService values it: pence, a currency without a rate, a holding without a quote.
PortfolioSummary valued(const Quotes& quotes) {
    ValuationInputs in;
    in.portfolio.id = QStringLiteral("p");
    in.portfolio.currency = QStringLiteral("USD");
    const QVector<QPair<QString, double>> held{{QStringLiteral("NVDA"), 100},        {QStringLiteral("VOD.L"), 4000},
                                               {QStringLiteral("RELIANCE.NS"), 300}, {QStringLiteral("7203.T"), 500},
                                               {QStringLiteral("SAP.DE"), 40},       {QStringLiteral("LATE"), 10}};
    for (const auto& [symbol, quantity] : held) {
        PortfolioAsset a;
        a.symbol = symbol;
        a.quantity = quantity;
        a.avg_buy_price = 50;
        in.assets.append(a);
    }
    in.quotes = quotes;
    in.spot_fx = [](const QString& ccy) -> std::optional<double> {
        const QHash<QString, double> rates{
            {QStringLiteral("GBP"), 1.27}, {QStringLiteral("INR"), 0.0119}, {QStringLiteral("EUR"), 1.08}};
        const auto it = rates.constFind(ccy);
        return it == rates.constEnd() ? std::nullopt : std::optional<double>(*it);
    };
    PortfolioSummary s = value_portfolio(in);
    s.last_updated = QStringLiteral("2026-12-28T15:00:00Z");
    return s;
}

QStringList symbols(const BookDay& d) {
    QStringList out;
    for (const DayMover& m : d.movers)
        out << m.symbol;
    return out;
}

void same_day(const BookDay& got, const BookDay& want) {
    QCOMPARE(symbols(got), symbols(want));
    for (qsizetype i = 0; i < want.movers.size(); ++i) {
        QCOMPARE(got.movers.at(i).points, want.movers.at(i).points);
        QCOMPARE(got.movers.at(i).amount, want.movers.at(i).amount);
        QCOMPARE(got.movers.at(i).move, want.movers.at(i).move);
        QCOMPARE(got.movers.at(i).share, want.movers.at(i).share);
    }
    QCOMPARE(got.points, want.points);
    QCOMPARE(got.amount, want.amount);
    QCOMPARE(got.unpriced, want.unpriced);
    QCOMPARE(got.no_rate, want.no_rate);
    QCOMPARE(got.earlier, want.earlier);
    QCOMPARE(got.foreign, want.foreign);
}

} // namespace

class TstPortfolioDay : public QObject {
    Q_OBJECT
  private slots:
    void contributions_against_reference() {
        const BookDay d = book_day(book(), 10);
        QVERIFY(d.valid());
        QCOMPARE(symbols(d),
                 (QStringList{QStringLiteral("AAPL"), QStringLiteral("GLD"), QStringLiteral("TLT"),
                              QStringLiteral("KO"), QStringLiteral("RELIANCE.NS"), QStringLiteral("NVDA")}));
        NEAR(d.movers.first().points, 0.2612105783, 1e-9);
        NEAR(d.movers.last().points, -2.5887986363, 1e-9);
        NEAR(d.movers.last().share, 31.960476991442704, 1e-9);
        QCOMPARE(d.movers.last().move, -8.1);
        NEAR(d.points, -2.094405482880505, 1e-9);
        NEAR(d.amount, -855.6836790421748, 1e-6);
        double sum = 0;
        for (const DayMover& m : d.movers)
            sum += m.points;
        NEAR(sum, d.points, 1e-12);
        QCOMPARE(d.up, 3);
        QCOMPARE(d.down, 2);
        QCOMPARE(d.flat, 1);
        QCOMPARE(d.largest, QStringLiteral("NVDA"));
        NEAR(d.carried, 80.1253294695946, 1e-9);
        QCOMPARE(d.others, 0);
        QVERIFY(d.foreign);
        QCOMPARE(d.earlier, 0);
    }

    void the_small_ones_together() {
        const BookDay d = book_day(book(), 3); // two holdings and a line for the others
        QCOMPARE(symbols(d), (QStringList{QStringLiteral("AAPL"), QStringLiteral("NVDA")}));
        QCOMPARE(d.others, 4);
        NEAR(d.others_points, 0.23318257516921706, 1e-9);
        double sum = d.others_points;
        for (const DayMover& m : d.movers)
            sum += m.points;
        NEAR(sum, d.points, 1e-12);
        QCOMPARE(d.up + d.down + d.flat, 6); // counted over all
        QCOMPARE(book_day(book(), 6).others, 0);
        QCOMPARE(book_day(book(), 5).others, 2); // "others" of one would only hide its name
        QCOMPARE(book_day(book(), -4).movers.size(), 1);
    }

    void what_is_left_out_is_named() {
        PortfolioSummary s = book();
        HoldingWithQuote no_quote;
        no_quote.symbol = QStringLiteral("DEAD");
        s.holdings.append(no_quote);
        HoldingWithQuote no_rate = holding("7203.T", 0, 1, "JPY");
        no_rate.fx_ok = false;
        no_rate.market_value = no_rate.day_change_value = kAbsent;
        s.holdings.append(no_rate);
        s.holdings[1].as_of = QStringLiteral("2026-12-24");
        const BookDay d = book_day(s, 10);
        QCOMPARE(d.unpriced, QStringList{QStringLiteral("DEAD")});
        QCOMPARE(d.no_rate, QStringList{QStringLiteral("7203.T (JPY)")});
        QCOMPARE(d.earlier, 1);
        NEAR(d.points, -2.094405482880505, 1e-9); // the others are what they were
    }

    void later_quotes_give_the_day_of_a_new_valuation() {
        const PortfolioSummary first = valued(quotes_at(kValued - 20));
        same_day(book_day(with_quotes(first, {}), 20), book_day(first, 20));

        Quotes later;
        put(later, "NVDA", 190, 4.5, "USD", kValued + 30);
        put(later, "VOD.L", 69.9, -0.8, "GBp", kValued + 31);
        put(later, "RELIANCE.NS", 1301.5, 13.5, "INR", kValued + 32); // its next session
        put(later, "7203.T", 2962, 24, "JPY", kValued + 33);
        put(later, "SAP.DE", 239, -3, "EUR", kValued + 34);
        put(later, "LATE", 12, 0.5, "USD", kValued + 35); // had no quote before
        const BookDay want = book_day(valued(later), 20);
        QCOMPARE(want.movers.size(), 5);
        QCOMPARE(want.no_rate, QStringList{QStringLiteral("7203.T (JPY)")});
        same_day(book_day(with_quotes(first, later), 20), want);
        QCOMPARE(book_day(first, 20).earlier, 1);
        QCOMPARE(want.earlier, 0);
        QCOMPARE(with_quotes(first, later).total_cost_basis, first.total_cost_basis);

        // Only some of them have moved on.
        Quotes some = quotes_at(kValued - 20);
        some.insert(QStringLiteral("VOD.L"), later.value(QStringLiteral("VOD.L")));
        same_day(book_day(with_quotes(first, {{QStringLiteral("VOD.L"), later.value(QStringLiteral("VOD.L"))}}), 20),
                 book_day(valued(some), 20));
    }

    void a_quote_that_is_not_newer_changes_nothing() {
        const PortfolioSummary s = valued(quotes_at(kValued - 20));
        const BookDay want = book_day(s, 20);
        Quotes q;
        put(q, "NVDA", 150, -35, "USD", kValued - 600); // the hub's last one from before the valuation
        same_day(book_day(with_quotes(s, q), 20), want);
        put(q, "NVDA", 150, -35, "USD", kValued + 60, "2026-12-24"); // fetched later, of an earlier session
        same_day(book_day(with_quotes(s, q), 20), want);
        put(q, "NVDA", 0, 0, "USD", kValued + 60); // no price
        same_day(book_day(with_quotes(s, q), 20), want);
        put(q, "NVDA", kAbsent, kAbsent, "USD", kValued + 60);
        same_day(book_day(with_quotes(s, q), 20), want);
        put(q, "OTHER", 10, 1, "USD", kValued + 60); // not held
        same_day(book_day(with_quotes(s, q), 20), want);
    }

    void a_brokers_price_gives_way_to_a_later_trade_only() {
        PortfolioSummary s = valued(quotes_at(kValued - 20));
        s.holdings[0].as_of.clear(); // brokers send no session date
        const BookDay want = book_day(s, 20);
        Quotes q;
        put(q, "NVDA", 181, -4.5, "USD", kValued + 60);
        q[QStringLiteral("NVDA")].market_time = kValued - 840; // fetched later, but a quarter of an hour delayed
        same_day(book_day(with_quotes(s, q), 20), want);
        q[QStringLiteral("NVDA")].market_time = kValued + 10;
        QCOMPARE(with_quotes(s, q).holdings.at(0).day_change, -4.5);
    }

    void the_quotes_own_currency_counts() {
        const PortfolioSummary s = valued(quotes_at(kValued - 20));
        QCOMPARE(book_day(s, 20).unpriced, QStringList{QStringLiteral("LATE")});
        Quotes q;
        put(q, "LATE", 12, 0.5, "EUR", kValued + 60); // the symbol looked American; another holding has the rate
        const HoldingWithQuote euro = with_quotes(s, q).holdings.at(5);
        QCOMPARE(euro.day_change_value, 10 * 0.5 * 1.08);
        QCOMPARE(euro.market_value, 10 * 12 * 1.08);
        put(q, "LATE", 12, 0.5, "CHF", kValued + 60); // no rate for this one: named, never taken 1:1
        const BookDay d = book_day(with_quotes(s, q), 20);
        QVERIFY(d.unpriced.isEmpty());
        QCOMPARE(d.no_rate, (QStringList{QStringLiteral("7203.T (JPY)"), QStringLiteral("LATE (CHF)")}));
    }

    void nothing_to_say() {
        QVERIFY(!book_day(PortfolioSummary{}, 5).valid());
        PortfolioSummary s = book();
        for (HoldingWithQuote& h : s.holdings)
            h.priced = false;
        const BookDay d = book_day(s, 5);
        QVERIFY(!d.valid() && d.movers.isEmpty());
        QCOMPARE(d.unpriced.size(), 6);
        // A day without any movement has no largest mover.
        s = book();
        for (HoldingWithQuote& h : s.holdings)
            h.day_change_value = 0;
        const BookDay still = book_day(s, 5);
        QCOMPARE(still.points, 0.0);
        QVERIFY(still.largest.isEmpty() && std::isnan(still.carried));
        QCOMPARE(still.flat, 6);
        // One holding is all of it.
        s.holdings = {holding("ONE", 110, 10)};
        const BookDay one = book_day(s, 5);
        NEAR(one.points, 10, 1e-12);
        NEAR(one.carried, 100, 1e-12);
        // More sold short than held: no value the parts could be measured against.
        s.holdings = {holding("LONG", 100, 1), holding("SHORT", -500, 1)};
        QVERIFY(!book_day(s, 5).valid());
    }
};

QTEST_APPLESS_MAIN(TstPortfolioDay)
#include "tst_portfolio_day.moc"
