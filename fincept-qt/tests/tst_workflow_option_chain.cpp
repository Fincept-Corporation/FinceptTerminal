// What the workflow's Options Chain node answers (OptionChainOutput.h), on the recorded replies of
// scripts/derivatives/deriv_market.py in tests/data/derivatives (provenance in its PROVENANCE.txt).

#include "services/options/DerivMarketData.h"
#include "services/workflow/nodes/OptionChainOutput.h"

#include <QFile>
#include <QTest>

using namespace fincept::workflow;
namespace market = fincept::services::options::market;

namespace {

QByteArray recorded(const char* name) {
    QFile f(QFINDTESTDATA(QStringLiteral("data/derivatives/") + QLatin1String(name)));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QDateTime utc(const char* text) {
    return QDateTime::fromString(QLatin1String(text), Qt::ISODate);
}

} // namespace

class TstWorkflowOptionChain : public QObject {
    Q_OBJECT

  private slots:
    void as_few_expiries_as_needed() {
        const QDate today(2026, 12, 28);
        QCOMPARE(option_chain::expiries_to_load("nearest", today), 2);
        QCOMPARE(option_chain::expiries_to_load("all", today), option_chain::kMostExpiries);
        QCOMPARE(option_chain::expiries_to_load("2026-12-28", today), 1);
        QCOMPARE(option_chain::expiries_to_load("2027-01-04", today), 8);
        QCOMPARE(option_chain::expiries_to_load("2028-01-21", today), option_chain::kMostExpiries);
        QCOMPARE(option_chain::expiries_to_load("2026-01-02", today), 1); // in the past: refused by the answer
    }

    void expired_at_the_new_york_close() {
        const QDate day(2026, 11, 18);
        QVERIFY(option_chain::is_alive(day, utc("2026-11-18T20:59:00Z")));
        QVERIFY(!option_chain::is_alive(day, utc("2026-11-18T21:00:00Z")));
        QVERIFY(option_chain::is_alive(QDate(2026, 7, 17), utc("2026-07-17T19:59:00Z"))); // summer time
        QVERIFY(!option_chain::is_alive(QDate(2026, 7, 17), utc("2026-07-17T20:00:00Z")));
    }

