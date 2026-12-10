// Unit tests for src/trading/brokers/tickerall/TickerAllSymbols.h (header-only,
// Qt Core only): MT5/TickerAll symbol normalization, per-account venue
// derivation, exchange inference, and account-scoped symbol gating.

#include "trading/brokers/tickerall/TickerAllSymbols.h"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QTest>

using fincept::trading::tickerall::allows_symbol;
using fincept::trading::tickerall::derive_account_exchanges;
using fincept::trading::tickerall::infer_exchange;
using fincept::trading::tickerall::is_b3_symbol;
using fincept::trading::tickerall::normalize_symbol;

class TstTickerAllSymbols : public QObject {
    Q_OBJECT

  private slots:
    void regression_issue_418_petr4_sa();
    void yahoo_suffixes_stripped_data();
    void yahoo_suffixes_stripped();
    void exchange_prefixes_stripped_data();
    void exchange_prefixes_stripped();
    void mt5_broker_suffixes_preserved_data();
    void mt5_broker_suffixes_preserved();
    void server_symbol_list_takes_precedence();
    void derive_exchanges_per_account();
    void account_gate_isolates_b3_and_forex();
    void infer_exchange_respects_account_currency_data();
    void infer_exchange_respects_account_currency();
    void empty_and_whitespace_inputs();
};

void TstTickerAllSymbols::regression_issue_418_petr4_sa() {
    const QStringList xp_symbols = {QStringLiteral("PETR4"), QStringLiteral("VALE3"), QStringLiteral("BOVA11"),
                                    QStringLiteral("WINM26")};
    QCOMPARE(normalize_symbol(QStringLiteral("PETR4.SA"), xp_symbols), QStringLiteral("PETR4"));
    QCOMPARE(derive_account_exchanges(QStringLiteral("BRL"), xp_symbols), QStringList{QStringLiteral("B3")});
    QCOMPARE(infer_exchange(QStringLiteral("PETR4"), QStringLiteral("BRL")), QStringLiteral("B3"));
}

void TstTickerAllSymbols::yahoo_suffixes_stripped_data() {
    QTest::addColumn<QString>("raw");
    QTest::addColumn<QString>("expected");

    QTest::newRow("B3 equity PETR4.SA") << "PETR4.SA" << "PETR4";
    QTest::newRow("B3 equity VALE3.SA") << "VALE3.SA" << "VALE3";
    QTest::newRow("B3 ETF BOVA11.SA") << "BOVA11.SA" << "BOVA11";
    QTest::newRow("B3 lowercase + spaces") << "  petr4.sa  " << "PETR4";
    QTest::newRow("Yahoo FX pair") << "EURUSD=X" << "EURUSD";
    QTest::newRow("Yahoo FX lowercase") << "gbpusd=x" << "GBPUSD";
    QTest::newRow("NSE suffix") << "RELIANCE.NS" << "RELIANCE";
    QTest::newRow("XETRA suffix") << "SAP.DE" << "SAP";
}

void TstTickerAllSymbols::yahoo_suffixes_stripped() {
    QFETCH(QString, raw);
    QFETCH(QString, expected);
    QCOMPARE(normalize_symbol(raw), expected);
}

void TstTickerAllSymbols::exchange_prefixes_stripped_data() {
    QTest::addColumn<QString>("raw");
    QTest::addColumn<QString>("expected");

    QTest::newRow("B3 bare") << "B3:PETR4" << "PETR4";
    QTest::newRow("B3 with .SA") << "B3:PETR4.SA" << "PETR4";
    QTest::newRow("FOREX bare") << "FOREX:EURUSD" << "EURUSD";
}

void TstTickerAllSymbols::exchange_prefixes_stripped() {
    QFETCH(QString, raw);
    QFETCH(QString, expected);
    QCOMPARE(normalize_symbol(raw), expected);
}

void TstTickerAllSymbols::mt5_broker_suffixes_preserved_data() {
    QTest::addColumn<QString>("raw");

    QTest::newRow("MT5 .pro") << "EURUSD.pro";
    QTest::newRow("MT5 .m") << "EURUSD.m";
    QTest::newRow("MT5 .raw") << "GBPUSD.raw";
    QTest::newRow("MT5 .ecn") << "XAUUSD.ecn";
    QTest::newRow("MT5 .cash") << "US30.cash";
    QTest::newRow("US share class") << "BRK.B";
    QTest::newRow("plain FX") << "EURUSD";
    QTest::newRow("mixed case FX") << "EURUSDm";
    QTest::newRow("crypto CFD suffix") << "BTCUSDm";
}

void TstTickerAllSymbols::mt5_broker_suffixes_preserved() {
    QFETCH(QString, raw);
    QCOMPARE(normalize_symbol(raw), raw);
}

