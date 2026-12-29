// Unit tests for option chains and futures outside the US and India:
//   src/services/options/ExchangeOptions   — whose exchange is asked, the parsers of
//       scripts/derivatives/exchange_options.py, the exchange's clock
//   src/services/options/DerivMarketData   — a foreign chain: settlement prices, contract size,
//       the rate put-call parity implies, American exercise
//   src/screens/equity_research/EquityExchangeChain.h — the band the OPTIONS tab shows
// Fixtures: tests/data/derivatives (TAIFEX, provenance in PROVENANCE.txt); the other chains are
// written here from known parameters.

#include "screens/equity_research/EquityExchangeChain.h"
#include "services/options/ExchangeOptions.h"
#include "services/options/OptionModels.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <cmath>

using namespace fincept::services::options;
namespace mk = fincept::services::options::market;

namespace {

QByteArray fixture(const char* name) {
    QString root = qEnvironmentVariable("FINCEPT_DERIV_TEST_DATA");
    if (root.isEmpty())
        root = QFINDTESTDATA("data/derivatives");
    QFile f(root + QLatin1Char('/') + QLatin1String(name));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

struct Terms {
    const char* symbol = "GARAN.IS";
    const char* country = "TR";
    const char* style = "european";
    double spot = 140.0, rate = 0.38, carry = 0.02, sigma = 0.35;
};

const QDate kDay(2026, 12, 28);
const char* const kExpiries[] = {"2027-01-29", "2027-03-31"};

/// Years from 18:00 in Istanbul on kDay to the end of trading (18:00) on `expiry`.
double years_to(const char* expiry) {
    return static_cast<double>(kDay.daysTo(QDate::fromString(QLatin1String(expiry), Qt::ISODate))) / 365.0;
}

/// A reply of `chain` with settlement prices of the model with `t`; without `settle` with last trades.
QByteArray reply(const Terms& t, bool settle = true) {
    QJsonArray rows, prices;
    for (int e = 0; e < 2; ++e) {
        const double T = years_to(kExpiries[e]);
        for (double k = 0.8; k < 1.205; k += 0.025) {
            const double strike = std::round(k * t.spot * 100.0) / 100.0;
            for (int call = 0; call < 2; ++call) {
                const double p = QLatin1String(t.style) == QLatin1String("american")
                                     ? models::baw_price(call == 1, t.spot, strike, T, t.rate, t.carry, t.sigma)
                                     : models::bsm_price(call == 1, t.spot, strike, T, t.rate, t.carry, t.sigma);
                const bool traded = call == 1; // puts did not trade that day
                rows.append(QJsonArray{e, strike, call, QJsonValue(), QJsonValue(), p, traded ? 5 : 0, 10, QJsonValue(),
                                       QJsonValue(), QJsonValue(), QJsonValue(), QJsonValue()});
                prices.append(settle ? QJsonValue(p) : QJsonValue());
            }
        }
    }
    const QJsonArray columns{"e", "k", "c", "bid", "ask", "last", "vol", "oi", "iv", "delta", "gamma", "theta", "vega"};
    return QJsonDocument(QJsonObject{{"ok", true},
                                     {"symbol", t.symbol},
                                     {"country", t.country},
                                     {"source", "bist"},
                                     {"source_label", "Borsa Istanbul (end of day)"},
                                     {"delay", "end of day of 2026-12-28"},
                                     {"multiplier", 100},
                                     {"style", t.style},
                                     {"underlying", QJsonObject{{"price", t.spot},
                                                                {"currency", "TRY"},
                                                                {"quote_time", "2026-12-28T18:00:00"},
                                                                {"quote_tz", "Europe/Istanbul"}}},
                                     {"expirations", QJsonArray{kExpiries[0], kExpiries[1]}},
                                     {"columns", columns},
                                     {"rows", rows},
                                     {"settle", prices}})
        .toJson();
}

mk::FreeChain analysed(const QByteArray& json) {
    mk::FreeChain c = mk::parse_free_chain(json);
    exchange::set_clock(c);
    mk::analyse_chain(c, {}, 0.04); // the fallback rate is for the US feeds only
    return c;
}

} // namespace

class TestExchangeOptions : public QObject {
    Q_OBJECT

