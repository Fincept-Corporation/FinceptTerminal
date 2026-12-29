// Unit tests for src/core/market/VenueRules: lots, price steps, daily limits, when bought shares can
// be sold, settlement and costs, each against a worked example of the exchange or the tax office
// (sources in docs/COUNTRY_COVERAGE.md, "Trading rules").

#include "core/market/MarketSessions.h"
#include "core/market/VenueRules.h"

#include <QTest>
#include <QTimeZone>

using namespace fincept::core::market;

namespace {
using Kind = Listing::Kind;

Listing listed(const QString& symbol, Kind kind = Kind::Share) {
    Listing l;
    l.symbol = symbol;
    l.kind = kind;
    return l;
}
VenueTrade trade(bool buy, double quantity, double price, QDate day = QDate(2026, 12, 28)) {
    VenueTrade t;
    t.buy = buy;
    t.quantity = quantity;
    t.price = price;
    t.day = day;
    return t;
}
const QDate kToday(2026, 12, 28);

bool near(double a, double b) {
    return std::abs(a - b) < 1e-6 * std::max(1.0, std::abs(b));
}
} // namespace

class TstVenueRules : public QObject {
    Q_OBJECT
  private slots:
    void not_covered_is_unknown();
    void lots_data();
    void lots();
    void selling_an_odd_rest();
    void own_lot_and_step();
    void steps_data();
    void steps();
    void kinds_of_funds();
    void step_changes();
    void limits_data();
    void limits();
    void limits_do_not_apply_to_a_new_listing();
    void limits_not_certain();
    void sellable();
    void short_sales();
    void settlement();
    void costs_data();
    void costs();
    void costs_certain();
    void london_in_pence();
    void day_trades();
    void sample_commissions();
    void every_covered_venue_answers();
};

void TstVenueRules::not_covered_is_unknown() {
    // The US and India have their own rules in src/trading.
    for (const QString& s : {QStringLiteral("AAPL"), QStringLiteral("RELIANCE.NS"), QStringLiteral("7203.T"),
                             QStringLiteral("BTC-USD"), QStringLiteral("EURUSD=X"), QStringLiteral("900901.SS"),
                             QStringLiteral("000001.SS"), QString()}) {
        const Listing l = listed(s, Kind::Unknown);
        QVERIFY2(!board_lot(l, 10), qPrintable(s));
        QCOMPARE(quantity_fits(l, true, 7), OrderFit::Unknown);
        QVERIFY(!price_step(l, 10, kToday));
        QCOMPARE(price_fits(l, 10.123, kToday), OrderFit::Unknown);
        QCOMPARE(day_limits(l, 10, kToday).state, DayLimits::State::Unknown);
        QVERIFY(!sellable_from(l, QDateTime::currentDateTimeUtc()));
        QCOMPARE(short_sale(l), ShortSale::Unknown);
        QVERIFY(!settlement_days(l, kToday));
        QVERIFY(!trade_costs(l, trade(true, 100, 10)));
        QVERIFY(!sample_commission(l, 1000));
    }
}

