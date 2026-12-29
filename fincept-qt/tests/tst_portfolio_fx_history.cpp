// Unit tests for src/services/portfolio/PortfolioFxHistory.h: which daily exchange rates a ledger
// needs, when a loaded series has to be asked for again, and which rate a day gets.

#include "services/portfolio/PortfolioFxHistory.h"

#include <QtTest>

using namespace fincept::portfolio;

namespace {

Transaction tfx_row(const char* date, const QString& type, const char* symbol, const char* ccy = "", double fx = 0) {
    Transaction t;
    t.transaction_date = QString::fromLatin1(date);
    t.transaction_type = type;
    t.symbol = QString::fromLatin1(symbol);
    t.quantity = 1;
    t.price = 1;
    t.currency = QString::fromLatin1(ccy);
    t.fx_rate = fx;
    return t;
}

} // namespace

class TstPortfolioFxHistory : public QObject {
    Q_OBJECT

  private slots:
    void which_rates_a_ledger_needs();
    void a_new_trade_asks_again();
    void the_rate_of_a_day();
};

void TstPortfolioFxHistory::which_rates_a_ledger_needs() {
    LedgerOptions opt;
    opt.base_currency = QStringLiteral("EUR");
    opt.instrument_currency = [](const QString& s) {
        return s == QLatin1String("VOD.L") ? QStringLiteral("GBp") : QStringLiteral("USD");
    };
    const auto needs = fx_history_needs(
        {tfx_row("2026-03-10", txn::kBuy, "AAPL"), tfx_row("2025-02-03", txn::kBuy, "AAPL"),
         tfx_row("2024-01-02", txn::kBuy, "AAPL", "USD", 0.9),                                // brings its own
         tfx_row("2025-06-02", txn::kBuy, "VOD.L"), tfx_row("2023-01-02", txn::kDeposit, ""), // the base currency
         tfx_row("2025-07-01", txn::kDeposit, "", "CHF"), tfx_row("bad", txn::kBuy, "AAPL")},
        opt);
    QCOMPARE(needs.size(), 3);
    QCOMPARE(needs[QStringLiteral("USD")].from, QDate(2025, 2, 3));
    QCOMPARE(needs[QStringLiteral("USD")].to, QDate(2026, 3, 10));
    QCOMPARE(needs[QStringLiteral("GBP")].from, QDate(2025, 6, 2));
    QCOMPARE(needs[QStringLiteral("CHF")].to, QDate(2025, 7, 1));
}

void TstPortfolioFxHistory::a_new_trade_asks_again() {
    const QDate monday(2026, 3, 9), tuesday(2026, 3, 10), wednesday(2026, 3, 11);
    FxHistorySeries s;
    QVERIFY(!fx_series_covers(s, {monday, monday}, monday)); // never asked
    s.from = QDate(2026, 1, 1);
    s.asked_on = tuesday;
    s.rates.insert(monday, 0.9);
    QVERIFY(fx_series_covers(s, {monday, monday}, wednesday));   // Monday was over when it was asked
    QVERIFY(fx_series_covers(s, {monday, tuesday}, tuesday));    // all there is today ...
    QVERIFY(!fx_series_covers(s, {monday, tuesday}, wednesday)); // ... but Tuesday's close came after
    QVERIFY(!fx_series_covers(s, {monday, wednesday}, wednesday));
    QVERIFY(!fx_series_covers(s, {QDate(2025, 12, 31), monday}, tuesday)); // an older purchase was added
}

void TstPortfolioFxHistory::the_rate_of_a_day() {
    FxHistorySeries s;
    s.asked_on = QDate(2026, 3, 20);
    s.rates = {{QDate(2026, 3, 5), 0.90}, {QDate(2026, 3, 6), 0.91}, {QDate(2026, 3, 16), 0.95}};
    QCOMPARE(fx_rate_on(s, QDate(2026, 3, 6)).value_or(0), 0.91);
    QCOMPARE(fx_rate_on(s, QDate(2026, 3, 8)).value_or(0), 0.91); // Sunday: Friday's
    QVERIFY(!fx_rate_on(s, QDate(2026, 3, 4)));                   // before the first one
    QVERIFY(!fx_rate_on(s, QDate(2026, 3, 13)));                  // the last one is a week old
    QCOMPARE(fx_rate_on(s, QDate(2026, 3, 20)).value_or(0), 0.95);
    QVERIFY(!fx_rate_on(s, QDate(2026, 3, 21))); // after the answer: not known yet
    QVERIFY(!fx_rate_on({}, QDate(2026, 3, 21)));
}

QTEST_GUILESS_MAIN(TstPortfolioFxHistory)
#include "tst_portfolio_fx_history.moc"