  private slots:
    void whose_exchange_is_asked() {
        using exchange::listing_country;
        const QString none;
        // India and the US stay with the feeds they always had, whoever asks.
        for (const char* s :
             {"SPY", "AAPL", "^GSPC", "^SPX", "SPX", "BRK-B", "RELIANCE.NS", "^NSEI", "NIFTY", "INFY.BO"}) {
            QCOMPARE(listing_country(QString::fromLatin1(s), none), none);
            QCOMPARE(listing_country(QString::fromLatin1(s), QStringLiteral("TW")), none);
        }
        QCOMPARE(listing_country(QStringLiteral("^TWII"), none), QStringLiteral("TW"));
        QCOMPARE(listing_country(QStringLiteral("2330.tw"), none), QStringLiteral("TW"));
        QCOMPARE(listing_country(QStringLiteral("510050.SS"), none), QStringLiteral("CN"));
        QCOMPARE(listing_country(QStringLiteral("SAP.DE"), none), QStringLiteral("DE"));
        QCOMPARE(listing_country(QStringLiteral("^STOXX50E"), none), QStringLiteral("DE"));
        QCOMPARE(listing_country(QStringLiteral("^FCHI"), none), QStringLiteral("FR"));
        QCOMPARE(listing_country(QStringLiteral("SBER.ME"), none), QStringLiteral("RU"));
        QCOMPARE(listing_country(QStringLiteral("0700.HK"), none), QStringLiteral("HK"));
        // Exchanges the script does not know keep the answer of the US feeds.
        QCOMPARE(listing_country(QStringLiteral("7203.T"), none), none);
        QCOMPARE(listing_country(QStringLiteral("ASML.AS"), QStringLiteral("FR")), none);
        // No symbol, a currency pair, a name no market is known for: the home exchange.
        QCOMPARE(listing_country(QString(), QStringLiteral("TW")), QStringLiteral("TW"));
        QCOMPARE(listing_country(QString(), none), none);
        QCOMPARE(listing_country(QStringLiteral("USDTRY=X"), QStringLiteral("TR")), QStringLiteral("TR"));
        QCOMPARE(listing_country(QStringLiteral("USDTRY=X"), none), none);
        QVERIFY(!exchange::is_served(QStringLiteral("US")));
        QVERIFY(!exchange::is_served(QStringLiteral("IN")));
        QVERIFY(!exchange::is_served(QString()));
    }

    void underlyings() {
        const auto list = exchange::parse_underlyings(fixture("taiwan_underlyings_sample.json"));
        QVERIFY(list.ok());
        QCOMPARE(list.country, QStringLiteral("TW"));
        QCOMPARE(list.rows.size(), 4);
        QCOMPARE(list.rows.first().kind, QStringLiteral("share")); // the first row, but no index
        QCOMPARE(exchange::default_underlying(list), QStringLiteral("^TWII"));
        QCOMPARE(list.rows.at(1).multiplier, 50.0);
        QCOMPARE(list.rows.at(1).style, QStringLiteral("european"));

        const auto no = exchange::parse_underlyings(
            R"({"ok":false,"status":"not_available","message":"The exchange forbids it.","country":"BR"})");
        QVERIFY(!no.ok());
        QCOMPARE(no.status, QStringLiteral("not_available"));
        QCOMPARE(no.message, QStringLiteral("The exchange forbids it."));
        QCOMPARE(no.country, QStringLiteral("BR"));
        QCOMPARE(exchange::default_underlying(no), QString());
        QCOMPARE(exchange::parse_underlyings("nonsense").status, QStringLiteral("parse_error"));
        QCOMPARE(exchange::parse_futures(QByteArray()).status, QStringLiteral("parse_error"));
    }

    void futures() {
        const auto list = exchange::parse_futures(fixture("taiwan_futures_sample.json"));
        QVERIFY(list.ok());
        const auto roots = exchange::futures_roots(list);
        QCOMPARE(roots.size(), 3);
        QCOMPARE(roots.first().first, QStringLiteral("TX"));
        QCOMPARE(roots.first().second, QStringLiteral("TAIEX futures"));

        const mk::FuturesCurve c = exchange::futures_curve(list, QStringLiteral("tx"));
        QVERIFY(c.ok());
        QVERIFY(c.foreign());
        QCOMPARE(c.root, QStringLiteral("TW:TX"));
        QCOMPARE(c.currency, QStringLiteral("TWD"));
        QCOMPARE(c.multiplier, 200.0);
        QCOMPARE(c.contracts.size(), 4);
        const mk::FuturesContract& front = c.contracts.first();
        QCOMPARE(front.symbol, QStringLiteral("TX 2027-01"));
        QCOMPARE(front.expiry, QDate(2027, 1, 20));
        QCOMPARE(front.date, QDate(2026, 12, 24));
        QVERIFY(front.settled);
        QCOMPARE(front.last, 38287.0);
        QCOMPARE(front.traded, 38306.0);
        QCOMPARE(front.change, 942.0);
        double a = 0, b = 0;
        QVERIFY(mk::same_session_prices(front, c.contracts.at(1), &a, &b));
        QCOMPARE(b, 38434.0);

        // Without a last trading day the month still counts.
        const mk::FuturesCurve gold = exchange::futures_curve(list, QStringLiteral("GDF"));
        QVERIFY(gold.ok());
        QVERIFY(!gold.contracts.first().expiry.isValid());
        QVERIFY(!exchange::futures_curve(list, QStringLiteral("CL")).ok());
    }