void TstVenueRules::lots_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<double>("quantity");
    QTest::addColumn<double>("last");
    QTest::addColumn<int>("fit");
    const auto row = [](const char* name, const char* symbol, double q, double last, OrderFit fit) {
        QTest::newRow(name) << QString::fromLatin1(symbol) << q << last << int(fit);
    };
    row("Jakarta lot", "BBCA.JK", 300, 8000, OrderFit::Fits);
    row("Jakarta odd", "BBCA.JK", 150, 8000, OrderFit::Refused);
    row("Shanghai lot", "600519.SS", 100, 1400, OrderFit::Fits);
    row("Shanghai odd", "600519.SS", 50, 1400, OrderFit::Refused);
    row("STAR from 200 on", "688981.SS", 201, 90, OrderFit::Fits);
    row("STAR below 200", "688981.SS", 100, 90, OrderFit::Refused);
    row("Hong Kong, lot not known", "0700.HK", 100, 600, OrderFit::Unknown);
    row("Taipei lot", "2330.TW", 2000, 1500, OrderFit::Fits);
    row("Taipei odd lot", "2330.TW", 10, 1500, OrderFit::OddLot);
    row("Taipei mixed", "2330.TW", 1500, 1500, OrderFit::OddLot);
    row("Seoul", "005930.KS", 1, 100000, OrderFit::Fits);
    row("Sao Paulo lot", "PETR4.SA", 200, 30, OrderFit::Fits);
    row("Sao Paulo odd lot", "PETR4.SA", 7, 30, OrderFit::OddLot);
    row("Toronto, a dollar", "SHOP.TO", 100, 1, OrderFit::Fits);
    row("Toronto, below a dollar", "XYZ.TO", 100, 0.99, OrderFit::OddLot);
    row("Toronto, below ten cents", "XYZ.V", 1000, 0.05, OrderFit::Fits);
    row("London", "VOD.L", 1, 100, OrderFit::Fits);
    row("Paris", "AC.PA", 3, 45, OrderFit::Fits);
    row("Istanbul", "THYAO.IS", 5, 300, OrderFit::Fits);
    row("Sydney", "BHP.AX", 20, 45, OrderFit::Fits);
    row("Sydney, first purchase too small", "BHP.AX", 10, 45, OrderFit::Refused);
    row("Singapore lot", "S51.SI", 100, 3, OrderFit::Fits);
    row("Singapore, lot of ten", "D05.SI", 10, 50, OrderFit::Fits);
    row("Singapore, single shares", "D05.SI", 5, 50, OrderFit::OddLot);
    row("Kuala Lumpur lot", "1155.KL", 100, 10, OrderFit::Fits);
    row("Kuala Lumpur odd lot", "1155.KL", 30, 10, OrderFit::OddLot);
    row("Ho Chi Minh City odd lot", "FPT.VN", 50, 100000, OrderFit::OddLot);
    row("a part of a share", "AC.PA", 0.5, 45, OrderFit::Refused);
    row("nothing", "AC.PA", 0, 45, OrderFit::Refused);
}

void TstVenueRules::lots() {
    QFETCH(QString, symbol);
    QFETCH(double, quantity);
    QFETCH(double, last);
    QFETCH(int, fit);
    QCOMPARE(int(quantity_fits(listed(symbol), true, quantity, 0, last)), fit);
}

void TstVenueRules::selling_an_odd_rest() {
    // Shanghai: what is left of a holding after full lots goes in one order.
    const Listing cn = listed(QStringLiteral("600519.SS"));
    QCOMPARE(quantity_fits(cn, false, 30, 130), OrderFit::Fits);
    QCOMPARE(quantity_fits(cn, false, 130, 130), OrderFit::Fits);
    QCOMPARE(quantity_fits(cn, false, 20, 130), OrderFit::Refused);
    QCOMPARE(quantity_fits(cn, false, 30), OrderFit::Unknown); // how many are held was not said
    const Listing star = listed(QStringLiteral("688981.SS"));
    QCOMPARE(quantity_fits(star, false, 150, 150), OrderFit::Fits);
    QCOMPARE(quantity_fits(star, false, 150, 400), OrderFit::Refused);
    // Jakarta: only outside the order book.
    QCOMPARE(quantity_fits(listed(QStringLiteral("BBCA.JK")), false, 30, 130), OrderFit::OddLot);
    // Sydney's minimum is for the first purchase only.
    QCOMPARE(quantity_fits(listed(QStringLiteral("BHP.AX")), true, 2, 20, 45), OrderFit::Fits);
}

