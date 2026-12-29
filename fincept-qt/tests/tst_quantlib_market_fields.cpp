// tst_quantlib_market_fields.cpp — what the market fills into a QuantLib request
// (src/services/quantlib/QuantLibMarketFields.h): which fields, with what, and when not; and what the form
// says about it (src/screens/quantlib/QuantLibMarketText.h).

#include "screens/quantlib/QuantLibMarketText.h"
#include "services/quantlib/QuantLibMarketFields.h"

#include <QJsonDocument>
#include <QTest>

#include <cmath>

using namespace fincept::services;
using fincept::screens::mark_hint;
using fincept::screens::mark_tip;

namespace {

QJsonObject json(const char* text) {
    return QJsonDocument::fromJson(text).object();
}

const char* const kVanilla = R"({"spot":100,"strike":105,"risk_free_rate":0.05,"volatility":0.2,
                                 "time_to_maturity":1.0,"option_type":"call"})";
const char* const kBarrier = R"({"spot":100,"strike":105,"risk_free_rate":0.05,"dividend_yield":0.0,"volatility":0.2,
                                 "n_steps":100,"barrier":110,"rebate":0.0})";
const char* const kFx = R"({"spot":100,"strike":100,"domestic_rate":0.05,"foreign_rate":0.03,"volatility":0.2})";

MarketInputs share() {
    MarketInputs in;
    in.symbol = QStringLiteral("AAPL");
    in.spot = 229.87;
    in.currency = QStringLiteral("USD");
    in.spot_at = QDateTime(QDate(2026, 12, 28), QTime(20, 0), QTimeZone::UTC);
    in.volatility = 0.241349;
    in.moves = 251;
    in.rate.value = 0.0432;
    in.rate.label = QStringLiteral("US 10Y Treasury (^TNX)");
    in.rate.as_of = QStringLiteral("2026-12-26");
    return in;
}

QJsonObject values(const MarketFill& fill) {
    QJsonObject o;
    for (const auto& [key, mark] : fill.fields)
        o.insert(key, mark.value);
    return o;
}

QStringList keys(const QVector<MarketField>& fields) {
    QStringList out;
    for (const MarketField& f : fields)
        out << f.key;
    return out;
}

} // namespace

class TstQuantLibMarketFields : public QObject {
    Q_OBJECT
  private slots:
    void which_fields();
    void an_option_on_a_share();
    void the_strike_moves_with_the_spot();
    void models_with_jumps_keep_their_volatility();
    void the_price_of_the_option_is_not_known();
    void a_currency_pair();
    void what_has_no_price_to_buy_at();
    void without_a_price_nothing_is_filled();
    void what_is_missing_is_said();
    void volatility_of_a_year();
    void volatility_needs_enough_clean_days();
    void strikes_people_write();
    void a_mark_survives_the_disk();
    void notes_say_when();
};

void TstQuantLibMarketFields::which_fields() {
    QCOMPARE(keys(market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla))),
             (QStringList{"spot", "strike", "volatility", "risk_free_rate"}));
    QCOMPARE(keys(market_fields(QStringLiteral("stochastic/gbm/simulate"),
                                json(R"({"S0":100,"mu":0.05,"sigma":0.2,"T":1.0,"n_paths":3})"))),
             (QStringList{"S0", "sigma"}));
    // Heston: the volatility of the variance is no volatility of the share.
    QCOMPARE(keys(market_fields(QStringLiteral("models/heston/price"),
                                json(R"({"S0":100,"v0":0.04,"r":0.05,"theta":0.04,"sigma_v":0.3,"strike":100})"))),
             (QStringList{"S0", "strike", "r"}));
    // No asset of its own, one side of two quotes of a moment, or lists.
    for (const char* other : {R"({"forward":100,"strike":105,"volatility":0.2})", R"({"mu":0.0,"sigma":1.0})",
                              R"({"spot":100,"futures":101.0})", R"({"spot":[100,101],"strike":105})", R"({})"})
        QVERIFY2(market_fields(QStringLiteral("x"), json(other)).isEmpty(), other);
}

void TstQuantLibMarketFields::an_option_on_a_share() {
    const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), share());
    QVERIFY(fill.problems.isEmpty());
    const QJsonObject v = values(fill);
    QCOMPARE(v.value("spot").toDouble(), 229.87);
    QCOMPARE(v.value("strike").toDouble(), 241.0); // 105 % of the spot
    QCOMPARE(v.value("volatility").toDouble(), 0.2413);
    QCOMPARE(v.value("risk_free_rate").toDouble(), 0.0432);
    QCOMPARE(v.size(), 4); // time and type are the user's
}