    void taiex_chain() {
        const mk::FreeChain c = analysed(fixture("twii_chain_taifex_sample.json"));
        QVERIFY(c.ok());
        QVERIFY(c.foreign());
        QCOMPARE(c.country, QStringLiteral("TW"));
        QCOMPARE(c.currency, QStringLiteral("TWD"));
        QCOMPARE(c.delay, QStringLiteral("end of day of 2026-12-24"));
        QCOMPARE(c.multiplier, 50.0);
        QCOMPARE(c.basis, mk::PriceBasis::Settlement);
        QCOMPARE(exchange::quote_clock(c), QStringLiteral("24 Dec 13:45 Taipei"));
        QCOMPARE(c.expiries.size(), 3);
        // From 13:45 to 13:30 in Taipei, 27 days later: not to the close of New York.
        QCOMPARE(c.expiries.at(1).date, QDate(2027, 1, 20));
        QVERIFY(std::fabs(c.expiries.at(1).years * 365.0 - (27.0 - 0.25 / 24.0)) < 1e-6);
        QCOMPARE(c.expiries.at(1).days, 27);
        for (const mk::FreeExpiry& x : c.expiries) {
            QVERIFY(x.forward_from_parity);
            QVERIFY(std::fabs(x.forward / c.spot - 1.0) < 0.03);
            QVERIFY2(x.smile.atm_iv > 0.10 && x.smile.atm_iv < 0.60, qPrintable(QString::number(x.smile.atm_iv)));
        }
        // The forward of the options is the future of the same day.
        const auto futures = exchange::futures_curve(exchange::parse_futures(fixture("taiwan_futures_sample.json")),
                                                     QStringLiteral("TX"));
        QVERIFY(std::fabs(c.expiries.at(1).forward / futures.contracts.first().last - 1.0) < 0.002);
        // Every contract is valued at its settlement price, also those that did not trade.
        for (const mk::FreeOptionQuote& q : c.quotes)
            QCOMPARE(q.mid, q.settle);
    }

    void every_exchange_has_a_clock() {
        const QHash<QString, QTime> ends = {
            {QStringLiteral("TW"), QTime(13, 30)}, {QStringLiteral("CN"), QTime(15, 0)},
            {QStringLiteral("RU"), QTime(18, 50)}, {QStringLiteral("DE"), QTime(17, 30)},
            {QStringLiteral("FR"), QTime(17, 30)}, {QStringLiteral("IT"), QTime(17, 30)},
            {QStringLiteral("ES"), QTime(17, 30)}, {QStringLiteral("GB"), QTime(16, 30)},
            {QStringLiteral("TR"), QTime(18, 0)}};
        for (auto it = ends.cbegin(); it != ends.cend(); ++it) {
            mk::FreeChain c;
            c.country = it.key();
            c.expiries.resize(1);
            c.expiries[0].date = QDate(2027, 1, 15);
            exchange::set_clock(c);
            QVERIFY2(c.time_zone.isValid(), qPrintable(it.key()));
            const QDateTime end = c.expiries.first().last_trade.toTimeZone(c.time_zone);
            QCOMPARE(end.date(), QDate(2027, 1, 15));
            QCOMPARE(end.time(), it.value());
        }
        // The DAX options end with the auction at one o'clock.
        mk::FreeChain dax;
        dax.country = QStringLiteral("DE");
        dax.symbol = QStringLiteral("^GDAXI");
        dax.expiries.resize(1);
        dax.expiries[0].date = QDate(2027, 1, 15);
        exchange::set_clock(dax);
        QCOMPARE(dax.expiries.first().last_trade, QDateTime(QDate(2027, 1, 15), QTime(12, 0), QTimeZone::UTC));
    }

