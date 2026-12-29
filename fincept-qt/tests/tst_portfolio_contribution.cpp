// Unit tests for src/services/portfolio/PortfolioContribution.h: what a holding added over a period, with
// every fee, tax and dividend counted once.

#include "services/portfolio/PortfolioContribution.h"

#include <QtTest>

#include <cmath>

using namespace fincept::portfolio;

namespace {

int tpc_seq = 0;

Transaction tpc_row(const char* date, const char* type, const char* symbol, double quantity, double price,
                    double fees = 0, double taxes = 0, const char* currency = "USD", double fx = 1) {
    Transaction t;
    t.id = QStringLiteral("t%1").arg(++tpc_seq);
    t.transaction_date = QString::fromLatin1(date);
    t.transaction_type = QString::fromLatin1(type);
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = quantity;
    t.price = price;
    t.fees = fees;
    t.taxes = taxes;
    t.currency = QString::fromLatin1(currency);
    t.fx_rate = fx;
    t.created_at = QStringLiteral("%1").arg(tpc_seq, 6, 10, QLatin1Char('0'));
    return t;
}

LedgerOptions tpc_options() {
    LedgerOptions o;
    o.base_currency = QStringLiteral("USD");
    o.as_of = QDate(2026, 12, 28);
    o.instrument_currency = [](const QString&) { return QStringLiteral("USD"); };
    return o;
}

PeriodContribution tpc_contribution(const QVector<Transaction>& ledger, const QDate& start) {
    return period_contribution(
        ledger, replay_ledger(ledger, tpc_options()), start, QDate(2026, 12, 28),
        [](double amount, const Transaction& t) { return t.fx_rate > 0 ? amount * t.fx_rate : kAbsent; });
}

const QDate kTpcStart(2025, 12, 31);

} // namespace

class TstPortfolioContribution : public QObject {
    Q_OBJECT

  private slots:
    // Bought 10 at 100 with a fee of 5, sold at 120 with a fee of 6. Cash out 1,005, cash in 1,194: 189 earned.
    void a_round_trip_books_its_cash_result() {
        const PeriodContribution c = tpc_contribution(
            {tpc_row("2026-02-02", "BUY", "AAA", 10, 100, 5), tpc_row("2026-05-04", "SELL", "AAA", 10, 120, 6)},
            kTpcStart);
        const ContributionLine l = c.lines.value(QStringLiteral("AAA"));
        QCOMPARE(l.realised, 189.0);
        QCOMPARE(l.booked(), 189.0);
        QCOMPARE(l.charges, 0.0);
        QCOMPARE(l.trade_costs, 11.0);
        QCOMPARE(c.fees, 11.0); // the period's total still names them
        QCOMPARE(c.realised, 189.0);
    }

    // Money in and out of a whole year, by hand: -1,005 +1,194 +(20 - 3) -12 -4 +(9 - 1) = 198.
    void the_bookings_add_up_to_the_cash() {
        const QVector<Transaction> ledger = {
            tpc_row("2026-02-02", "BUY", "AAA", 10, 100, 5),  tpc_row("2026-03-02", "DIVIDEND", "aaa ", 10, 2, 0, 3),
            tpc_row("2026-05-04", "SELL", "AAA", 10, 120, 6), tpc_row("2026-06-01", "FEE", "", 12, 1),
            tpc_row("2026-06-01", "TAX", "", -4, 0),          tpc_row("2026-07-01", "INTEREST", "", 9, 1, 0, 1),
            tpc_row("2026-07-02", "DEPOSIT", "", 5000, 1)};
        const PeriodContribution c = tpc_contribution(ledger, kTpcStart);
        double booked = 0;
        for (const ContributionLine& l : c.lines)
            booked += l.booked();
        QCOMPARE(booked, 198.0);
        QCOMPARE(c.lines.size(), 2);
        const ContributionLine a = c.lines.value(QStringLiteral("AAA")), account = c.lines.value(QString());
        QCOMPARE(a.income, 17.0);
        QCOMPARE(a.booked(), 206.0);
        QCOMPARE(account.income, 8.0);
        QCOMPARE(account.charges, 16.0);
        QCOMPARE(c.income, 25.0);
        QCOMPARE(c.fees, 5.0 + 6 + 12);
        QCOMPARE(c.taxes, 3.0 + 4 + 1);
        QCOMPARE(c.unknown_fx_rows, 0);
    }

