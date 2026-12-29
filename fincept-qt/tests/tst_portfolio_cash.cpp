// Unit tests for src/services/portfolio/PortfolioCash.h: what a ledger spends without showing it
// coming in, and the deposits that make up for it.

#include "services/portfolio/PortfolioCash.h"

#include <QtTest>

#include <cmath>

using namespace fincept::portfolio;

namespace {

int tpk_seq = 0;

Transaction tpk_row(const char* date, const char* type, const char* symbol, double quantity, double price,
                    double fees = 0, double taxes = 0, const char* currency = "USD", double fx = 0) {
    Transaction t;
    t.id = QStringLiteral("k%1").arg(++tpk_seq);
    t.transaction_date = QString::fromLatin1(date);
    t.transaction_type = QString::fromLatin1(type);
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = quantity;
    t.price = price;
    t.fees = fees;
    t.taxes = taxes;
    t.currency = QString::fromLatin1(currency);
    t.fx_rate = fx;
    t.created_at = QStringLiteral("%1").arg(tpk_seq, 6, 10, QLatin1Char('0'));
    return t;
}

LedgerOptions tpk_options(const char* base = "USD") {
    LedgerOptions o;
    o.base_currency = QString::fromLatin1(base);
    o.as_of = QDate(2026, 12, 28);
    o.track_cash = true;
    return o;
}

CashReview tpk_review(const QVector<Transaction>& ledger, const char* base = "USD") {
    return review_cash(replay_ledger(ledger, tpk_options(base)).cash_moves);
}

bool tpk_near(double a, double b) {
    return std::abs(a - b) < 1e-9 * std::max(1.0, std::abs(b));
}

const QString kTpkUsd = QStringLiteral("USD");
const QString kTpkInr = QStringLiteral("INR");

} // namespace

class TstPortfolioCash : public QObject {
    Q_OBJECT

  private slots:
    // 10 at 100 with a fee of 5, 5 at 20, 440 from a sale, then 600 spent of which 160 are not there.
    void every_shortfall_gets_a_deposit_of_its_day() {
        QVector<Transaction> ledger = {
            tpk_row("2026-02-02", "BUY", "AAA", 10, 100, 5), tpk_row("2026-02-04", "BUY", "BBB", 5, 20),
            tpk_row("2026-02-06", "SELL", "AAA", 4, 110), tpk_row("2026-02-10", "BUY", "CCC", 2, 300)};
        const CashReview r = tpk_review(ledger);
        QCOMPARE(r.balances.value(kTpkUsd), -1265.0);
        QCOMPARE(r.missing.size(), 3);
        QCOMPARE(r.missing[0].date, QDate(2026, 2, 2));
        QCOMPARE(r.missing[0].amount, 1005.0); // to the cent, not a cent more
        QCOMPARE(r.missing[1].date, QDate(2026, 2, 4));
        QCOMPARE(r.missing[1].amount, 100.0);
        QCOMPARE(r.missing[2].date, QDate(2026, 2, 10));
        QCOMPARE(r.missing[2].amount, 160.0);
        QCOMPARE(r.funded.value(kTpkUsd), 0.0);
        QVERIFY(!r.exchange_possible);

        // With them the ledger is complete, whatever the order in which it lists its rows.
        ledger = deposit_rows(r.missing, kTpkUsd) + ledger;
        const LedgerResult led = replay_ledger(ledger, tpk_options());
        QVERIFY(led.cash.isEmpty());
        QCOMPARE(led.flows.size(), 3);
        QCOMPARE(led.flows[0].amount_base + led.flows[1].amount_base + led.flows[2].amount_base, 1265.0);
        QVERIFY(review_cash(led.cash_moves).missing.isEmpty());
    }

    // A book that only ever bought: the money that came in is what the purchases cost, as without tracking.
    void purchases_keep_their_flows() {
        const QVector<Transaction> ledger = {tpk_row("2026-02-02", "BUY", "AAA", 10, 100, 5),
                                             tpk_row("2026-02-04", "BUY", "BBB", 5, 20)};
        LedgerOptions untracked = tpk_options();
        untracked.track_cash = false;
        const auto before = replay_ledger(ledger, untracked).flows;
        const auto after =
            replay_ledger(ledger + deposit_rows(tpk_review(ledger).missing, kTpkUsd), tpk_options()).flows;
        QCOMPARE(after.size(), before.size());
        for (int i = 0; i < after.size(); ++i) {
            QCOMPARE(after[i].date, before[i].date);
            QCOMPARE(after[i].amount_base, before[i].amount_base);
        }
    }

    void one_day_settles_together() {
        const CashReview r =
            tpk_review({tpk_row("2026-02-02", "BUY", "AAA", 10, 100), tpk_row("2026-02-03", "BUY", "BBB", 5, 200),
                        tpk_row("2026-02-03", "SELL", "AAA", 10, 100)});
        QCOMPARE(r.missing.size(), 1);
        QCOMPARE(r.missing[0].date, QDate(2026, 2, 2));
        QCOMPARE(r.missing[0].amount, 1000.0);
        QCOMPARE(r.funded.value(kTpkUsd), 0.0);
    }