void TstQuantLibMarketFields::the_strike_moves_with_the_spot() {
    // Left at 110, the barrier would lie far below a share at 229.87: knocked out before it began.
    const QJsonObject v =
        values(fill_market_fields(QStringLiteral("pricing/binomial/barrier"), json(kBarrier), share()));
    QCOMPARE(v.value("strike").toDouble(), 241.0);
    QCOMPARE(v.value("barrier").toDouble(), 253.0);
    MarketInputs cheap = share();
    cheap.spot = 0.0834;
    QCOMPARE(values(fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), cheap))
                 .value("strike")
                 .toDouble(),
             0.0876);
}

void TstQuantLibMarketFields::models_with_jumps_keep_their_volatility() {
    for (const char* model : {R"({"S":100,"K":100,"T":1.0,"r":0.05,"sigma":0.2,"lambda_jump":0.5,"mu_jump":-0.05})",
                              R"({"S":100,"K":100,"T":1.0,"r":0.05,"sigma":0.2,"theta_vg":-0.1,"nu":0.4})",
                              R"({"S0":100,"mu":0.05,"sigma":0.2,"lam":0.5,"jump_mean":0.0})"}) {
        const MarketFill fill = fill_market_fields(QStringLiteral("models/x"), json(model), share());
        QVERIFY2(!values(fill).contains("sigma"), model);
        QVERIFY(!fill.fields.isEmpty());
    }
}

void TstQuantLibMarketFields::the_price_of_the_option_is_not_known() {
    const QJsonObject example =
        json(R"({"spot":100,"strike":105,"risk_free_rate":0.05,"time_to_maturity":1.0,"market_price":8.0})");
    const auto fields = market_fields(QStringLiteral("pricing/bs/implied-vol"), example);
    QVERIFY(has_role(fields, MarketRole::OptionPrice));
    const QJsonObject v = values(fill_market_fields(QStringLiteral("pricing/bs/implied-vol"), example, share()));
    QVERIFY(v.contains("market_price") && v.value("market_price").isNull()); // 8 is no price for this option
}

void TstQuantLibMarketFields::a_currency_pair() {
    QCOMPARE(pair_currencies(QStringLiteral("EURUSD=X")), (QPair<QString, QString>{"EUR", "USD"}));
    QCOMPARE(pair_currencies(QStringLiteral("jpy=x")), (QPair<QString, QString>{"USD", "JPY"}));
    for (const char* none : {"AAPL", "BTC-USD", "=X", "EURUSD", "EUR1SD=X", "GC=F"})
        QVERIFY2(pair_currencies(QString::fromLatin1(none)).first.isEmpty(), none);

    MarketInputs in = share();
    in.symbol = QStringLiteral("EURUSD=X");
    in.spot = 1.0834;
    in.volatility = 0.0712;
    in.foreign.value = 0.0265;
    in.foreign.label = QStringLiteral("OECD 10Y government yield");
    const QString fx = QStringLiteral("instruments/fx/garman-kohlhagen");
    const QJsonObject v = values(fill_market_fields(fx, json(kFx), in));
    QCOMPARE(v.value("domestic_rate").toDouble(), 0.0432); // of the dollar
    QCOMPARE(v.value("foreign_rate").toDouble(), 0.0265);  // of the euro
    QCOMPARE(v.value("strike").toDouble(), 1.08);

    // One interest rate for two currencies would price it wrong.
    const MarketFill plain = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in);
    QVERIFY(plain.fields.isEmpty());
    QVERIFY(plain.problems.value(0).contains(fx));
    // Paths of the price need none.
    QVERIFY(!fill_market_fields(QStringLiteral("stochastic/gbm/simulate"), json(R"({"S0":100,"sigma":0.2})"), in)
                 .fields.isEmpty());
    // And a share is no pair.
    QVERIFY(fill_market_fields(fx, json(kFx), share()).fields.isEmpty());
}

void TstQuantLibMarketFields::what_has_no_price_to_buy_at() {
    for (const char* symbol : {"^TNX", "^VIX", "^INDIAVIX"}) {
        MarketInputs in = share();
        in.symbol = QString::fromLatin1(symbol);
        const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in);
        QVERIFY2(fill.fields.isEmpty() && fill.problems.size() == 1, symbol);
    }
}

void TstQuantLibMarketFields::without_a_price_nothing_is_filled() {
    for (const double spot : {std::nan(""), 0.0, -3.0, double(INFINITY)}) {
        MarketInputs in = share();
        in.spot = spot;
        in.spot_problem = QStringLiteral("not found");
        const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in);
        QVERIFY(fill.fields.isEmpty()); // the volatility of a share beside a spot of 100 is no option of its
        QVERIFY(fill.problems.value(0).contains(QStringLiteral("not found")));
    }
}