    void only_rows_of_the_period_count() {
        const QVector<Transaction> ledger = {tpc_row("2025-03-03", "BUY", "AAA", 10, 100, 5),
                                             tpc_row("2025-12-31", "DIVIDEND", "AAA", 10, 2),
                                             tpc_row("2026-01-02", "DIVIDEND", "AAA", 10, 3)};
        const PeriodContribution c = tpc_contribution(ledger, kTpcStart);
        QCOMPARE(c.income, 30.0);
        QCOMPARE(c.fees, 0.0);
    }

    void a_row_without_a_rate_is_left_out_and_counted() {
        const PeriodContribution c = tpc_contribution({tpc_row("2026-02-02", "BUY", "AAA", 10, 100, 0, 0, "EUR", 0),
                                                       tpc_row("2026-03-02", "DIVIDEND", "AAA", 10, 2, 0, 0, "EUR", 0),
                                                       tpc_row("2026-05-04", "SELL", "AAA", 4, 120, 0, 0, "EUR", 1.1)},
                                                      kTpcStart);
        const ContributionLine l = c.lines.value(QStringLiteral("AAA"));
        QVERIFY(l.unknown_fx);
        QCOMPARE(l.realised, 0.0);
        QCOMPARE(c.income, 0.0);
        QCOMPARE(c.unknown_fx_rows,
                 2); // the sale's gain and the dividend; a purchase without fees has nothing to convert
    }

    // 10 units went from 100 to 103 and paid 2 each: 30 of price move and 20 of income make 50, not 70.
    void a_dividend_counts_once() {
        const QVector<Transaction> ledger = {tpc_row("2025-03-03", "BUY", "AAA", 10, 90),
                                             tpc_row("2026-03-02", "DIVIDEND", "AAA", 10, 2)};
        const auto lots = replay_ledger(ledger, tpc_options()).positions.value(QStringLiteral("AAA")).lots;
        const double move = period_unrealised(1030, 10, &lots, kTpcStart, 0.03);
        QVERIFY(std::abs(move - 30.0) < 1e-9);
        QVERIFY(std::abs(move + tpc_contribution(ledger, kTpcStart).lines.value(QStringLiteral("AAA")).booked() -
                         50.0) < 1e-9);
    }

    // 10 units held at the start (100 -> 110) and 5 bought since at 105 with a fee of 2: 100 + (550 - 527).
    void lots_bought_since_count_from_their_cost() {
        const QVector<Transaction> ledger = {tpc_row("2025-03-03", "BUY", "AAA", 10, 90),
                                             tpc_row("2026-04-01", "BUY", "AAA", 5, 105, 2)};
        const auto lots = replay_ledger(ledger, tpc_options()).positions.value(QStringLiteral("AAA")).lots;
        QVERIFY(std::abs(period_unrealised(1650, 15, &lots, kTpcStart, 0.10) - 123.0) < 1e-9);
        // A ledger that does not explain the holding: all of it counts as held from the start.
        QVERIFY(std::abs(period_unrealised(1650, 15, nullptr, kTpcStart, 0.10) - 150.0) < 1e-9);
    }

    void what_is_not_known_is_absent() {
        LedgerOptions o = tpc_options();
        QVector<Transaction> ledger = {tpc_row("2025-03-03", "BUY", "AAA", 10, 90),
                                       tpc_row("2026-04-01", "BUY", "AAA", 5, 20)};
        o.undated_lots = {ledger.at(1).id}; // taken over in April, bought years ago
        LedgerResult replay = replay_ledger(ledger, o);
        QVERIFY(
            std::isnan(period_unrealised(1650, 15, &replay.positions[QStringLiteral("AAA")].lots, kTpcStart, 0.10)));
        // The same position already in the book at the start of the period is no problem.
        QVERIFY(std::abs(period_unrealised(1650, 15, &replay.positions[QStringLiteral("AAA")].lots, QDate(2026, 4, 1),
                                           0.10) -
                         150.0) < 1e-9);
        ledger[1].currency = QStringLiteral("EUR");
        ledger[1].fx_rate = 0;
        replay = replay_ledger(ledger, tpc_options());
        QVERIFY(
            std::isnan(period_unrealised(1650, 15, &replay.positions[QStringLiteral("AAA")].lots, kTpcStart, 0.10)));
        QVERIFY(std::isnan(period_unrealised(kAbsent, 15, nullptr, kTpcStart, 0.10)));
        QVERIFY(std::isnan(period_unrealised(1650, 15, nullptr, kTpcStart, kAbsent)));
        QVERIFY(std::isnan(period_unrealised(0, 15, nullptr, kTpcStart, -1.0)));
    }
};

QTEST_GUILESS_MAIN(TstPortfolioContribution)
#include "tst_portfolio_contribution.moc"