void TstVenueRules::own_lot_and_step() {
    Listing hk = listed(QStringLiteral("0005.HK"));
    hk.lot = 400;
    QCOMPARE(quantity_fits(hk, true, 800), OrderFit::Fits);
    QCOMPARE(quantity_fits(hk, true, 500), OrderFit::OddLot);
    Listing moscow = listed(QStringLiteral("SBER.ME"));
    QCOMPARE(price_fits(moscow, 300.123, kToday), OrderFit::Unknown);
    moscow.price_step = 0.01;
    moscow.lot = 1;
    QCOMPARE(price_fits(moscow, 300.12, kToday), OrderFit::Fits);
    QCOMPARE(price_fits(moscow, 300.123, kToday), OrderFit::Refused);
    QCOMPARE(day_limits(moscow, 300, kToday).state, DayLimits::State::Unknown); // differs from share to share
}

void TstVenueRules::steps_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<double>("price");
    QTest::addColumn<double>("step"); // 0: not known
    QTest::addColumn<double>("off");  // a price that is refused
    const auto row = [](const char* name, const char* symbol, double price, double step, double off) {
        QTest::newRow(name) << QString::fromLatin1(symbol) << price << step << off;
    };
    row("Jakarta 199", "GOTO.JK", 199, 1, 198.5);
    row("Jakarta 200", "GOTO.JK", 200, 2, 201);
    row("Jakarta 8,000", "BBCA.JK", 8000, 25, 8012);
    row("Shanghai", "600519.SS", 1400.01, 0.01, 1400.005);
    row("Shanghai fund", "510300.SS", 4.123, 0.001, 4.1235);
    row("Hong Kong 0.25", "0700.HK", 0.25, 0.001, 0.2505);
    row("Hong Kong 10", "0700.HK", 10, 0.005, 9.998);
    row("Hong Kong 20.00", "0700.HK", 20, 0.01, 19.995);
    row("Hong Kong 600", "0700.HK", 600.5, 0.5, 600.2);
    row("Taipei 1,500", "2330.TW", 1500, 5, 1501);
    row("Taipei fund", "0050.TW", 60.05, 0.05, 60.01);
    row("Seoul 100,000", "005930.KS", 100000, 100, 100050);
    row("Seoul 500,000", "207940.KS", 500000, 1000, 500500);
    row("Ho Chi Minh City", "FPT.VN", 49950, 50, 49960);
    row("Ho Chi Minh City 50,000", "FPT.VN", 50000, 100, 50050);
    row("Sao Paulo", "PETR4.SA", 30.01, 0.01, 30.005);
    row("Toronto", "SHOP.TO", 0.495, 0.005, 0.492);
    row("Istanbul 300", "THYAO.IS", 300.25, 0.25, 300.1);
    row("Istanbul 2,500", "KOZAL.IS", 2502.5, 2.5, 2501);
    row("Sydney", "BHP.AX", 1.995, 0.005, 1.992);
    row("Singapore", "S51.SI", 0.995, 0.005, 0.992);
    row("Kuala Lumpur", "1155.KL", 10.02, 0.02, 10.01);
    row("a quote as a 32-bit float", "600519.SS", double(1243.88f), 0.01, 1243.885);
}

void TstVenueRules::steps() {
    QFETCH(QString, symbol);
    QFETCH(double, price);
    QFETCH(double, step);
    QFETCH(double, off);
    const Listing l = listed(symbol, symbol.startsWith(QLatin1String("0050")) ? Kind::Fund : Kind::Share);
    const auto got = price_step(l, price, kToday);
    QVERIFY(got);
    QVERIFY2(near(*got, step), qPrintable(QString::number(*got)));
    QCOMPARE(price_fits(l, price, kToday), OrderFit::Fits);
    QCOMPARE(price_fits(l, off, kToday), OrderFit::Refused);
}