void TstTickerAllSymbols::server_symbol_list_takes_precedence() {
    const QStringList b3_server = {QStringLiteral("PETR4"), QStringLiteral("VALE3"), QStringLiteral("WINM26")};
    QCOMPARE(normalize_symbol(QStringLiteral("petr4.sa"), b3_server), QStringLiteral("PETR4"));

    const QStringList literal_sa = {QStringLiteral("PETR4.SA")};
    QCOMPARE(normalize_symbol(QStringLiteral("PETR4.SA"), literal_sa), QStringLiteral("PETR4.SA"));

    const QStringList fx_server = {QStringLiteral("EURUSD.pro")};
    QCOMPARE(normalize_symbol(QStringLiteral("eurusd.pro"), fx_server), QStringLiteral("EURUSD.pro"));
}

void TstTickerAllSymbols::derive_exchanges_per_account() {
    QCOMPARE(derive_account_exchanges(QStringLiteral("BRL"), {QStringLiteral("PETR4"), QStringLiteral("WINM26")}),
             QStringList{QStringLiteral("B3")});

    QCOMPARE(derive_account_exchanges(QStringLiteral("BRL"), {}), QStringList{QStringLiteral("B3")});

    QCOMPARE(derive_account_exchanges(QStringLiteral("USD"),
                                      {QStringLiteral("EURUSD.pro"), QStringLiteral("XAUUSD"), QStringLiteral("US30")}),
             QStringList{QStringLiteral("FOREX")});

    QCOMPARE(derive_account_exchanges(QStringLiteral("BRL"), {QStringLiteral("PETR4"), QStringLiteral("EURUSD")}),
             (QStringList{QStringLiteral("B3"), QStringLiteral("FOREX")}));
}

void TstTickerAllSymbols::account_gate_isolates_b3_and_forex() {
    const QSet<QString> b3_catalog = {QStringLiteral("PETR4"), QStringLiteral("VALE3")};
    const QSet<QString> fx_catalog = {QStringLiteral("EURUSD"), QStringLiteral("XAUUSD")};
    const QSet<QString> us_mt5_catalog = {QStringLiteral("EURUSD"), QStringLiteral("AAPL")};

    QVERIFY(allows_symbol(QStringLiteral("PETR4"), QStringLiteral("B3"), {QStringLiteral("B3")}, b3_catalog, true));
    QVERIFY(!allows_symbol(QStringLiteral("AAPL"), QStringLiteral("NASDAQ"), {QStringLiteral("B3")}, b3_catalog, true));

    QVERIFY(
        !allows_symbol(QStringLiteral("PETR4"), QStringLiteral("B3"), {QStringLiteral("FOREX")}, fx_catalog, true));

    QVERIFY(allows_symbol(QStringLiteral("AAPL"), QStringLiteral("NASDAQ"), {QStringLiteral("FOREX")}, us_mt5_catalog,
                          true));

    QVERIFY(allows_symbol(QStringLiteral("PETR4"), QStringLiteral("B3"), {QStringLiteral("B3")}, {}, false));
    QVERIFY(!allows_symbol(QStringLiteral("PETR4"), QStringLiteral("B3"), {QStringLiteral("FOREX")}, {}, false));
}

void TstTickerAllSymbols::infer_exchange_respects_account_currency_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<QString>("currency");
    QTest::addColumn<QString>("expected");

    QTest::newRow("B3 stock BRL account") << "PETR4" << "BRL" << "B3";
    QTest::newRow("B3 future BRL account") << "WINM26" << "BRL" << "B3";
    QTest::newRow("B3 stock unknown currency") << "PETR4" << "" << "B3";
    QTest::newRow("B3 fractional unknown currency") << "PETR4F" << "" << "B3";
    QTest::newRow("USD account stays FOREX for P&L currency safety") << "PETR4" << "USD" << "FOREX";
    QTest::newRow("FX pair USD account") << "EURUSD" << "USD" << "FOREX";
    QTest::newRow("Gold USD account") << "XAUUSD" << "USD" << "FOREX";
    QTest::newRow("EURO50 CFD") << "EURO50" << "EUR" << "FOREX";
}

void TstTickerAllSymbols::infer_exchange_respects_account_currency() {
    QFETCH(QString, symbol);
    QFETCH(QString, currency);
    QFETCH(QString, expected);
    QCOMPARE(infer_exchange(symbol, currency), expected);
}

void TstTickerAllSymbols::empty_and_whitespace_inputs() {
    QCOMPARE(normalize_symbol(QString()), QString());
    QCOMPARE(normalize_symbol(QStringLiteral("   ")), QString());
    QVERIFY(!is_b3_symbol(QString()));
    QCOMPARE(infer_exchange(QString()), QStringLiteral("FOREX"));
    QVERIFY(!allows_symbol(QString(), QStringLiteral("B3"), {QStringLiteral("B3")}, {}, false));
}

QTEST_GUILESS_MAIN(TstTickerAllSymbols)
#include "tst_tickerall_symbols.moc"
