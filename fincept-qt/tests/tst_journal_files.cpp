// The trade journal's fills out of what brokers, files and the paper engine give (JournalFills,
// JournalFiles).

#include "services/trade_journal/JournalFiles.h"
#include "services/trade_journal/JournalKeys.h"
#include "services/trade_journal/JournalTrades.h"

#include <QTest>

using namespace fincept::services::journal;
using fincept::trading::BrokerFill;
using fincept::trading::OrderSide;
using fincept::trading::ProductType;
using fincept::trading::PtOrder;
using fincept::trading::PtPortfolio;
using fincept::trading::PtTrade;

namespace {

TextRows table(const char* text) {
    TextRows rows;
    for (const QString& line : QString::fromUtf8(text).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        rows.append(line.split(QLatin1Char(';')));
    return rows;
}

ImportSettings india() {
    ImportSettings s;
    s.owner = {QStringLiteral("a1"), QStringLiteral("Zerodha"), QStringLiteral("zerodha"), false,
               QStringLiteral("INR")};
    s.exchange = QStringLiteral("NSE");
    s.source = kFromFile + QStringLiteral("1");
    return s;
}

ImportSettings america() {
    ImportSettings s;
    s.owner = {QStringLiteral("u1"), QStringLiteral("IBKR"), QStringLiteral("ibkr"), false, QStringLiteral("USD")};
    s.exchange = QStringLiteral("NASDAQ");
    s.day_first = false;
    s.source = kFromFile + QStringLiteral("2");
    return s;
}

QString when(const Fill& f) {
    return QDateTime::fromMSecsSinceEpoch(f.time_ms, QTimeZone::fromSecondsAheadOfUtc(f.utc_offset_s))
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

ProductType product_of(const QString& word) {
    return fincept::trading::product_from_broker_str(word);
}

} // namespace

class TstJournalFiles : public QObject {
    Q_OBJECT

  private slots:
    // ── Files ──
    void zerodha_shares() {
        const auto p = read_trade_history(
            table(
                "symbol;isin;trade_date;exchange;segment;series;trade_type;auction;quantity;price;trade_id;order_id;"
                "order_execution_time\n"
                "RELIANCE;INE002A01018;2026-12-02;NSE;EQ;EQ;sell;false;4.000000;1260.500000;75821463;1100000012345679;"
                "2026-12-02T10:20:31\n"
                "RELIANCE;INE002A01018;2026-12-01;BSE;EQ;A;buy;false;10.000000;1250.000000;4521462;1200000012345678;"
                "2026-12-01T09:20:31\n"),
            india());
        QVERIFY2(p.problem.isEmpty(), qPrintable(p.problem));
        QCOMPARE(p.fills.size(), 2);
        QVERIFY(p.skipped.isEmpty() && !p.dates_ambiguous);
        const Fill& f = p.fills[0]; // the older one first
        QCOMPARE(f.symbol, QString("RELIANCE"));
        QCOMPARE(f.exchange, QString("BSE"));
        QVERIFY(f.buy && f.time_known);
        QCOMPARE(f.quantity, 10.0);
        QCOMPARE(f.price, 1250.0);
        QCOMPARE(f.fill_id, QString("4521462"));
        QCOMPARE(f.order_id, QString("1200000012345678"));
        QCOMPARE(when(f), QString("2026-12-01 09:20:31"));
        QCOMPARE(f.currency, QString("INR"));
        QCOMPARE(f.multiplier, 1.0);
        QVERIFY(f.product.isEmpty() && !f.charges);
        QVERIFY(!p.fills[1].buy);
    }

    void contracts_get_the_apps_names() {
        const auto p = read_trade_history(
            table("symbol;trade_date;exchange;segment;trade_type;quantity;price;trade_id;order_execution_time;expiry_"
                  "date\n"
                  "NIFTY26DEC25000CE;2026-12-01;NSE;FO;buy;75;101.5;1;2026-12-01T09:20:31;2026-12-29\n"
                  "SENSEX2710777000PE;2026-12-01;BSE;FO;buy;20;101.5;2;2026-12-01T09:20:31;2027-01-07\n"
                  "TCS26DECFUT;2026-12-01;NSE;FO;sell;175;4100;3;2026-12-01T09:20:31;2026-12-29\n"
                  "USDINR26DECFUT;2026-12-01;NSE;CDS;sell;1;90.1;4;2026-12-01T09:20:31;2026-12-29\n"
                  "CRUDEOIL27JANFUT;2026-12-01;MCX;COM;sell;1;6000;5;2026-12-01T21:20:31;2027-01-19\n"
                  "NIFTY2612125000CE;2026-01-20;NSE;FO;buy;75;101.5;6;2026-01-20T09:20:31;\n"
                  "BANKNIFTY26JAN58000CE;2026-01-20;NSE;FO;buy;75;101.5;7;2026-01-20T09:20:31;\n"),
            india());
        QCOMPARE(p.fills.size(), 7);
        QHash<QString, Fill> by_id;
        for (const Fill& f : p.fills)
            by_id.insert(f.fill_id, f);
        const auto name = [&by_id](const char* id) { return by_id[id].exchange + ':' + by_id[id].symbol; };
        QCOMPARE(name("1"), QString("NFO:NIFTY29DEC2625000CE"));
        QCOMPARE(name("2"), QString("BFO:SENSEX07JAN2777000PE"));
        QCOMPARE(name("3"), QString("NFO:TCS29DEC26FUT"));
        QCOMPARE(name("4"), QString("CDS:USDINR29DEC26FUT"));
        QCOMPARE(name("5"), QString("MCX:CRUDEOIL19JAN27FUT"));
        QCOMPARE(name("6"), QString("NFO:NIFTY21JAN2625000CE"));   // the short form tells the day
        QCOMPARE(name("7"), QString("NFO:BANKNIFTY26JAN58000CE")); // this one does not
        QCOMPARE(by_id["1"].multiplier, 1.0);
        QCOMPARE(by_id["5"].multiplier, 0.0); // lots or barrels? the file does not say
        QCOMPARE(by_id["4"].multiplier, 0.0);
    }

    // A report with a letterhead, the value instead of the price, twelve-hour times, an order that was
    // not carried out and a total at the end.
    void another_brokers_report() {
        const auto p =
            read_trade_history(table("Name;Someone\nUnique Client Code;1234567890\n"
                                     "Order history for stocks from 01-12-2026 to 13-12-2026\n"
                                     "Stock name;Symbol;ISIN;Type;Quantity;Value;Exchange;Exchange Order Id;"
                                     "Execution date and time;Order status\n"
                                     "Tata Steel Ltd;TATASTEEL;INE081A01020;BUY;100;1,65,050.00;NSE;1300000001;"
                                     "04-12-2026 03:20 PM;Executed\n"
                                     "Tata Steel Ltd;TATASTEEL;INE081A01020;SELL;50;₹ 83,000;NSE;1300000002;"
                                     "13-12-2026 09:16 AM;Executed\n"
                                     "ITC Ltd;ITC;INE154A01025;BUY;50;21000;NSE;1300000003;"
                                     "13-12-2026 09:17 AM;Cancelled\n"
                                     "Total;;;;;269050;;;;\n"),
                               india());
        QCOMPARE(p.fills.size(), 2);
        QCOMPARE(p.fills[0].price, 1650.5);
        QCOMPARE(p.fills[1].price, 1660.0);
        QCOMPARE(when(p.fills[0]), QString("2026-12-04 15:20:00"));
        QCOMPARE(when(p.fills[1]), QString("2026-12-13 09:16:00"));
        QVERIFY(p.day_first && !p.dates_ambiguous); // the 13th decides it
        QCOMPARE(p.skipped.size(), 2);
        QCOMPARE(p.skipped[0].line, 7);
        QVERIFY(p.skipped[0].reason.contains("Cancelled"));
        QCOMPARE(p.skipped[1].line, 8);
    }

    void an_american_report() {
        const auto p = read_trade_history(table("Symbol;Date/Time;Quantity;T. Price;Comm/Fee;Currency\n"
                                                "AAPL;12/01/2026, 09:45:10;100;190.25;-1.00;USD\n"
                                                "AAPL;12/14/2026, 15:59:00;-100;195.5;-1.0195;USD\n"
                                                "AAPL  270115C00190000;12/14/2026, 15:59:01;-2;5.5;-1.3;USD\n"
                                                "VOD.L;07/14/2026, 09:00:00;1,000;70.5;-6;GBX\n"),
                                          america());
        QCOMPARE(p.fills.size(), 4);
        QVERIFY(!p.day_first && !p.dates_ambiguous);
        QCOMPARE(when(p.fills[1]), QString("2026-12-01 09:45:10")); // New York, winter
        QCOMPARE(p.fills[1].utc_offset_s, -5 * 3600);
        QCOMPARE(p.fills[1].charges.value(), 1.0);
        QVERIFY(p.fills[1].buy && !p.fills[2].buy); // by the sign
        QCOMPARE(p.fills[2].quantity, 100.0);
        QCOMPARE(p.fills[3].symbol, QString("AAPL270115C00190000"));
        QCOMPARE(p.fills[3].multiplier, 100.0);
        QCOMPARE(p.fills[0].quantity, 1000.0);
        QCOMPARE(p.fills[0].currency, QString("GBP")); // quoted in pence
        QCOMPARE(p.fills[0].multiplier, 0.01);
        QCOMPARE(p.fills[0].utc_offset_s, -4 * 3600);
    }

    void dates_that_can_be_read_two_ways() {
        const TextRows rows = table("Symbol;Side;Qty;Price;Date\nTCS;B;1;100;04/05/2026\nTCS;S;1;100;06/05/2026\n");
        const auto p = read_trade_history(rows, india());
        QVERIFY(p.dates_ambiguous && p.day_first);
        QCOMPARE(day_of(p.fills[0]), QDate(2026, 5, 4));
        QCOMPARE(p.without_time, 2);
        QVERIFY(!p.fills[0].time_known);
        ImportSettings other = india();
        other.dates = DateOrder::MonthFirst;
        QCOMPARE(day_of(read_trade_history(rows, other).fills[0]), QDate(2026, 4, 5));
        QCOMPARE(day_of(read_trade_history(rows, america()).fills[0]), QDate(2026, 4, 5));
    }

    void kinds_of_dates_data() {
        QTest::addColumn<QString>("cell");
        QTest::addColumn<QString>("expected");
        QTest::newRow("iso") << "2026-12-01T09:15:02" << "2026-12-01 09:15:02";
        QTest::newRow("iso with zone") << "2026-12-01T03:45:02Z" << "2026-12-01 09:15:02";
        QTest::newRow("offset") << "2026-12-01T09:15:02.250+05:30" << "2026-12-01 09:15:02";
        QTest::newRow("compact") << "20261201;091502" << "2026-12-01 09:15:02";
        QTest::newRow("month name") << "01-Dec-2026 09:15:02" << "2026-12-01 09:15:02";
        QTest::newRow("short year") << "01-DEC-26 09:15" << "2026-12-01 09:15:00";
        QTest::newRow("spoken") << "Dec 1, 2026 9:15 AM" << "2026-12-01 09:15:00";
        QTest::newRow("noon") << "01/12/2026 12:15 PM" << "2026-12-01 12:15:00";
        QTest::newRow("midnight") << "01/12/2026 12:15 am" << "2026-12-01 00:15:00";
        QTest::newRow("dots") << "1.12.2026 09:15" << "2026-12-01 09:15:00";
        QTest::newRow("spreadsheet number") << "46357.385439815" << "2026-12-01 09:15:02";
        QTest::newRow("no such day") << "31-02-2026 09:15" << "";
        QTest::newRow("nonsense") << "yesterday" << "";
    }
    void kinds_of_dates() {
        QFETCH(QString, cell);
        QFETCH(QString, expected);
        TextRows rows = table("Symbol|Side|Qty|Price|Date\n");
        rows = {{"Symbol", "Side", "Qty", "Price", "Date"},
                {"TCS", "B", "1", "100", "2026-11-30 10:00:00"},
                {"INFY", "B", "1", "100", cell}};
        const auto p = read_trade_history(rows, india());
        QString found;
        for (const Fill& f : p.fills) {
            if (f.symbol == QLatin1String("INFY"))
                found = when(f);
        }
        QCOMPARE(found, expected);
        QCOMPARE(p.skipped.size(), expected.isEmpty() ? 1 : 0);
    }

    void kinds_of_numbers_data() {
        QTest::addColumn<QString>("cell");
        QTest::addColumn<double>("expected"); // 0 = refused
        QTest::newRow("plain") << "1250.5" << 1250.5;
        QTest::newRow("indian") << "1,23,456.50" << 123456.5;
        QTest::newRow("thousands") << "1,234" << 1234.0;
        QTest::newRow("millions") << "1,234,567" << 1234567.0;
        QTest::newRow("decimal comma") << "12,5" << 12.5;
        QTest::newRow("european") << "1.234,56" << 1234.56;
        QTest::newRow("rupees") << "₹ 1,250.50" << 1250.5;
        QTest::newRow("dollars") << "$12.05" << 12.05;
        QTest::newRow("with a unit") << "0.015 BTC" << 0.015;
        QTest::newRow("small") << "1.5E-05" << 0.000015;
        QTest::newRow("a date") << "04/05/2026" << 0.0;
        QTest::newRow("a word") << "n/a" << 0.0;
        QTest::newRow("empty") << "" << 0.0;
    }
    void kinds_of_numbers() {
        QFETCH(QString, cell);
        QFETCH(double, expected);
        const TextRows rows{{"Symbol", "Side", "Qty", "Price", "Date"},
                            {"TCS", "B", "1", "100", "2026-11-30"},
                            {"INFY", "B", cell, "100", "2026-12-01"}};
        const auto p = read_trade_history(rows, india());
        QCOMPARE(p.fills.size(), expected > 0 ? 2 : 1);
        if (expected > 0)
            QCOMPARE(p.fills[1].quantity, expected);
    }

    // "Type" is the side with one broker, "LIMIT" with another.
    void columns_by_their_content() {
        const auto p = read_trade_history(table("Instrument;Type;Transaction Type;Qty.;Avg. price;Order date;Product\n"
                                                "INFY;LIMIT;SELL;5;1500;2026-12-01 10:00:00;CNC\n"),
                                          india());
        QCOMPARE(p.fills.size(), 1);
        QVERIFY(!p.fills[0].buy);
        QCOMPARE(p.fills[0].product, QString("CNC"));
    }

    // Words for the side that are not understood must not turn every sale into a purchase.
    void sides_that_are_not_understood() {
        const auto p = read_trade_history(
            table("Symbol;Side;Qty;Price;Date\nTCS;Kauf;1;100;2026-12-01\nTCS;Verkauf;1;100;2026-12-01\n"), india());
        QVERIFY(p.fills.isEmpty());
        QCOMPARE(p.skipped.size(), 2);
        // A column of that name may say something else while the sign of the size tells the side.
        const auto signs = read_trade_history(
            table("Symbol;Type;Qty;Price;Date\nTCS;MKT;1;100;2026-12-01\nTCS;MKT;-1;100;2026-12-01\n"), india());
        QCOMPARE(signs.fills.size(), 2);
        QVERIFY(signs.fills[0].buy && !signs.fills[1].buy);
        QVERIFY(signs.columns.contains({QStringLiteral("side"), QStringLiteral("Qty (+/-)")}));
        // No such column at all, and nothing but purchases.
        QVERIFY(read_trade_history(table("Symbol;Qty;Price;Date\nTCS;1;100;2026-12-01\n"), india()).fills[0].buy);
    }

    void what_is_no_trade_history() {
        QVERIFY(!read_trade_history({}, india()).problem.isEmpty());
        QVERIFY(!read_trade_history(table("a;b\n1;2\n"), india()).problem.isEmpty());
        const auto p = read_trade_history(
            table("Symbol;Side;Qty;Price;Date\nTCS;hold;1;100;2026-12-01\nTCS;hold;1;100;2026-12-01\n"), india());
        QVERIFY(!p.problem.isEmpty());
        QVERIFY(p.fills.isEmpty());
        QCOMPARE(p.skipped.size(), 2);
    }

    void a_file_joined_from_two() {
        const auto p =
            read_trade_history(table("Symbol;Side;Qty;Price;Date;Trade ID\nTCS;B;1;100;2026-12-01 10:00:00;7\n"
                                     "TCS;B;1;100;2026-12-01 10:00:00;7\n"),
                               india());
        QCOMPARE(p.fills.size(), 1);
        QCOMPARE(p.repeated, 1);
    }

    void commission_columns() {
        // In India a commission is a part of the costs, "Charges" is all of them.
        const char* rows = "Symbol;Side;Qty;Price;Date;%1\nTCS;B;1;100;2026-12-01 10:00:00;12.5\n";
        const auto with = [rows](const char* name) {
            return read_trade_history(table(qPrintable(QString::fromLatin1(rows).arg(QLatin1String(name)))), india())
                .fills[0]
                .charges;
        };
        QVERIFY(!with("Commission"));
        QCOMPARE(with("Total charges").value(), 12.5);
    }

    void our_own_export_can_be_read_back() {
        QVector<Fill> fills;
        Fill f;
        f.account_id = QStringLiteral("a1");
        f.account_name = QStringLiteral("Zerodha");
        f.symbol = QStringLiteral("GOLDM05FEB27FUT");
        f.exchange = QStringLiteral("MCX");
        f.product = QStringLiteral("NRML");
        f.quantity = 100;
        f.price = 135000.05;
        f.multiplier = 0.1;
        f.currency = QStringLiteral("INR");
        f.time_ms = QDateTime(QDate(2026, 12, 1), QTime(21, 15, 7), QTimeZone::fromSecondsAheadOfUtc(19800))
                        .toMSecsSinceEpoch();
        f.utc_offset_s = 19800;
        f.fill_id = QStringLiteral("88");
        f.order_id = QStringLiteral("99");
        f.charges = 41.23;
        fills.append(f);
        f.buy = false;
        f.fill_id = QStringLiteral("89");
        f.charges.reset();
        f.time_ms += 86400'000;
        f.time_known = false;
        fills.append(f);
        assign_keys(fills);
        const auto costs =
            fill_costs(fills, [](const Fill&) { return fincept::trading::charges::indian_plan(); }, f.time_ms);
        QVERIFY(costs[1].kind == FillCost::Kind::Estimated);
        const JournalTable t = fills_table(fills, costs);
        TextRows rows{QVector<QString>(t.headers.cbegin(), t.headers.cend())};
        for (const QStringList& r : t.rows) {
            QCOMPARE(r.size(), t.headers.size());
            rows.append(QVector<QString>(r.cbegin(), r.cend()));
        }
        const auto p = read_trade_history(rows, india());
        QCOMPARE(p.fills.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(p.fills[i].key, fills[i].key);
            QCOMPARE(p.fills[i].symbol, fills[i].symbol);
            QCOMPARE(p.fills[i].exchange, fills[i].exchange);
            QCOMPARE(p.fills[i].product, fills[i].product);
            QCOMPARE(p.fills[i].quantity, fills[i].quantity);
            QCOMPARE(p.fills[i].price, fills[i].price);
            QCOMPARE(p.fills[i].multiplier, fills[i].multiplier);
            QCOMPARE(p.fills[i].buy, fills[i].buy);
            QCOMPARE(p.fills[i].time_known, fills[i].time_known);
            QCOMPARE(p.fills[i].charges.value_or(-1), fills[i].charges.value_or(-1)); // an estimate stays one
        }
        QCOMPARE(p.fills[0].time_ms, fills[0].time_ms);
        QVERIFY(fills_to_add(fills, p.fills).fresh.isEmpty());
    }

    void trades_for_a_spreadsheet() {
        Trade t;
        t.symbol = QStringLiteral("TCS");
        t.state = TradeState::Closed;
        t.product = ProductType::Delivery;
        t.avg_entry = 100;
        t.gross = 12.345;
        t.net = 10;
        t.note.tags = QStringList{"a", "b"};
        Trade unknown;
        unknown.state = TradeState::EntryMissing;
        const JournalTable table = trades_table({t, unknown});
        QCOMPARE(table.rows.size(), 2);
        for (const QStringList& r : table.rows)
            QCOMPARE(r.size(), table.headers.size());
        const auto at = [&table](int row, const char* column) {
            return table.rows[row][table.headers.indexOf(QLatin1String(column))];
        };
        QCOMPARE(at(0, "Product"), QString("CNC"));
        QCOMPARE(at(0, "Net"), QString("10.00"));
        QCOMPARE(at(0, "Tags"), QString("a b"));
        QCOMPARE(at(1, "Net"), QString()); // not zero
        QCOMPARE(at(1, "State"), QString("entry not known"));
    }

    // ── Brokers ──
    void what_a_broker_lists() {
        const qint64 now = QDateTime(QDate(2026, 12, 28), QTime(10, 0), QTimeZone::utc()).toMSecsSinceEpoch();
        const FillOwner owner{QStringLiteral("a1"), QStringLiteral("Mine"), QStringLiteral("angelone"), false,
                              QStringLiteral("INR")};
        const auto lots = [](const QString& symbol, const QString&) {
            return symbol.startsWith("CRUDE") ? 100.0 : symbol.startsWith("GOLDM") ? 100.0 : 0.0;
        };
        QVector<BrokerFill> list{
            {"1", "o1", "RELIANCE", "NSE", "DELIVERY", OrderSide::Buy, 10, 1250, "2026-12-28T09:20:31+05:30"},
            {"2", "o2", "CRUDEOIL19JAN27FUT", "MCX", "CARRYFORWARD", OrderSide::Sell, 200, 6000,
             "2026-12-28T10:20:31+05:30"},
            {"3", "o3", "GOLDM05FEB27FUT", "MCX", "CARRYFORWARD", OrderSide::Sell, 1, 135000,
             "2026-12-28T10:21:31+05:30"},
            {"4", "o4", "NSE:TCS", "", "", OrderSide::Buy, 1, 4100, ""},
            {"5", "o5", "", "NSE", "", OrderSide::Buy, 1, 4100, ""},
            {"6", "o6", "TCS", "NSE", "", OrderSide::Buy, 0, 4100, ""}};
        const auto fills = fills_of_broker(list, owner, product_of, lots, now);
        QCOMPARE(fills.size(), 4);
        QHash<QString, Fill> by_id;
        for (const Fill& f : fills)
            by_id.insert(f.fill_id, f);
        QCOMPARE(by_id["1"].product, QString("CNC"));
        QCOMPARE(when(by_id["1"]), QString("2026-12-28 09:20:31"));
        QCOMPARE(by_id["1"].multiplier, 1.0);
        QCOMPARE(by_id["2"].multiplier, 1.0); // barrels
        QCOMPARE(by_id["3"].multiplier, 0.0); // one gram of a lot of 100? this broker counts lots here
        QVERIFY(!by_id["4"].time_known);      // today, at an unknown time
        QCOMPARE(day_of(by_id["4"]), QDate(2026, 12, 28));
        QCOMPARE(by_id["4"].symbol, QString("TCS"));
        QCOMPARE(by_id["4"].exchange, QString("NSE"));
        QVERIFY(by_id["4"].product.isEmpty());
        // Asked again later that day, everything is known.
        QVERIFY(fills_to_add(fills, fills_of_broker(list, owner, product_of, lots, now + 3600'000)).fresh.isEmpty());
    }

    // Only the time of day was reported, and it got the date of the night in which it was read.
    void a_list_read_after_midnight() {
        const FillOwner owner{QStringLiteral("a1"), QStringLiteral("Mine"), QStringLiteral("angelone"), false,
                              QStringLiteral("INR")};
        const auto day_at = [&owner](const QDateTime& now, const char* stamp) {
            const auto fills =
                fills_of_broker({{"1", "o1", "TCS", "NSE", "", OrderSide::Buy, 1, 100, QString::fromLatin1(stamp)}},
                                owner, product_of, {}, now.toMSecsSinceEpoch());
            return when(fills[0]);
        };
        const QTimeZone ist = QTimeZone::fromSecondsAheadOfUtc(19800);
        QCOMPARE(day_at(QDateTime(QDate(2026, 12, 29), QTime(0, 5), ist), "2026-12-29T15:20:00+05:30"),
                 QString("2026-12-28 15:20:00"));
        QCOMPARE(day_at(QDateTime(QDate(2026, 12, 28), QTime(0, 5), ist), "2026-12-28T15:20:00+05:30"),
                 QString("2026-12-25 15:20:00")); // Monday
        QCOMPARE(day_at(QDateTime(QDate(2026, 12, 29), QTime(15, 21), ist), "2026-12-29T15:20:00+05:30"),
                 QString("2026-12-29 15:20:00"));
        // A clock that is a few minutes slow does not move anything.
        QCOMPARE(day_at(QDateTime(QDate(2026, 12, 29), QTime(15, 10), ist), "2026-12-29T15:20:00+05:30"),
                 QString("2026-12-29 15:20:00"));
    }

    void an_american_broker() {
        const qint64 now = QDateTime(QDate(2026, 12, 29), QTime(0, 30), QTimeZone::utc()).toMSecsSinceEpoch();
        const FillOwner owner{QStringLiteral("u1"), QStringLiteral("Alpaca"), QStringLiteral("alpaca"), true,
                              QStringLiteral("USD")};
        const auto fills = fills_of_broker(
            {{"1", "o1", "AAPL", "NASDAQ", "", OrderSide::Buy, 10, 190, "2026-12-28T15:59:59.250Z"},
             {"2", "o2", "BTC/USD", "CRYPTO", "", OrderSide::Buy, 0.01, 90000, "2026-12-28T23:59:59Z"},
             {"3", "o3", "AAPL270115C00190000", "", "", OrderSide::Sell, 2, 5.5, "2026-12-28T15:59:59Z"}},
            owner, product_of, {}, now);
        QCOMPARE(fills.size(), 3);
        for (const Fill& f : fills) {
            QCOMPARE(f.currency, QString("USD"));
            QVERIFY(f.paper); // the broker's own paper account
            if (f.fill_id == QLatin1String("1"))
                QCOMPARE(when(f), QString("2026-12-28 10:59:59"));
            if (f.fill_id == QLatin1String("2"))
                QCOMPARE(day_of(f), QDate(2026, 12, 28));
            QCOMPARE(f.multiplier, f.fill_id == QLatin1String("3") ? 100.0 : 1.0);
        }
    }

    // ── The paper engine ──
    void paper_fills() {
        PtPortfolio book;
        book.id = QStringLiteral("p1");
        book.currency = QStringLiteral("INR");
        book.fee_rate = 0.001;
        PtOrder order;
        order.product = QStringLiteral("MIS");
        order.exchange = QStringLiteral("NSE");
        PtOrder london;
        london.product = QStringLiteral("CNC");
        london.exchange = QStringLiteral("LSE");
        const QHash<QString, PtOrder> orders{{"o1", order}, {"o2", london}};
        const FillOwner owner{QStringLiteral("paper:p1"), QStringLiteral("Paper"), {}, true, QStringLiteral("INR")};
        const auto trade = [](const char* id, const char* of, const char* symbol, double price, double qty, double fee,
                              const char* time) {
            PtTrade t;
            t.id = QString::fromLatin1(id);
            t.order_id = QString::fromLatin1(of);
            t.symbol = QString::fromLatin1(symbol);
            t.side = QStringLiteral("buy");
            t.price = price;
            t.quantity = qty;
            t.fee = fee;
            t.timestamp = QString::fromLatin1(time);
            return t;
        };
        const auto fills = fills_of_paper({trade("3", "o3", "BTC/USDT", 90000, 0.5, 60, "2026-12-28T20:00:00Z"),
                                           trade("2", "o2", "VOD.L", 70, 100, 7.9, "2026-12-28T10:00:00"),
                                           trade("1", "o1", "NSE:RELIANCE", 1250, 10, 12.5, "2026-12-28T04:00:00Z")},
                                          orders, book, owner);
        QCOMPARE(fills.size(), 3);
        QCOMPARE(fills[0].symbol, QString("RELIANCE"));
        QCOMPARE(fills[0].product, QString("MIS"));
        QCOMPARE(when(fills[0]), QString("2026-12-28 09:30:00"));
        QCOMPARE(fills[0].charges.value(), 12.5);
        QCOMPARE(fills[1].currency, QString("GBP")); // 70 pence
        QCOMPARE(fills[1].multiplier, 0.01);
        QVERIFY(std::abs(fills[1].charges.value() - 0.07) < 1e-12); // a thousandth of 70 pounds, not 7.90 rupees
        QCOMPARE(fills[2].currency, QString("USDT"));
        QCOMPARE(fills[2].multiplier, 1.0);
        QVERIFY(fills[2].source == kFromPaper);
        // Its own fee, never an estimate.
        for (const FillCost& c : fill_costs(fills, {}, fills[2].time_ms))
            QVERIFY(c.kind == FillCost::Kind::Reported);
    }
};

QTEST_APPLESS_MAIN(TstJournalFiles)
#include "tst_journal_files.moc"