void TstVenueRules::kinds_of_funds() {
    // 26 rupiah steps would be wrong for a fund, and right for no share: only "unknown" is honest.
    QCOMPARE(price_fits(listed(QStringLiteral("XIIT.JK"), Kind::Fund), 8012, kToday), OrderFit::Fits);
    QCOMPARE(price_fits(listed(QStringLiteral("XIIT.JK"), Kind::Unknown), 8012, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(listed(QStringLiteral("BBCA.JK"), Kind::Unknown), 8012.5, kToday), OrderFit::Refused);
    // Hong Kong's bond funds go in steps of 0.05, the others at that price in 0.02.
    QCOMPARE(price_fits(listed(QStringLiteral("2819.HK"), Kind::Fund), 99.05, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(listed(QStringLiteral("2800.HK"), Kind::Fund), 25.02, kToday), OrderFit::Fits);
    QCOMPARE(price_fits(listed(QStringLiteral("2800.HK"), Kind::Fund), 25.01, kToday), OrderFit::Refused);
    // Europe: the step depends on how often the share trades, but none is finer than the last column.
    const Listing paris = listed(QStringLiteral("AC.PA"));
    QVERIFY(!price_step(paris, 45, kToday));
    QCOMPARE(price_fits(paris, 45.12, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(paris, 45.123, kToday), OrderFit::Refused);
    // 5 is no multiple of 2: a London share at 125.45p goes in steps of 0.05, a busier one in 0.02.
    QCOMPARE(price_fits(listed(QStringLiteral("VOD.L")), 125.45, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(listed(QStringLiteral("VOD.L")), 125.42, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(listed(QStringLiteral("VOD.L")), 125.41, kToday), OrderFit::Refused);
    QCOMPARE(price_fits(listed(QStringLiteral("AC.PA"), Kind::Unknown), 45.123, kToday), OrderFit::Unknown);
    QCOMPARE(price_fits(listed(QStringLiteral("CAC.PA"), Kind::Fund), 75.123, kToday), OrderFit::Unknown);
}

void TstVenueRules::step_changes() {
    const Listing hk = listed(QStringLiteral("0700.HK"));
    QVERIFY(near(*price_step(hk, 5, QDate(2026, 8, 2)), 0.01));
    QVERIFY(near(*price_step(hk, 5, QDate(2026, 8, 3)), 0.005));
    QVERIFY(!price_step(hk, 5, QDate(2025, 8, 3))); // before the first table we have
    const Listing tw = listed(QStringLiteral("2330.TW"));
    QVERIFY(near(*price_step(tw, 1500, QDate(2027, 7, 4)), 5));
    QVERIFY(near(*price_step(tw, 1500, QDate(2027, 7, 5)), 1));
}

void TstVenueRules::limits_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<double>("reference");
    QTest::addColumn<QDate>("day");
    QTest::addColumn<double>("low");
    QTest::addColumn<double>("high");
    const auto row = [](const char* name, const char* symbol, double ref, double low, double high,
                        QDate day = QDate(2026, 12, 28)) {
        QTest::newRow(name) << QString::fromLatin1(symbol) << ref << day << low << high;
    };
    row("Shanghai, half up", "600000.SS", 10.05, 9.05, 11.06);
    row("Shanghai, a step at least", "600000.SS", 0.04, 0.03, 0.05);
    row("STAR", "688981.SS", 100, 80, 120);
    row("ChiNext", "300750.SZ", 250, 200, 300);
    row("Jakarta below 200", "GOTO.JK", 60, 56, 81);
    row("Jakarta 200", "GOTO.JK", 200, 186, 270);
    row("Jakarta above 200", "BBRI.JK", 4000, 3720, 5000);
    row("Jakarta above 5,000", "BBCA.JK", 8000, 7450, 9600);
    row("Jakarta up to 10", "GOTO.JK", 9, 8, 10);
    row("Jakarta 12", "GOTO.JK", 12, 11, 16);
    row("Jakarta in early October", "BBCA.JK", 8000, 6800, 9600, QDate(2026, 10, 5));
    row("Taipei, the exchange's example", "2330.TW", 40.6, 36.55, 44.65);
    row("Seoul, the exchange's example", "005930.KS", 9980, 6990, 12970);
    row("Ho Chi Minh City", "FPT.VN", 27350, 25450, 29250);
    row("Hanoi before the move", "SHS.HN", 0, 0, 0);
    row("Istanbul", "THYAO.IS", 302.5, 272.25, 332.75);
    row("Kuala Lumpur", "1155.KL", 10.36, 7.26, 13.46);
    row("Kuala Lumpur, 30 sen", "1155.KL", 0.1, 0.005, 0.4);
}

void TstVenueRules::limits() {
    QFETCH(QString, symbol);
    QFETCH(double, reference);
    QFETCH(QDate, day);
    QFETCH(double, low);
    QFETCH(double, high);
    if (symbol.endsWith(QLatin1String(".HN"))) { // no suffix of its own: by the exchange's name
        Listing l = listed(QStringLiteral("SHS"));
        l.exchange = QStringLiteral("HNX");
        const auto before = day_limits(l, 10000, QDate(2026, 12, 23));
        const auto after = day_limits(l, 10000, QDate(2026, 12, 28));
        QVERIFY(near(before.high, 11000) && near(before.low, 9000));
        QVERIFY(near(after.high, 10700) && near(after.low, 9300));
        return;
    }
    const auto got = day_limits(listed(symbol), reference, day);
    QCOMPARE(got.state, DayLimits::State::Known);
    QVERIFY2(near(got.low, low) && near(got.high, high), qPrintable(QString("%1 .. %2").arg(got.low).arg(got.high)));
}

void TstVenueRules::limits_do_not_apply_to_a_new_listing() {
    const Listing cn = listed(QStringLiteral("603999.SS"));
    QCOMPARE(day_limits(cn, 20, kToday, 19, 22).state, DayLimits::State::Known);
    QCOMPARE(day_limits(cn, 20, kToday, 19, 35).state, DayLimits::State::Unknown);
    QCOMPARE(day_limits(cn, 20, kToday, 15, 21).state, DayLimits::State::Unknown);
    QCOMPARE(day_limits(listed(QStringLiteral("AC.PA")), 45, kToday).state, DayLimits::State::None);
    // The last day Jakarta's present limits are announced for.
    const Listing id = listed(QStringLiteral("BBCA.JK"));
    QCOMPARE(day_limits(id, 8000, QDate(2027, 6, 30)).state, DayLimits::State::Known);
    QCOMPARE(day_limits(id, 8000, QDate(2027, 7, 1)).state, DayLimits::State::Unknown);
}

void TstVenueRules::limits_not_certain() {
    QVERIFY(day_limits(listed(QStringLiteral("600000.SS")), 10, kToday).certain);
    QVERIFY(day_limits(listed(QStringLiteral("2330.TW")), 1500, kToday).certain);
    QVERIFY(day_limits(listed(QStringLiteral("THYAO.IS"), Kind::Unknown), 300, kToday).certain);
    // Boards or funds with other limits that the code does not show.
    QVERIFY(!day_limits(listed(QStringLiteral("BBCA.JK")), 8000, kToday).certain);
    QVERIFY(!day_limits(listed(QStringLiteral("6547.TWO")), 100, kToday).certain);
    QVERIFY(!day_limits(listed(QStringLiteral("0050.TW")), 60, kToday).certain);
    QVERIFY(!day_limits(listed(QStringLiteral("005930.KS"), Kind::Unknown), 100000, kToday).certain);
}

void TstVenueRules::sellable() {
    // Shanghai: bought on the last day before the National Day holidays.
    const Listing cn = listed(QStringLiteral("600519.SS"));
    const QTimeZone shanghai("Asia/Shanghai");
    const auto venue = venue_by_code(QStringLiteral("SSE"));
    const QDateTime bought = QDateTime(QDate(2026, 9, 30), QTime(10, 0), shanghai).toUTC();
    const auto from = sellable_from(cn, bought);
    QVERIFY(from);
    const QDate next = from->toTimeZone(shanghai).date();
    QVERIFY(next > QDate(2026, 10, 1));
    QVERIFY(is_trading_day(*venue, next));
    for (QDate d(2026, 10, 1); d < next; d = d.addDays(1))
        QVERIFY(!is_trading_day(*venue, d));
    QVERIFY(!sellable_from(listed(QStringLiteral("510300.SS")), bought)); // funds: some at once, some not

    // Ho Chi Minh City: Thursday 5 November -> Monday 9 November, 13:00.
    const QTimeZone saigon("Asia/Ho_Chi_Minh");
    const auto vn = sellable_from(listed(QStringLiteral("FPT.VN")), QDateTime(QDate(2026, 11, 5), QTime(10, 0), saigon).toUTC());
    QVERIFY(vn);
    QCOMPARE(vn->toTimeZone(saigon), QDateTime(QDate(2026, 11, 9), QTime(13, 0), saigon));

    const QDateTime now = QDateTime(QDate(2026, 11, 5), QTime(3, 0), QTimeZone::utc());
    QCOMPARE(sellable_from(listed(QStringLiteral("BBCA.JK")), now), std::optional<QDateTime>(now));
}

void TstVenueRules::short_sales() {
    QCOMPARE(short_sale(listed(QStringLiteral("FPT.VN"))), ShortSale::Refused);
    QCOMPARE(short_sale(listed(QStringLiteral("VOD.L"))), ShortSale::Borrowed);
}

void TstVenueRules::settlement() {
    QCOMPARE(settlement_days(listed(QStringLiteral("SHOP.TO")), kToday), std::optional<int>(1));
    QCOMPARE(settlement_days(listed(QStringLiteral("600519.SS")), kToday), std::optional<int>(1));
    QCOMPARE(settlement_days(listed(QStringLiteral("BBCA.JK")), kToday), std::optional<int>(2));
    // Europe goes to one day on 11 October 2027.
    for (const char* s : {"VOD.L", "SAP.DE", "AC.PA", "ENI.MI", "SAN.MC"}) {
        const Listing l = listed(QString::fromLatin1(s));
        QCOMPARE(settlement_days(l, QDate(2027, 10, 8)), std::optional<int>(2));
        QCOMPARE(settlement_days(l, QDate(2027, 10, 11)), std::optional<int>(1));
    }
    // 30 December 2026 settles after New Year's Day and the weekend.
    QCOMPARE(settlement_date(listed(QStringLiteral("AC.PA")), QDate(2026, 12, 30)), std::optional<QDate>(QDate(2027, 1, 4)));
}

void TstVenueRules::costs_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<bool>("buy");
    QTest::addColumn<double>("quantity");
    QTest::addColumn<double>("price");
    QTest::addColumn<double>("total");
    const auto row = [](const char* name, const char* symbol, bool buy, double q, double p, double total) {
        QTest::newRow(name) << QString::fromLatin1(symbol) << buy << q << p << total;
    };
    row("Shanghai buy", "600519.SS", true, 100, 1400, 1.4);
    row("Shanghai sale", "600519.SS", false, 100, 1400, 1.4 + 70);
    row("Shanghai fund", "510300.SS", false, 1000, 4, 0);
    row("Jakarta buy, 0.0433 %", "BBCA.JK", true, 100, 8000, 346.4);
    row("Jakarta sale", "BBCA.JK", false, 100, 8000, 346.4 + 800);
    // Stamp duty to the next dollar: 35.02 -> 36; the other levies 0.0127 %.
    row("Hong Kong", "0700.HK", true, 100, 350.2, 36 + 35020 * 0.000127);
    row("Taipei sale", "2330.TW", false, 1000, 1500, 4500);
    row("Taipei buy", "2330.TW", true, 1000, 1500, 0);
    row("Taipei fund", "0050.TW", false, 1000, 60, 60);
    row("Taipei bond fund", "00679B.TWO", false, 1000, 27, 0);
    row("Ho Chi Minh City sale", "FPT.VN", false, 100, 100000, 10000);
    row("Seoul sale", "005930.KS", false, 10, 100000, 2000);
    row("Sao Paulo, 0.03 %", "PETR4.SA", true, 100, 30, 0.9);
    row("Toronto", "SHOP.TO", true, 100, 150, 0);
    row("Frankfurt", "SAP.DE", true, 100, 200, 0);
    row("Paris, taxed", "AC.PA", true, 10, 45, 1.8);
    row("Paris, sale", "AC.PA", false, 10, 45, 0);
    row("Paris, seated abroad", "STLAP.PA", true, 10, 4, 0);
    row("Milan, taxed", "ENI.MI", true, 100, 14, 2.8);
    row("Milan, seated abroad", "RACE.MI", true, 1, 400, 0);
    row("Madrid, taxed", "SAN.MC", true, 100, 10, 2);
    row("Madrid, too small", "OHLA.MC", true, 100, 4, 0);
    row("Istanbul", "THYAO.IS", true, 100, 300, 0.75);
    row("Moscow", "SBER.ME", true, 10, 300, 0.9);
    row("Sydney", "BHP.AX", true, 100, 45, 0);
    row("Singapore, 0.04 % and 9 % on it", "D05.SI", true, 100, 50, 2 * 1.09);
    row("Kuala Lumpur, stamp per 1,000", "1155.KL", true, 450, 10, 5 + 1.35);
}

void TstVenueRules::costs() {
    QFETCH(QString, symbol);
    QFETCH(bool, buy);
    QFETCH(double, quantity);
    QFETCH(double, price);
    QFETCH(double, total);
    const auto got = trade_costs(listed(symbol), trade(buy, quantity, price));
    QVERIFY(got);
    QVERIFY2(near(got->total(), total), qPrintable(QString::number(got->total(), 'f', 6)));
}

void TstVenueRules::costs_certain() {
    const auto certain = [](const char* symbol, bool buy, Kind kind = Kind::Share) {
        return trade_costs(listed(QString::fromLatin1(symbol), kind), trade(buy, 100, 10))->certain;
    };
    QVERIFY(certain("AC.PA", true));
    QVERIFY(!certain("ENI.MI", true)); // small Italian companies are exempt, and the list has no tickers
    QVERIFY(certain("ENI.MI", false));
    QVERIFY(!certain("VOD.L", true)); // as are companies on AIM only
    QVERIFY(!certain("BBCA.JK", false, Kind::Unknown));
    QVERIFY(certain("BBCA.JK", true, Kind::Unknown));
    Listing aim = listed(QStringLiteral("GGP.L"));
    aim.taxed = false;
    const auto got = trade_costs(aim, trade(true, 100000, 2));
    QCOMPARE(got->tax, 0.0);
    QVERIFY(got->certain);
    // The lists end with trades that settle in 2027.
    QVERIFY(!trade_costs(listed(QStringLiteral("AC.PA")), trade(true, 10, 45, QDate(2028, 3, 1)))->certain);
    // Too early for the rates we have.
    QVERIFY(!trade_costs(listed(QStringLiteral("005930.KS")), trade(false, 10, 100000, QDate(2025, 6, 2))));
}

void TstVenueRules::london_in_pence() {
    // 1,000 shares at 250p are 2,500 pounds: 12.50 stamp duty.
    const Listing vod = listed(QStringLiteral("VOD.L"));
    QVERIFY(near(trade_costs(vod, trade(true, 1000, 250))->total(), 12.5));
    QCOMPARE(trade_costs(vod, trade(false, 1000, 250))->total(), 0.0);
    // Above 10,000 pounds the Takeover Panel takes 1.50 on both sides.
    QVERIFY(near(trade_costs(vod, trade(false, 5000, 250))->total(), 1.5));
    QCOMPARE(trade_costs(listed(QStringLiteral("ISF.L"), Kind::Fund), trade(true, 5000, 900))->total(), 0.0);
}

void TstVenueRules::day_trades() {
    VenueTrade t = trade(false, 1000, 1500);
    t.same_day = 1000;
    const Listing tsmc = listed(QStringLiteral("2330.TW"));
    QVERIFY(near(trade_costs(tsmc, t)->tax, 2250));
    t.same_day = 500;
    QVERIFY(near(trade_costs(tsmc, t)->tax, 1125 + 2250));
    t.same_day = 1000;
    t.day = QDate(2028, 1, 4);
    QVERIFY(near(trade_costs(tsmc, t)->tax, 4500)); // the lower rate ends with 2027

    VenueTrade fr = trade(true, 10, 45);
    fr.same_day = 10;
    QCOMPARE(trade_costs(listed(QStringLiteral("AC.PA")), fr)->tax, 0.0);

    VenueTrade br = trade(true, 100, 30);
    br.same_day = 100;
    QVERIFY(near(trade_costs(listed(QStringLiteral("PETR4.SA")), br)->total(), 3000 * 0.00023));
    br.day = QDate(2027, 3, 1);
    QVERIFY(near(trade_costs(listed(QStringLiteral("PETR4.SA")), br)->total(), 3000 * 0.000234));

    VenueTrade ru = trade(true, 10, 300);
    ru.resting = true;
    QCOMPARE(trade_costs(listed(QStringLiteral("SBER.ME")), ru)->total(), 0.0);

    VenueTrade tr = trade(true, 100, 300);
    tr.commission = 58.5;
    QVERIFY(near(trade_costs(listed(QStringLiteral("THYAO.IS")), tr)->vat, 2.925));
}

void TstVenueRules::sample_commissions() {
    const auto of = [](const char* symbol, double value) {
        return sample_commission(listed(QString::fromLatin1(symbol)), value)->amount;
    };
    QVERIFY(near(of("600519.SS", 10000), 5)); // the minimum
    QVERIFY(near(of("600519.SS", 100000), 25));
    QVERIFY(near(of("BHP.AX", 3000), 10));
    QVERIFY(near(of("BHP.AX", 100000), 120));
    QVERIFY(near(of("SAP.DE", 1000), 9.9 + 2.5));
    QVERIFY(near(of("AC.PA", 500), 1.99));
    QVERIFY(near(of("SAN.MC", 1000000), 200));
    // Buying in Jakarta costs 0.15 % in all at this broker, selling 0.25 %.
    const auto levies = trade_costs(listed(QStringLiteral("BBCA.JK")), trade(true, 100, 10000))->total();
    QVERIFY(near(of("BBCA.JK", 1e6) + levies, 1500));
    QCOMPARE(sample_commission(listed(QStringLiteral("BBCA.JK")), 1e6)->broker, QStringLiteral("Stockbit"));
}

void TstVenueRules::every_covered_venue_answers() {
    // One share of each of the 18 countries: settlement, costs and a limit state for today.
    for (const char* s : {"600519.SS", "000858.SZ", "BBCA.JK", "PETR4.SA", "VOD.L", "0700.HK", "SHOP.TO", "SAP.DE", "AC.PA",
                          "ENI.MI", "SAN.MC", "005930.KS", "035720.KQ", "THYAO.IS", "2330.TW", "6547.TWO", "FPT.VN",
                          "BHP.AX", "D05.SI", "1155.KL", "SBER.ME"}) {
        const Listing l = listed(QString::fromLatin1(s));
        QVERIFY2(settlement_date(l, kToday), s);
        QVERIFY2(trade_costs(l, trade(true, 100, 10)), s);
        QVERIFY2(sample_commission(l, 1000), s);
        QVERIFY2(sellable_from(l, QDateTime(kToday, QTime(3, 0), QTimeZone::utc())), s);
        QVERIFY2(short_sale(l) != ShortSale::Unknown, s);
        const bool per_share = QLatin1String(s) == QLatin1String("SBER.ME");
        QCOMPARE(day_limits(l, 100, kToday).state == DayLimits::State::Unknown, per_share);
    }
}

QTEST_GUILESS_MAIN(TstVenueRules)
#include "tst_venue_rules.moc"