    void yahoo_chain_with_greeks() {
        market::FreeChain c = market::parse_free_chain(recorded("aapl_chain_yahoo_sample.json"));
        QVERIFY2(c.ok(), "tests/data/derivatives/aapl_chain_yahoo_sample.json not found");
        const market::TreasuryCurve treasury = market::parse_treasury_curve(recorded("treasury_curve_sample.json"));
        market::analyse_chain(c, market::zero_curve(treasury), 0.0);

        QString error;
        const QJsonObject out =
            option_chain::output(c, "AAPL", "nearest", "both", utc("2026-11-17T02:45:37Z"), {}, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(out["count"].toInt(), 33);
        QCOMPARE(out["calls"].toArray().size() + out["puts"].toArray().size(), 33);
        QCOMPARE(out["expirations"].toArray(), QJsonArray{"2026-11-18"});
        QCOMPARE(out["underlying"].toObject()["current_price"].toDouble(), 352.78);
        QCOMPARE(out["source"].toString(), QString("Yahoo Finance (delayed)"));
        QVERIFY(out["notes"].toArray().contains("Only the 1 nearest of 22 expirations were loaded."));

        // The 352.5 call: quoted 2.85 / 3.15, at the money, two days left.
        QJsonObject row;
        for (const QJsonValue& v : out["calls"].toArray()) {
            if (v["strike"].toDouble() == 352.5)
                row = v.toObject();
        }
        QCOMPARE(row["option_type"].toString(), QString("call"));
        QCOMPARE(row["expiration"].toString(), QString("2026-11-18"));
        QCOMPARE(row["dte"].toInt(), 2); // it is still 16 November in New York
        QCOMPARE(row["bid"].toDouble(), 2.85);
        QCOMPARE(row["ask"].toDouble(), 3.15);
        QCOMPARE(row["mid"].toDouble(), 3.0);
        QCOMPARE(row["open_interest"].toInt(), 1607);
        QVERIFY(row["delta"].toDouble() > 0.4 && row["delta"].toDouble() < 0.6);
        QVERIFY(row["gamma"].toDouble() > 0);
        QVERIFY(row["theta"].toDouble() < 0);
        QVERIFY(row["vega"].toDouble() > 0);
        QVERIFY(row["implied_volatility"].toDouble() > 0.1 && row["implied_volatility"].toDouble() < 1.0);
    }

    void without_rates_no_greeks_but_the_reason() {
        const market::FreeChain c = market::parse_free_chain(recorded("aapl_chain_yahoo_sample.json"));
        QString error;
        const QJsonObject out =
            option_chain::output(c, "AAPL", "nearest", "calls", utc("2026-11-17T02:45:37Z"), "No greeks today", &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(out["type"].toString(), QString("call"));
        QVERIFY(out["puts"].toArray().isEmpty());
        const QJsonObject row = out["calls"].toArray().first().toObject();
        QVERIFY(row["delta"].isNull());
        QVERIFY(row.contains("delta"));
        QVERIFY(row["implied_volatility"].toDouble() > 0); // the source's own
        QVERIFY(row["mid"].toDouble() > 0);
        QVERIFY(out["notes"].toArray().contains("No greeks today"));
    }

    void one_expiry_or_all_of_them() {
        const market::FreeChain c = market::parse_free_chain(recorded("spy_chain_cboe_sample.json"));
        QVERIFY(c.ok());
        const QDateTime now = utc("2026-11-17T02:44:53Z");
        QString error;
        const QJsonObject all = option_chain::output(c, "SPY", "all", "both", now, {}, &error);
        QCOMPARE(all["count"].toInt(), 602);
        QCOMPARE(all["expirations"].toArray(), (QJsonArray{"2026-11-20", "2026-12-18", "2027-02-19"}));

        const QJsonObject one = option_chain::output(c, "SPY", "2026-12-18", "puts", now, {}, &error);
        QVERIFY(error.isEmpty());
        QVERIFY(one["count"].toInt() > 0);
        QVERIFY(one["calls"].toArray().isEmpty());
        for (const QJsonValue& v : one["puts"].toArray()) {
            QCOMPARE(v["expiration"].toString(), QString("2026-12-18"));
            QCOMPARE(v["option_type"].toString(), QString("put"));
        }

        // The nearest one that can still be traded.
        const QJsonObject later =
            option_chain::output(c, "SPY", "nearest", "both", utc("2026-11-20T21:00:00Z"), {}, &error);
        QCOMPARE(later["calls"].toArray().first()["expiration"].toString(), QString("2026-12-18"));
        QCOMPARE(later["expirations"].toArray().size(), 2);
    }

    void honest_when_there_is_nothing() {
        const market::FreeChain c = market::parse_free_chain(recorded("spy_chain_cboe_sample.json"));
        const QDateTime now = utc("2026-11-17T02:44:53Z");
        QString error;
        QVERIFY(option_chain::output(c, "SPY", "2026-12-19", "both", now, {}, &error).isEmpty());
        QCOMPARE(error, QString("No SPY options expire on 2026-12-19. Available: 2026-11-20, 2026-12-18, 2027-02-19"));

        // Loaded only in part: it must not claim that the date does not exist.
        const market::FreeChain y = market::parse_free_chain(recorded("aapl_chain_yahoo_sample.json"));
        error.clear();
        QVERIFY(option_chain::output(y, "AAPL", "2028-01-21", "both", now, {}, &error).isEmpty());
        QCOMPARE(error,
                 QString("No AAPL options expire on 2028-01-21 among the 1 nearest expirations. The last of them: "
                         "2026-11-18"));

        // Everything loaded has expired.
        error.clear();
        QVERIFY(option_chain::output(y, "AAPL", "nearest", "both", utc("2026-12-01T00:00:00Z"), {}, &error).isEmpty());
        QCOMPARE(error, QString("No current options were found for AAPL."));

        // The script's own refusal is passed on.
        error.clear();
        const market::FreeChain none = market::parse_free_chain(recorded("chain_no_options.json"));
        QVERIFY(option_chain::output(none, "ZZZZQ", "nearest", "both", now, {}, &error).isEmpty());
        QCOMPARE(error, none.message);
        QVERIFY(!error.isEmpty());

        error.clear();
        QVERIFY(
            option_chain::output(market::parse_free_chain("garbage"), "X", "all", "both", now, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstWorkflowOptionChain)
#include "tst_workflow_option_chain.moc"