    void lira_rate_from_parity() {
        const Terms t;
        const mk::FreeChain c = analysed(reply(t));
        QCOMPARE(c.basis, mk::PriceBasis::Settlement);
        QVERIFY(c.rates_known);
        for (const mk::FreeExpiry& x : c.expiries) {
            QVERIFY(x.rate_from_parity);
            QVERIFY2(std::fabs(x.rate - t.rate) < 1e-6, qPrintable(QString::number(x.rate)));
            QVERIFY(std::fabs(x.carry_q - t.carry) < 1e-6);
            QVERIFY(std::fabs(x.smile.atm_iv - t.sigma) < 1e-4);
        }
        for (const mk::FreeOptionQuote& q : c.quotes) {
            QVERIFY(std::fabs(q.iv - t.sigma) < 1e-6);
            const models::Greeks g =
                models::bsm_full(q.is_call, t.spot, q.strike, c.expiries.at(q.expiry).years, t.rate, t.carry, t.sigma);
            QVERIFY(std::fabs(q.delta - g.delta) < 1e-6);
            QVERIFY(std::fabs(q.theta - g.theta / 365.0) < 1e-6);
        }
    }

    void american_exercise() {
        Terms t;
        t.symbol = "SAP.DE";
        t.country = "DE";
        t.style = "american";
        t.spot = 190.0;
        t.rate = 0.02;
        t.carry = 0.0;
        t.sigma = 0.28;
        const mk::FreeChain c = analysed(reply(t));
        QCOMPARE(c.style, QStringLiteral("american"));
        for (const mk::FreeOptionQuote& q : c.quotes)
            if (std::fabs(q.strike / t.spot - 1.0) < 0.1)
                QVERIFY2(std::fabs(q.iv - t.sigma) < 0.01, qPrintable(QString::number(q.iv)));
    }

    void last_trades_and_missing_spot() {
        // Without settlement prices only what traded that day has a price.
        const mk::FreeChain c = analysed(reply(Terms{}, false));
        QCOMPARE(c.basis, mk::PriceBasis::Last);
        for (const mk::FreeOptionQuote& q : c.quotes)
            QCOMPARE(std::isfinite(q.mid), q.is_call);
        // No put prices, no parity: nothing is discounted, and the page can say so.
        QVERIFY(!c.rates_known);
        QCOMPARE(c.expiries.first().rate, 0.0);

        QJsonObject o = QJsonDocument::fromJson(reply(Terms{})).object();
        QJsonObject u = o.value(QStringLiteral("underlying")).toObject();
        u.insert(QStringLiteral("price"), QJsonValue());
        o.insert(QStringLiteral("underlying"), u);
        o.insert(QStringLiteral("multiplier"), QJsonValue());
        const mk::FreeChain blind = analysed(QJsonDocument(o).toJson());
        QVERIFY(blind.spot_from_options);
        QVERIFY(std::fabs(blind.spot - 140.0 * std::exp((0.38 - 0.02) * years_to(kExpiries[0]))) < 0.01);
        QCOMPARE(blind.multiplier, 0.0);
        QCOMPARE(blind.contract_size(), 1.0);
    }

    void us_chain_is_untouched() {
        const mk::FreeChain c = mk::parse_free_chain(fixture("spy_chain_cboe_sample.json"));
        QVERIFY(c.ok());
        QVERIFY(!c.foreign());
        QCOMPARE(c.basis, mk::PriceBasis::Mid);
        QCOMPARE(c.multiplier, 100.0);
        QVERIFY(c.delay.isEmpty());
        QVERIFY(!c.time_zone.isValid());
    }

    void options_tab_band() {
        const mk::FreeChain c = analysed(fixture("twii_chain_taifex_sample.json"));
        const auto view = fincept::screens::exchange_chain_view(c, QStringLiteral("2027-01-20"), 5);
        QCOMPARE(view.expiration, QStringLiteral("2027-01-20"));
        QCOMPARE(view.expirations.size(), 3);
        QCOMPARE(view.contracts.size(), 22); // calls and puts of 5 + 1 + 5 strikes
        QVERIFY(view.greeks_available);
        QCOMPARE(view.underlying.symbol, QStringLiteral("^TWII"));
        for (const auto& k : view.contracts) {
            QVERIFY(std::fabs(k.strike - c.spot) < 6 * 400.0);
            QCOMPARE(k.expiration, view.expiration);
            QVERIFY(k.iv > 0 && k.last == k.mid); // the settlement price
        }
        // The nearest expiry when none was chosen; a wide band ends with the chain.
        const auto all = fincept::screens::exchange_chain_view(c, QString(), 500);
        QCOMPARE(all.expiration, QStringLiteral("2026-12-30"));
        QCOMPARE(all.contracts.size(), c.count(0));
        QVERIFY(fincept::screens::exchange_chain_view(mk::FreeChain{}, QString(), 5).contracts.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestExchangeOptions)
#include "tst_exchange_options.moc"