void TstQuantLibMarketFields::what_is_missing_is_said() {
    MarketInputs in = share();
    in.volatility = std::nan("");
    in.volatility_problem = QStringLiteral("too young");
    in.rate.value = std::nan("");
    in.rate.problem = QStringLiteral("offline");
    const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in);
    QCOMPARE(values(fill).keys(), (QStringList{"spot", "strike"}));
    QCOMPARE(fill.problems.size(), 2);
    QVERIFY(fill.problems.join(' ').contains(QStringLiteral("too young")));
    QVERIFY(fill.problems.join(' ').contains(QStringLiteral("offline")));
    in.rate.value = 0; // a rate of zero is a rate
    QVERIFY(
        values(fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in)).contains("risk_free_rate"));
    in.rate.value = -0.005; // and so is a negative one
    QCOMPARE(values(fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), in))
                 .value("risk_free_rate")
                 .toDouble(),
             -0.005);
}

void TstQuantLibMarketFields::volatility_of_a_year() {
    // Up and down by one per cent in turn: a standard deviation of 1 % (n − 1: a little more) a day.
    QVector<double> closes{100};
    for (int i = 0; i < 252; ++i)
        closes << closes.last() * std::exp(i % 2 == 0 ? 0.01 : -0.01);
    int moves = 0;
    QString problem;
    const double v = yearly_volatility(closes, false, &moves, &problem);
    QVERIFY(problem.isEmpty());
    QCOMPARE(moves, 252);
    QVERIFY(std::abs(v - 0.01 * std::sqrt(252.0 * 252 / 251)) < 1e-12);
    const double coin = yearly_volatility(closes, true, &moves, &problem);
    QVERIFY(std::abs(coin / v - std::sqrt(365.0 / 252)) < 1e-12);
}

void TstQuantLibMarketFields::volatility_needs_enough_clean_days() {
    int moves = 0;
    QString problem;
    QVERIFY(std::isnan(yearly_volatility({}, false, &moves, &problem)) && !problem.isEmpty());
    problem.clear();
    QVERIFY(std::isnan(yearly_volatility(QVector<double>(60, 100.0), false, &moves, &problem))); // 59 moves
    QVERIFY(!problem.isEmpty());

    QVector<double> closes;
    for (int i = 0; i < 100; ++i)
        closes << 100 + i % 3;
    closes[10] = 0; // a day without a price
    closes[20] = std::nan("");
    problem.clear();
    QVERIFY(yearly_volatility(closes, false, &moves, &problem) > 0);
    QCOMPARE(moves, 97);
    for (int i = 50; i < 100; ++i)
        closes[i] /= 2; // a split nobody adjusted for
    QVERIFY(std::isnan(yearly_volatility(closes, false, &moves, &problem)));
    QVERIFY(problem.contains(QStringLiteral("split")));
}

void TstQuantLibMarketFields::strikes_people_write() {
    QCOMPARE(round_strike(241.3635), 241.0);
    QCOMPARE(round_strike(67462.5), 67500.0);
    QCOMPARE(round_strike(1.13757), 1.14);
    QCOMPARE(round_strike(0.00012345), 0.000123);
    QCOMPARE(round_strike(99.95), 100.0);
    QCOMPARE(round_strike(0.0), 0.0);
}

void TstQuantLibMarketFields::a_mark_survives_the_disk() {
    const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), share());
    for (const auto& [key, mark] : fill.fields) {
        const QByteArray stored = QJsonDocument(mark.to_json()).toJson();
        const MarketMark back = MarketMark::from_json(QJsonDocument::fromJson(stored).object());
        QCOMPARE(back.value, mark.value);
        QCOMPARE(int(back.role), int(mark.role));
        QCOMPARE(back.symbol, mark.symbol);
        QCOMPARE(back.as_of, mark.as_of);
        QCOMPARE(back.moves, mark.moves);
        QCOMPARE(mark_tip(back), mark_tip(mark));
    }
    MarketMark::from_json(json(R"({"role": 99, "value": []})")); // an odd file does no harm
    QCOMPARE(int(MarketMark::from_json(json(R"({"role": -4})")).role), 0);
}

void TstQuantLibMarketFields::notes_say_when() {
    const MarketFill fill = fill_market_fields(QStringLiteral("pricing/bs/price"), json(kVanilla), share());
    const MarketMark spot = fill.fields[0].second;
    const QDateTime same_day = share().spot_at.addSecs(60);
    QVERIFY(mark_hint(spot, same_day).startsWith(QStringLiteral("AAPL · ")));
    QVERIFY(mark_hint(spot, same_day) != mark_hint(spot, same_day.addDays(7))); // then the day, not the clock
    QVERIFY(mark_tip(spot).contains(QStringLiteral("USD")));
    QVERIFY(mark_tip(fill.fields[2].second).contains(QStringLiteral("251")));
    const MarketMark rate = fill.fields[3].second;
    QVERIFY(mark_tip(rate).contains(QStringLiteral("2026-12-26")));
    MarketMark old = rate;
    old.check = true;
    QVERIFY(mark_hint(old, same_day) != mark_hint(rate, same_day));
}

QTEST_GUILESS_MAIN(TstQuantLibMarketFields)
#include "tst_quantlib_market_fields.moc"