    // 0.333 x 100.01 = 33.30333: 33.31 come in, and what is left of the cent pays towards the next day.
    void deposits_are_whole_cents() {
        const CashReview r = tpk_review(
            {tpk_row("2026-02-02", "BUY", "AAA", 0.333, 100.01), tpk_row("2026-02-03", "BUY", "AAA", 1, 10)});
        QCOMPARE(r.missing.size(), 2);
        QCOMPARE(r.missing[0].amount, 33.31);
        QCOMPARE(r.missing[1].amount, 10.0);
        QVERIFY(tpk_near(r.funded.value(kTpkUsd), 0.00667));
    }

    void money_comes_in_at_the_rate_of_the_purchase() {
        const QVector<Transaction> ledger = {tpk_row("2026-02-02", "BUY", "AAPL", 10, 100, 0, 0, "USD", 83.2),
                                             tpk_row("2026-02-02", "BUY", "MSFT", 1, 400, 0, 0, "USD", 83.2),
                                             tpk_row("2026-02-03", "BUY", "AAPL", 1, 100, 0, 0, "USD", 83.0),
                                             tpk_row("2026-02-03", "BUY", "MSFT", 1, 400, 0, 0, "USD", 84.0),
                                             tpk_row("2026-02-04", "BUY", "AAPL", 1, 100, 0, 0, "USD", 83.0),
                                             tpk_row("2026-02-04", "BUY", "MSFT", 1, 400),
                                             tpk_row("2026-02-05", "BUY", "TCS.NS", 1, 3000, 0, 0, "INR")};
        const auto rows = deposit_rows(tpk_review(ledger, "INR").missing, kTpkInr);
        QCOMPARE(rows.size(), 4);
        QCOMPARE(rows[0].quantity, 1400.0);
        QCOMPARE(rows[0].currency, kTpkUsd);
        QCOMPARE(rows[0].fx_rate, 83.2);
        QCOMPARE(rows[1].fx_rate, 0.0); // two rates that day: the daily one is used
        QCOMPARE(rows[2].fx_rate, 0.0); // one of them names none
        QCOMPARE(rows[3].quantity, 3000.0);
        QCOMPARE(rows[3].currency, kTpkInr);
        QCOMPARE(rows[3].fx_rate, 1.0);
        const auto flows = replay_ledger({rows[0]}, tpk_options("INR")).flows;
        QVERIFY(tpk_near(flows.first().amount_base, 116480.0));
    }

    void money_of_another_currency_is_named_not_used() {
        const Transaction deposit = tpk_row("2026-02-02", "DEPOSIT", "", 200000, 1, 0, 0, "INR");
        const Transaction buy = tpk_row("2026-02-03", "BUY", "AAPL", 10, 100, 0, 0, "USD", 83.2);
        const CashReview r = tpk_review({deposit, buy}, "INR");
        QCOMPARE(r.balances.value(kTpkInr), 200000.0);
        QCOMPARE(r.balances.value(kTpkUsd), -1000.0);
        QCOMPARE(r.missing.size(), 1);
        QCOMPARE(r.missing[0].currency, kTpkUsd);
        QCOMPARE(r.missing[0].amount, 1000.0);
        QCOMPARE(r.funded.value(kTpkInr), 200000.0);
        QVERIFY(r.exchange_possible);

        // Two currencies that both run short on one day have nothing to exchange.
        const CashReview both = tpk_review({buy, tpk_row("2026-02-03", "BUY", "TCS.NS", 1, 3000, 0, 0, "INR")}, "INR");
        QCOMPARE(both.missing.size(), 2);
        QVERIFY(!both.exchange_possible);
    }

    // 1,000 - 12 - 4 + (9 - 1) + (20 - 3) - 100 = 909.
    void every_row_that_moves_cash_counts() {
        const QVector<Transaction> ledger = {tpk_row("2026-02-02", "DEPOSIT", "", 1000, 1),
                                             tpk_row("2026-02-03", "FEE", "", 12, 1),
                                             tpk_row("2026-02-03", "TAX", "", 4, 1),
                                             tpk_row("2026-02-04", "INTEREST", "", 9, 1, 0, 1),
                                             tpk_row("2026-02-05", "DIVIDEND", "AAA", 10, 2, 0, 3),
                                             tpk_row("2026-02-06", "SPLIT", "AAA", 2, 0),
                                             tpk_row("2026-02-09", "WITHDRAWAL", "", 100, 1)};
        const LedgerResult led = replay_ledger(ledger, tpk_options());
        const CashReview r = review_cash(led.cash_moves);
        QCOMPARE(led.cash.value(kTpkUsd), 909.0);
        QCOMPARE(r.balances.value(kTpkUsd), 909.0);
        QCOMPARE(r.funded.value(kTpkUsd), 909.0);
        QVERIFY(r.missing.isEmpty());
        QCOMPARE(led.cash_moves.size(), 6); // the split moves none
    }
};

QTEST_GUILESS_MAIN(TstPortfolioCash)
#include "tst_portfolio_cash.moc"
