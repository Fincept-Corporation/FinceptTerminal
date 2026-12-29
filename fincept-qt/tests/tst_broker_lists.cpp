// Every broker's instrument list, on rows taken from the real ones (28 Dec 2026). Whatever the
// broker, a contract has to come out under the same canonical symbol, with the right strike,
// expiry, type and tick: watchlists, option chains, orders and live prices all start from that.
//
// http_get_blocking() is defined here and answers from a table, so a source is tested as a
// whole: its addresses, the joining of several files, decompression and the parser.

#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDecompress.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSources.h"
#include "trading/instruments/SymbolResolver.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QtEndian>

#include <array>

using namespace fincept::trading;

namespace {

QHash<QString, QByteArray> g_files; // end of an address → what is there

QByteArray crc32_le(const QByteArray& data) {
    quint32 crc = 0xffffffffu;
    for (const char c : data) {
        crc ^= static_cast<unsigned char>(c);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0u);
    }
    const quint32 le = qToLittleEndian(~crc);
    return QByteArray(reinterpret_cast<const char*>(&le), 4);
}

template <typename T>
QByteArray le(T value) {
    const T v = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char*>(&v), sizeof(v));
}

QByteArray raw_deflate(const QByteArray& data) {
    return qCompress(data).mid(6).chopped(4); // without Qt's length, the zlib header and the checksum
}

QByteArray gzip(const QByteArray& data) {
    return QByteArray::fromHex("1f8b08000000000000ff") + raw_deflate(data) + crc32_le(data) +
           le(static_cast<quint32>(data.size()));
}

// Like a zip written to a stream: the header in front of a file does not know its size.
QByteArray zip(const QList<QPair<QByteArray, QByteArray>>& files) {
    QByteArray out, directory;
    for (const auto& [name, content] : files) {
        const QByteArray packed = raw_deflate(content);
        const quint32 at = static_cast<quint32>(out.size());
        out += "PK\x03\x04" + le<quint16>(20) + le<quint16>(8) + le<quint16>(8) + QByteArray(16, '\0') +
               le(static_cast<quint16>(name.size())) + le<quint16>(0) + name + packed;
        directory += "PK\x01\x02" + le<quint16>(20) + le<quint16>(20) + le<quint16>(8) + le<quint16>(8) +
                     QByteArray(4, '\0') + crc32_le(content) + le(static_cast<quint32>(packed.size())) +
                     le(static_cast<quint32>(content.size())) + le(static_cast<quint16>(name.size())) +
                     QByteArray(12, '\0') + le(at) + name;
    }
    const auto start = static_cast<quint32>(out.size());
    const auto count = static_cast<quint16>(files.size());
    return out + directory + "PK\x05\x06" + QByteArray(4, '\0') + le(count) + le(count) +
           le(static_cast<quint32>(directory.size())) + le(start) + le<quint16>(0);
}

BrokerCredentials signed_in(const QString& access_token = {}) {
    BrokerCredentials creds;
    creds.access_token = access_token;
    return creds;
}

QVector<Instrument> load(const char* broker, const BrokerCredentials& creds = {}) {
    const InstrumentSource* const source = SymbolResolver::instance().find(QString::fromLatin1(broker));
    if (!source)
        return {};
    QVector<Instrument> rows = source->parse(source->download(creds));
    for (const Instrument& row : rows) {
        if (row.broker_id != QLatin1String(broker) || row.instrument_token <= 0)
            qWarning("a row of %s has no broker or no token", broker);
    }
    return rows;
}

// "NFO:NIFTY29DEC2625000CE CE NIFTY 29-DEC-26 25000 x65 0.05 #18304770"
QStringList lines(const QVector<Instrument>& rows) {
    QStringList out;
    for (const Instrument& i : rows) {
        QStringList words{i.canonical_topic_id(), QString::fromLatin1(instrument_type_str(i.instrument_type)), i.name};
        if (!i.expiry.isEmpty())
            words << i.expiry;
        if (i.strike != 0.0)
            words << QString::number(i.strike);
        words << QStringLiteral("x%1").arg(i.lot_size) << QString::number(i.tick_size)
              << QStringLiteral("#%1").arg(i.instrument_token);
        out << words.join(QLatin1Char(' '));
    }
    return out;
}

void compare(const QStringList& actual, const QStringList& expected) {
    for (qsizetype i = 0; i < qMin(actual.size(), expected.size()); ++i)
        QCOMPARE(actual.at(i), expected.at(i));
    QCOMPARE(actual.size(), expected.size());
}

} // namespace

namespace fincept::trading {

QByteArray http_get_blocking(const QString& url, const QMap<QString, QString>&, int) {
    for (auto it = g_files.cbegin(); it != g_files.cend(); ++it) {
        if (url.endsWith(it.key()))
            return it.value();
    }
    return {};
}

// IIFL asks by POST, one segment at a time.
QByteArray http_post_blocking(const QString&, const QByteArray& body, const QString&, const QMap<QString, QString>&,
                              int) {
    for (auto it = g_files.cbegin(); it != g_files.cend(); ++it) {
        if (body.contains('"' + it.key().toLatin1() + '"'))
            return QJsonDocument(QJsonObject{{"type", "success"}, {"result", QString::fromUtf8(it.value())}}).toJson();
    }
    return {};
}

} // namespace fincept::trading

class TestBrokerLists : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { register_instrument_sources(); }
    void init() { g_files.clear(); }

    void expiry_dates() {
        const QDate date(2027, 1, 7);
        for (const char* text : {"2027-01-07", "2027-01-07 14:30:00", "2027-01-07T14:30:00", "07JAN2027", "07-Jan-2027",
                                 "07-JAN-27", "07JAN27", "07/01/27", "07/01/2027"})
            QCOMPARE(norm::expiry_date(QString::fromLatin1(text)), date);
        for (const char* text : {"", "XX", "0001-13-01", "NIFTY 50"})
            QVERIFY(!norm::expiry_date(QString::fromLatin1(text)).isValid());
    }

    void contract_names() {
        const auto parsed = [](const char* symbol, const QDate& expiry) {
            const norm::ContractName c = norm::parse_contract_name(QString::fromLatin1(symbol), expiry);
            return QStringLiteral("%1/%2").arg(c.underlying).arg(c.strike);
        };
        QCOMPARE(parsed("SENSEX2710777000CE", QDate(2027, 1, 7)), QStringLiteral("SENSEX/77000")); // weekly
        QCOMPARE(parsed("SENSEX5027JAN28400PE", QDate(2027, 1, 28)), QStringLiteral("SENSEX50/28400"));
        QCOMPARE(parsed("CANBK26DEC137.5CE", QDate(2026, 12, 31)), QStringLiteral("CANBK/137.5"));
        QCOMPARE(parsed("SENSEX27JANFUT", QDate(2027, 1, 28)), QStringLiteral("SENSEX/0"));
        QCOMPARE(parsed("USDINR", QDate(2027, 1, 28)), QStringLiteral("/0"));
    }

    void index_names() {
        const QHash<QString, QString> expected{{"NIFTY 50", "NIFTY"},
                                               {"Nifty Bank", "BANKNIFTY"},
                                               {"Nifty Fin Services", "FINNIFTY"},
                                               {"NIFTY MID SELECT", "MIDCPNIFTY"},
                                               {"NIFTYJR", "NIFTYNXT50"},
                                               {"NIFTY SMLCAP 100", "NIFTYSMALLCAP100"},
                                               {"METAL INDEX", "METAL"},
                                               {"BSE SENSEX SIXTY 65:35", "BSESENSEXSIXTY6535"},
                                               {"India VIX", "INDIAVIX"}};
        for (auto it = expected.cbegin(); it != expected.cend(); ++it)
            QCOMPARE(norm::normalise_index_symbol(it.key()), it.value());
    }

    void zerodha() {
        g_files["api.kite.trade/instruments"] =
            R"(instrument_token,exchange_token,tradingsymbol,name,last_price,expiry,strike,tick_size,lot_size,instrument_type,segment,exchange
738561,2885,RELIANCE,"RELIANCE INDUSTRIES",0,,0,0.1,1,EQ,NSE,NSE
3585,14,656KA30-SG,"SDL KA 6.56% 2030",0,,0,0.01,100,EQ,NSE,NSE
563969,2203,BIRET-RR,"BROOKFIELD INDIA REAL ESTATE TRUST - REIT",0,,0,0.01,1,EQ,NSE,NSE
256265,1001,NIFTY 50,"NIFTY 50",0,,0,0,0,EQ,INDICES,NSE
18304770,71503,NIFTY26DEC25000CE,"NIFTY",0,2026-12-29,25000,0.05,65,CE,NFO-OPT,NFO
268,1,GOLD,,0,,0,1,1,EQ,NCO,NCO
)";
        compare(lines(load("zerodha")), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES x1 0.1 #738561",
                                         "NSE:656KA30 UNKNOWN SDL KA 6.56% 2030 x100 0.01 #3585",
                                         "NSE:BIRET EQ BROOKFIELD INDIA REAL ESTATE TRUST - REIT x1 0.01 #563969",
                                         "NSE_INDEX:NIFTY INDEX NIFTY 50 x1 0.05 #256265",
                                         "NFO:NIFTY29DEC2625000CE CE NIFTY 29-DEC-26 25000 x65 0.05 #18304770"});
    }

    // Currency strikes and ticks are in another unit; RELIANCE and BAJFINANCE are no options.
    void angelone() {
        g_files["OpenAPIScripMaster.json"] = R"([
{"token":"2885","symbol":"RELIANCE-EQ","name":"RELIANCE","expiry":"","strike":"-1.000000","lotsize":"1","instrumenttype":"","exch_seg":"NSE","tick_size":"10.000000"},
{"token":"500034","symbol":"BAJFINANCE","name":"BAJFINANCE","expiry":"","strike":"-1.000000","lotsize":"1","instrumenttype":"","exch_seg":"BSE","tick_size":"5.000000"},
{"token":"99926000","symbol":"Nifty 50","name":"NIFTY","expiry":"","strike":"0.000000","lotsize":"1","instrumenttype":"AMXIDX","exch_seg":"NSE","tick_size":"0.000000"},
{"token":"10353","symbol":"USDINR2712292.875PE","name":"USDINR","expiry":"22JAN2027","strike":"928750000.000000","lotsize":"1","instrumenttype":"OPTCUR","exch_seg":"CDS","tick_size":"25000.000000"},
{"token":"1135436","symbol":"360ONE26DEC1020PE","name":"","expiry":"31DEC2026","strike":"102000.000000","lotsize":"500","instrumenttype":"OPTSTK","exch_seg":"BFO","tick_size":"5.000000","freeze_qty":"20001"},
{"token":"1","symbol":"USDINR","name":"USDINR","expiry":"","strike":"-1.000000","lotsize":"1","instrumenttype":"UNDCUR","exch_seg":"CDS","tick_size":"25000.000000"}])";
        compare(lines(load("angelone")),
                {"NSE:RELIANCE EQ RELIANCE x1 0.1 #2885", "BSE:BAJFINANCE EQ BAJFINANCE x1 0.05 #500034",
                 "NSE_INDEX:NIFTY INDEX NIFTY x1 0.05 #99926000",
                 "CDS:USDINR22JAN2792.875PE PE USDINR 22-JAN-27 92.875 x1 0.0025 #10353",
                 "BFO:360ONE31DEC261020PE PE 360ONE 31-DEC-26 1020 x500 0.05 #1135436"});
        QCOMPARE(load("angelone").last().freeze_quantity, 20001);
    }

    // The column for the underlying is empty for NSE, an internal code for BSE; ticks are paise.
    void dhan() {
        g_files["api-scrip-master.csv"] =
            R"(SEM_EXM_EXCH_ID,SEM_SEGMENT,SEM_SMST_SECURITY_ID,SEM_INSTRUMENT_NAME,SEM_EXPIRY_CODE,SEM_TRADING_SYMBOL,SEM_LOT_UNITS,SEM_CUSTOM_SYMBOL,SEM_EXPIRY_DATE,SEM_STRIKE_PRICE,SEM_OPTION_TYPE,SEM_TICK_SIZE,SEM_EXPIRY_FLAG,SEM_EXCH_INSTRUMENT_TYPE,SEM_SERIES,SM_SYMBOL_NAME
NSE,E,2885,EQUITY,0,RELIANCE,1.0,Reliance Industries,,,,10.0000,NA,ES,EQ,RELIANCE INDUSTRIES LTD
NSE,E,14,EQUITY,0,656KA30,100.0,SDL KA 6.56% 2030,,,,1.0000,NA,DBT,SG,SDL KA 6.56% 2030
NSE,D,35714,OPTSTK,0,BAJAJ-AUTO-Jan2027-14100-CE,75.0,BAJAJ-AUTO 25 JAN 14100 CALL,2027-01-25 14:30:00,14100.00000,CE,5.0000,M,OP,,
BSE,D,1169214,OPTIDX,0,SENSEX-Jan2027-67700-CE,25.0,SENSEX 28 JAN 67700 CALL,2027-01-28 15:30:00,67700.00000,CE,5.0000,M,OPTIDX,,BSXOPT
NSE,I,13,INDEX,0,NIFTY,1.0,Nifty 50,0001-01-01,,XX,0.0500,,INDEX,X,NIFTY
NSE,M,121601,OPTFUT,0,GOLD-29Jan2027-168500-CE,1.0,GOLD 29 JAN 168500 CALL,2027-01-29 20:00:00,168500.00000,CE,50.0000,M,OPTFUT,1,GOLD
)";
        compare(lines(load("dhan")), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES LTD x1 0.1 #2885",
                                      "NSE:656KA30 UNKNOWN SDL KA 6.56% 2030 x100 0.01 #14",
                                      "NFO:BAJAJ-AUTO25JAN2714100CE CE BAJAJ-AUTO 25-JAN-27 14100 x75 0.05 #35714",
                                      "BFO:SENSEX28JAN2767700CE CE SENSEX 28-JAN-27 67700 x25 0.05 #1169214",
                                      "NSE_INDEX:NIFTY INDEX NIFTY x1 0.05 #13",
                                      "NCO:GOLD29JAN27168500CE CE GOLD 29-JAN-27 168500 x1 0.5 #121601"});
    }

    // Reserved contracts are not open for trading. NSE has commodities too, next to MCX.
    void groww() {
        g_files["instruments/instrument.csv"] =
            R"(exchange,exchange_token,trading_symbol,groww_symbol,name,instrument_type,segment,series,isin,underlying_symbol,underlying_exchange_token,expiry_date,strike_price,lot_size,tick_size,freeze_quantity,is_reserved,buy_allowed,sell_allowed,internal_trading_symbol,is_intraday
NSE,2885,RELIANCE,NSE-RELIANCE,Reliance Industries,EQ,CASH,EQ,INE002A01018,,,,,1,0.1,,,1,1,RELIANCE-EQ,1
NSE,69224,360ONE26DEC1000PE,NSE-360ONE-29Dec26-1000-PE,,PE,FNO,,,360ONE,13061,2026-12-29,1000,500,0.05,20001,0,1,1,360ONE26DEC1000PE,0
NSE,78065,360ONE27FEB1000CE,NSE-360ONE-23Feb27-1000-CE,,CE,FNO,,,360ONE,13061,2027-02-23,1000,500,0.05,20001,1,1,1,360ONE27FEB1000CE,0
NSE,121701,GOLD27JAN170100PE,NSE-GOLD-29Jan27-170100-PE,,PE,COMMODITY,,NSE_GOLD27JAN170100PE,GOLD,,2027-01-29,170100,100,50.0,1100,,1,1,GOLD27JAN170100PE,0
MCX,587173,ALUMINIUM30SEP27FUT,MCX-ALUMINIUM-30Sep27-FUT,,FUT,COMMODITY,,MCX_ALUMINIUM30SEP27FUT,ALUMINIUM,,2027-09-30,0,5000,5.0,150000,,1,1,ALUMINIUM30SEP27FUT,0
)";
        compare(lines(load("groww")), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES x1 0.1 #2885",
                                       "NFO:360ONE29DEC261000PE PE 360ONE 29-DEC-26 1000 x500 0.05 #69224",
                                       "NCO:GOLD29JAN27170100PE PE GOLD 29-JAN-27 170100 x100 0.5 #121701",
                                       "MCX:ALUMINIUM30SEP27FUT FUT ALUMINIUM 30-SEP-27 x5000 0.05 #587173"});
    }

    void icicidirect() {
        const QByteArray fo_head =
            R"("Token","InstrumentName","ShortName","Series","ExpiryDate","StrikePrice","OptionType","LotSize","TickSize","ExchangeCode"
)";
        g_files["SecurityMaster.zip"] = zip(
            {{"NSEScripMaster.txt",
              R"("Token", "ShortName", "Series", "CompanyName", "ticksize", "Lotsize", "ExchangeCode"
"2885","RELIND","EQ","RELIANCE INDUSTRIES",0.01,1,"RELIANCE"
"NIFTY 50","NIFTY","0","NIFTY 50",0.01,1,"NIFTY 50"
"0","ACRTEC","BE","ACROPETAL TECHNOLOGIES LIMITED",0.01,1,"ACROPETAL"
)"},
             {"BSEScripMaster.txt",
              R"("Token","ShortName","Series","CompanyName","TickSize","LotSize","ScripCode","ScripID","ExchangeCode"
"SENSEX","BSESEN","DR","BSE SENSEX",0,1,"999901","","SENSEX"
"538812","AANISP","DR","AANCHAL ISPAT LIMITED",53.97,1,"538812","AANCHALISP","AANCHALISP"
"51249","AANOFS","C","AANCHAL ISPAT LIMITED OFS",65,1,"51249","AANCHALISP","AANCHALISP"
)"},
             {"FONSEScripMaster.txt",
              fo_head + R"("35004","OPTIDX","NIFSEL","OPTION","29-Dec-2026","15950","CE",120,5,"NIFTY MIDCAP"
"67655","FUTSTK","RELIND","FUTURE","23-Feb-2027","0","XX",500,10,"RELIANCE"
)"},
             {"FOBSEScripMaster.txt",
              fo_head + R"("820943","OPTIND","BSESEN","OPTION","28-Jan-2027","81300","CE",25,5,"SENSEX"
)"},
             {"MCXScripMaster.txt",
              fo_head + R"("598240","OPTSTK","COPPER","OPTION","21-Jan-2027",970,"CE",2500,1,"COPPER"
)"}});
        const QVector<Instrument> rows = load("icicidirect");
        QCOMPARE(rows.size(), 8);
        const QString nifty = QString::number(norm::stable_token("NIFTY 50"));
        const QString sensex = QString::number(norm::stable_token("SENSEX"));
        compare(lines(rows), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES x1 0.01 #2885",
                              "NSE_INDEX:NIFTY INDEX NIFTY 50 x1 0.01 #" + nifty,
                              "BSE_INDEX:SENSEX INDEX BSE SENSEX x1 0.01 #" + sensex,
                              "BSE:AANCHALISP EQ AANCHAL ISPAT LIMITED x1 0.01 #538812",
                              "NFO:MIDCPNIFTY29DEC2615950CE CE MIDCPNIFTY 29-DEC-26 15950 x120 0.05 #35004",
                              "NFO:RELIANCE23FEB27FUT FUT RELIANCE 23-FEB-27 x500 0.1 #67655",
                              "BFO:SENSEX28JAN2781300CE CE SENSEX 28-JAN-27 81300 x25 0.05 #820943",
                              "MCX:COPPER21JAN27970CE CE COPPER 21-JAN-27 970 x2500 0.01 #598240"});
        QCOMPARE(rows.at(1).broker_token, QStringLiteral("NIFTY 50")); // streams under its name
        QCOMPARE(rows.at(4).brsymbol, QStringLiteral("NIFSEL"));       // Breeze's stock code
        QCOMPARE(rows.at(4).brexchange, QStringLiteral("NFO"));
    }

    void fyers() {
        g_files["NSE_CM_sym_master.json"] = R"({
"NSE:RELIANCE-EQ":{"fyToken":"10100000002885","exToken":2885,"exSymbol":"RELIANCE","optType":"XX","strikePrice":-1.0,"minLotSize":1,"tickSize":0.1,"qtyFreeze":"81195","expiryDate":"","exInstType":0,"segment":10,"exSeries":"EQ","display_format_mob":"Reliance Industries Ltd."},
"NSE:ELECTCAST-W1":{"fyToken":"101000000018116","exToken":18116,"exSymbol":"ELECTCAST","optType":"XX","strikePrice":-1.0,"minLotSize":33340,"tickSize":0.05,"expiryDate":"","exInstType":3,"segment":10,"exSeries":"W1","display_format_mob":"ELECTCAST WARRANTS"},
"NSE:NIFTYBANK-INDEX":{"fyToken":"101000000026009","exToken":26009,"exSymbol":"BANKNIFTY","optType":"XX","strikePrice":-1.0,"minLotSize":0,"tickSize":0.05,"expiryDate":"","exInstType":10,"segment":10,"exSeries":"XX","display_format_mob":"NIFTY Bank"}})";
        g_files["BSE_CM_sym_master.json"] = R"({
"BSE:RELIANCE-A":{"fyToken":"1210000000500325","exToken":500325,"exSymbol":"RELIANCE","optType":"XX","strikePrice":-1.0,"minLotSize":1,"tickSize":0.05,"expiryDate":"","exInstType":0,"segment":10,"exSeries":"A","display_format_mob":"Reliance Industries Ltd."}})";
        g_files["NSE_FO.csv"] =
            "101126122935000,BANKNIFTY 29 Dec 26 69400 CE,14,30,0.05,,0915-1545|1815-1915:,2026-12-24,"
            "1798538400,NSE:BANKNIFTY26DEC69400CE,10,11,35000,BANKNIFTY,26009,69400.0,CE,"
            "101000000026009,None,0,0.0\n";
        g_files["BSE_FO.csv"] = "12112612311145756,SENSEX 31 Dec 26 FUT ,11,20,0.05,,0915-1545|1815-1915:,2026-12-24,"
                                "1798711200,BSE:SENSEX26DECFUT,12,11,1145756,SENSEX,1,-1.0,,12100000001,None,0,0.0\n";
        g_files["MCX_COM.csv"] = "1120261230585860,MCXBULLDEX 30 Dec 26 FUT,11,1,1.0,,0900-2355|1815-1915:,2026-12-25,"
                                 "1798655100,MCX:MCXBULLDEX26DECFUT,11,20,585860,MCXBULLDEX,568,-1.0,XX,1120000000568,"
                                 "1798655100,0,0.0\n";
        g_files["index_hsm_mapping.json"] = R"({"NSE:NIFTYBANK-INDEX":"Nifty Bank"})";
        const QVector<Instrument> rows = load("fyers");
        compare(lines(rows), {"NSE:ELECTCAST-W1 UNKNOWN ELECTCAST x33340 0.05 #101000000018116",
                              "NSE_INDEX:BANKNIFTY INDEX BANKNIFTY x1 0.05 #101000000026009",
                              "NSE:RELIANCE EQ RELIANCE x1 0.1 #10100000002885",
                              "BSE:RELIANCE EQ RELIANCE x1 0.05 #1210000000500325",
                              "NFO:BANKNIFTY29DEC2669400CE CE BANKNIFTY 29-DEC-26 69400 x30 0.05 #101126122935000",
                              "BFO:SENSEX31DEC26FUT FUT SENSEX 31-DEC-26 x20 0.05 #12112612311145756",
                              "MCX:MCXBULLDEX30DEC26FUT FUT MCXBULLDEX 30-DEC-26 x1 1 #1120261230585860"});
        QCOMPARE(rows.at(1).broker_token, QStringLiteral("Nifty Bank")); // streams under its name
        QCOMPARE(rows.at(2).brsymbol, QStringLiteral("RELIANCE-EQ"));
        QCOMPARE(rows.at(2).freeze_quantity, 81195);
    }

    // The name of a contract is the company there, and "GOLD" for GOLDM as well.
    void upstox() {
        g_files["complete.json.gz"] = gzip(R"([
{"segment":"NSE_EQ","name":"RELIANCE INDUSTRIES LTD","instrument_type":"EQ","instrument_key":"NSE_EQ|INE002A01018","lot_size":1,"exchange_token":"2885","tick_size":10.0,"trading_symbol":"RELIANCE"},
{"segment":"NSE_EQ","name":"IRFC 7.37% 2029 SR 181","instrument_type":"N0","instrument_key":"NSE_EQ|INE053F08411","lot_size":1,"exchange_token":"24672","tick_size":1.0,"trading_symbol":"737IRFC29"},
{"segment":"NSE_FO","name":"360 ONE WAM LIMITED","expiry":1800901799000,"instrument_type":"CE","underlying_symbol":"360ONE","instrument_key":"NSE_FO|67677","lot_size":500,"exchange_token":"67677","tick_size":5.0,"trading_symbol":"360ONE 1120 CE 25 JAN 27","strike_price":1120.0},
{"segment":"MCX_FO","name":"GOLD","expiry":1809541799000,"instrument_type":"FUT","underlying_symbol":"GOLDM","instrument_key":"MCX_FO|591742","lot_size":100,"exchange_token":"591742","tick_size":100.0,"trading_symbol":"GOLDM FUT 05 MAY 27","strike_price":0.0},
{"segment":"NSE_INDEX","name":"Nifty 50","instrument_type":"INDEX","instrument_key":"NSE_INDEX|Nifty 50","exchange_token":"26000","trading_symbol":"NIFTY"},
{"segment":"NSE_COM","name":"SILVERMIC","instrument_type":"COM","instrument_key":"NSE_COM|13","lot_size":1,"exchange_token":"13","tick_size":100.0,"trading_symbol":"SILVERMIC"}])");
        const auto token = [](const char* key) {
            return QString::number(norm::stable_token(QString::fromLatin1(key)));
        };
        const QVector<Instrument> rows = load("upstox");
        compare(lines(rows),
                {"NSE:RELIANCE EQ RELIANCE INDUSTRIES LTD x1 0.1 #" + token("NSE_EQ|INE002A01018"),
                 "NSE:737IRFC29-N0 UNKNOWN IRFC 7.37% 2029 SR 181 x1 0.01 #" + token("NSE_EQ|INE053F08411"),
                 "NFO:360ONE25JAN271120CE CE 360ONE 25-JAN-27 1120 x500 0.05 #" + token("NSE_FO|67677"),
                 "MCX:GOLDM05MAY27FUT FUT GOLDM 05-MAY-27 x100 1 #" + token("MCX_FO|591742"),
                 "NSE_INDEX:NIFTY INDEX NIFTY 50 x1 0.05 #" + token("NSE_INDEX|Nifty 50")});
        QCOMPARE(rows.at(2).broker_token, QStringLiteral("NSE_FO|67677"));
    }

    void fivepaisa() {
        g_files["ScripMaster/segment/all"] =
            R"(Exch,ExchType,ScripCode,Name,Expiry,ScripType,StrikeRate,FullName,TickSize,LotSize,QtyLimit,Multiplier,SymbolRoot,BOCOAllowed,ISIN,ScripData,Series
N,C,2885,RELIANCE,,XX,0,RELIANCE INDUSTRIES LTD,0.1,1,81195,1,RELIANCE,Y,INE002A01018,RELIANCE_EQ,EQ
N,C,999920000,NIFTY,,EQ,0,NIFTY,0,2000,0,1,NIFTY,N,NIFTY               ,NIFTY_EQ,EQ
B,D,832191,SENSEX 07 JAN 2027 CE 78400.00,2027-01-07,CE,78400,SENSEX 07 JAN 2027 CE 78400.00,0.05,25,1000,1,SENSEX,N,SENSEX,SENSEX 07 JAN 2027 CE 78400.00_20270107_CE_78400,XX
N,U,1033,USDINR 01 JAN 2027 PE 95.8750,2027-01-01,PE,95.875,USDINR 01 JAN 2027 PE 95.8750,0.0025,1,0,1,USDINR,N,USDINR,USDINR 01 JAN 2027 PE 95.8750_20270101_PE_95.875,XX
N,D,59097,RELIANCE 29 DEC 2026,2026-12-29,XX,0,RELIANCE 29 DEC 2026,0.1,500,20000,1,RELIANCE,Y,INE002A01018,RELIANCE 29 DEC 2026_20261229,XX
)";
        compare(lines(load("fivepaisa")), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES LTD x1 0.1 #2885",
                                           "NSE_INDEX:NIFTY INDEX NIFTY x2000 0.05 #999920000",
                                           "BFO:SENSEX07JAN2778400CE CE SENSEX 07-JAN-27 78400 x25 0.05 #832191",
                                           "CDS:USDINR01JAN2795.875PE PE USDINR 01-JAN-27 95.875 x1 0.0025 #1033",
                                           "NFO:RELIANCE29DEC26FUT FUT RELIANCE 29-DEC-26 x500 0.1 #59097"});
    }

    void paytm() {
        g_files["security_master.csv"] =
            R"("security_id","symbol","name","series","tick_size","lot_size","instrument_type","segment","exchange","upper_limit","lower_limit","expiry_date","strike_price","freeze_quantity"
"2885","RELIANCE","Reliance Industries","EQ","10.0000","1","ES","E","NSE","1351.6000","1106.0000","","","81195"
"84656","BAJAJ-AUTO-Dec2026-6000-CE","BAJAJ-AUTO 29 DEC 6000 CALL","","5.0000","75","OPTSTK","D","NSE","4875.7500","3898.9500","2026-12-29 14:00:00","6000.0","2250"
"1138470","FOCIT-Dec2026-FUT","FOCIT 31DEC FUT","","100.0000","45","FUTIDX","D","BSE","41694.0000","34113.0000","2026-12-31 00:00:00","","900"
"19","","NIFTY 500","","","","I","","NSE","","","","",""
)";
        compare(lines(load("paytm")), {"NSE:RELIANCE EQ RELIANCE INDUSTRIES x1 0.1 #2885",
                                       "NFO:BAJAJ-AUTO29DEC266000CE CE BAJAJ-AUTO 29-DEC-26 6000 x75 0.05 #84656",
                                       "BFO:FOCIT31DEC26FUT FUT FOCIT 31-DEC-26 x45 1 #1138470",
                                       "NSE_INDEX:NIFTY500 INDEX NIFTY 500 x1 0.05 #19"});
    }

    void samco() {
        g_files["ScripMaster.csv"] =
            R"(exchange,exchangeSegment,symbolCode,tradingSymbol,name,lastPrice,instrument,lotSize,strikePrice,expiryDate,tickSize
NSE,nse_cm,2885_NSE,RELIANCE-EQ,RELIANCE,1228.80,EQ,1,,,0.1
NSE,nse_cm,758960_NSE,SATTVAENGG-SM,SATTVAENGG,45.50,EQ,1,,,0.05
BFO,bse_fo,1163076_BFO,CIPLA26DEC1250PE,CIPLA,0.00,SO,425,1250.00,31/12/26,0.05
NFO,nse_fo,67325_NFO,FORTIS27FEBFUT,FORTIS,914.00,FUTSTK,775,-0.0100,23/02/27,0.05
MFO,mcx_fo,592356_MFO,GOLD30JUN27123000PE,GOLD,0.0000,OPTCOM,1,123000.0000,30/06/27,0.5
)";
        const QStringList rows = lines(load("samco"));
        compare(rows.first(5), {"NSE:RELIANCE EQ RELIANCE x1 0.1 #2885", "NSE:SATTVAENGG EQ SATTVAENGG x1 0.05 #758960",
                                "BFO:CIPLA31DEC261250PE PE CIPLA 31-DEC-26 1250 x425 0.05 #1163076",
                                "NFO:FORTIS23FEB27FUT FUT FORTIS 23-FEB-27 x775 0.05 #67325",
                                "MCX:GOLD30JUN27123000PE PE GOLD 30-JUN-27 123000 x1 0.5 #592356"});
        QVERIFY(rows.at(5).startsWith("NSE_INDEX:NIFTY INDEX")); // the six it has no rows for
        QCOMPARE(rows.size(), 11);
    }

    // The strike of a BSE option is rounded in the list; its trading symbol has the right one.
    void aliceblue() {
        const QByteArray fo_head =
            "Exch,Exchange Segment,Symbol,Token,Instrument Type,Option Type,Strike Price,Instrument "
            "Name,Trading Symbol,Formatted Ins Name,Expiry Date,Lot Size,Tick Size,pdc\n";
        g_files["V2/NSE.csv"] =
            R"(Exch,Exchange Segment,Group Name,Symbol,Token,Instrument Type,Instrument Name,Formatted Ins Name,Trading Symbol,Lot Size,Tick Size
NSE,nse_cm,EQ,RELIANCE,2885,0,RELIANCE INDUSTRIES LTD,RELIANCE-EQ,RELIANCE-EQ,1,0.1
)";
        g_files["V2/BSE.csv"] =
            R"(Exch,Exchange Segment,Symbol,Token,Instrument Type,Instrument Name,Formatted Ins Name,Lot Size,Tick Size,Trading Symbol
BSE,bse_cm,RELIANCE,500325,E,RELIANCE INDUSTRIES LTD.,RELIANCE,1,0.05,RELIANCE
BSE,bse_cm,GS19MAR2035,800512,D,GS19MAR2035,GS19MAR2035,1,0.01,GS19MAR2035
)";
        g_files["V2/BFO.csv"] = fo_head +
                                "BFO,bse_fo,CANBK,1145689,SO,CE,112,CANB,CANBK26DEC112.5CE,CANBK 31st DEC 112.5 "
                                "CE,2026-12-31,6750,0.05,\n";
        g_files["V2/NFO.csv"] = fo_head;
        g_files["V2/MCX.csv"] = fo_head;
        g_files["V2/CDS.csv"] = fo_head + "CDS,cde_fo,EURINR,1002,FUTCUR,,-1,EURINR,EURINR12FEB27F,EURINR 12th FEB27 "
                                          "FUT,2027-02-12,1,0.0025,\n";
        g_files["V2/INDICES.csv"] = "exch,symbol,token\nNSE,NIFTY 50,26000\nBSE,SENSEX,1\n";
        compare(lines(load("aliceblue")),
                {"NSE:RELIANCE EQ RELIANCE INDUSTRIES LTD x1 0.1 #2885",
                 "BSE:RELIANCE EQ RELIANCE INDUSTRIES LTD. x1 0.05 #500325",
                 "BSE:GS19MAR2035 UNKNOWN GS19MAR2035 x1 0.01 #800512",
                 "BFO:CANBK31DEC26112.5CE CE CANBK 31-DEC-26 112.5 x6750 0.05 #1145689",
                 "CDS:EURINR12FEB27FUT FUT EURINR 12-FEB-27 x1 0.0025 #1002",
                 "NSE_INDEX:NIFTY INDEX NIFTY x1 0.05 #26000", "BSE_INDEX:SENSEX INDEX SENSEX x1 0.05 #1"});

        g_files.remove("V2/NFO.csv"); // no options and futures: better no new list than half of one
        QVERIFY(load("aliceblue").isEmpty());
    }

    void flattrade() {
        const QByteArray head = "Exchange,Token,Lotsize,Symbol,Tradingsymbol,Instrument,Expiry,Strike,Optiontype\n";
        for (const char* file :
             {"Nfo_Equity_Derivatives.csv", "Nfo_Index_Derivatives.csv", "Bfo_Index_Derivatives.csv", "Commodity.csv"})
            g_files[QString::fromLatin1(file)] = head;
        g_files["NSE_Equity.csv"] = head + "NSE,2885,1,RELIANCE,RELIANCE-EQ,EQ,,0,\nNSE,26004,1,Nifty 500,Nifty "
                                           "500,INDEX,,0,\n";
        g_files["BSE_Equity.csv"] = head + "BSE,500325,1,RELIANCE,RELIANCE,A,,0,\nNULL,212716,1,NULL,NULL,NULL,,0,\n";
        g_files["Bfo_Equity_Derivatives.csv"] =
            head + "BFO,1138400,6750,CANBK,CANBK26DEC137.5CE,OPTSTK,31-DEC-2026,138,CE\n";
        compare(lines(load("flattrade")),
                {"NSE:RELIANCE EQ RELIANCE x1 0.05 #2885", "NSE_INDEX:NIFTY500 INDEX NIFTY 500 x1 0.05 #26004",
                 "BSE:RELIANCE EQ RELIANCE x1 0.05 #500325",
                 "BFO:CANBK31DEC26137.5CE CE CANBK 31-DEC-26 137.5 x6750 0.05 #1138400"});
    }

    // A share's name carries its series after a space; BSE contracts have a code for the underlying.
    void motilal() {
        const QByteArray head = "exchange,exchangename,scripcode,scripname,marketlot,scripshortname,issuspended,"
                                "instrumentname,expirydate,strikeprice,optiontype,markettype,foexposurepercent,"
                                "lowerexchcircuitprice,upperexchcircuitprice,ticksize,scripisinno,indicesidentifier,"
                                "isbanscrip,scripfullname,facevalue,calevel,maxqtyperorder,ultoken\n";
        g_files["getscripmastercsv?name=NSE"] =
            head +
            R"(0,NSE,2885,RELIANCE EQ,1,RELIANCE,N,"      ",0,0.000,EQ," ",0.000,1106.000,1351.600,0.100,INE002A01018,26038506076,N,RELIANCE INDUSTRIES LTD-RELIANCE EQ,10,0,0,2885
0,NSE,14854,783RJ50 SG,100,783RJ50,N,"      ",0,0.000,SG," ",0.000,100.700,111.300,0.010,IN2920220364,0,N,SDL RJ 7.83% 2050-783RJ50 SG,100,0,0,14854
)";
        g_files["getscripmastercsv?name=BSE"] =
            head +
            R"(1,BSE,507685,WIPRO,1,WIPRO,N,"      ",0,0.000,A ," ",0.000,163.450,199.750,0.050,INE075A01022,5621761171645532160,N,WIPRO LTD.-WIPRO,2,0,0,507685
)";
        g_files["getscripmastercsv?name=NSEFO"] =
            head +
            R"(2,NSEFO,84656,BAJAJ-AUTO 29-Dec-2026 CE 6000,75,BAJAJ-AUTO,N,OPTSTK,1483021800,6000.000,CE," ",3.500,3898.950,4875.750,0.050,,0,N,BAJAJ-AUTO 29-Dec-2026 CE 6000,0,0,2250,16669
)";
        g_files["getscripmastercsv?name=BSEFO"] =
            head +
            R"(9,BSEFO,847109,WIPR 25-FEB-2027 CE 222.5,3000,WIPR,N,OPTSTK,1487980800,222.500,CE," ",3.500,0.050,3.300,0.050,,0,N,WIPR 25-FEB-2027 CE 222.5,0,0,60000,507685
9,BSEFO,850769,BSX 11-FEB-2027 CE 75200,25,BSX,N,OPTIDX,1486771200,75200.000,CE," ",2.000,4841.400,10296.300,0.050,,0,N,BSX 11-FEB-2027 CE 75200,0,0,1000,999901
)";
        g_files["getscripmastercsv?name=MCX"] =
            head +
            R"(6,MCX,114,GOLD 01-Jan-1970,1,GOLD,N,COM   ,0,-0.010,"  "," ",0.000,-20000000.000,-20000000.000,1.000,,0,N,GOLD 01-Jan-1970,-1,0,0,0
6,MCX,596828,GOLD 03-Dec-2027,1,GOLD,N,FUTCOM,1512345599,-1.000,XX," ",1.250,128635.000,136591.000,1.000,,0,N,GOLD 03-Dec-2027,-1,0,6,114
)";
        g_files["getscripmastercsv?name=NSECD"] =
            head +
            R"(3,NSECD,19093,USDINR 24-Feb-2027 PE 98.5,1,USDINR,N,OPTCUR,1487946600,98.500,PE," ",0.750,4.485,5.620,0.002,,0,N,USDINR 24-Feb-2027 PE 98.5,0,0,10000,1
)";
        g_files["getindexdatacsv?name=NSE"] = "exchangename,indexcode,indexname\nNSE,26009,Nifty Bank\n";
        const QVector<Instrument> rows = load("motilal");
        compare(lines(rows),
                {"NSE:RELIANCE EQ RELIANCE INDUSTRIES LTD x1 0.1 #2885",
                 "NSE:783RJ50 UNKNOWN SDL RJ 7.83% 2050 x100 0.01 #14854", "BSE:WIPRO EQ WIPRO LTD. x1 0.05 #507685",
                 "NFO:BAJAJ-AUTO29DEC266000CE CE BAJAJ-AUTO 29-DEC-26 6000 x75 0.05 #84656",
                 "BFO:WIPRO25FEB27222.5CE CE WIPRO 25-FEB-27 222.5 x3000 0.05 #847109",
                 "BFO:SENSEX11FEB2775200CE CE SENSEX 11-FEB-27 75200 x25 0.05 #850769",
                 "MCX:GOLD03DEC27FUT FUT GOLD 03-DEC-27 x1 1 #596828",
                 "CDS:USDINR24FEB2798.5PE PE USDINR 24-FEB-27 98.5 x1 0.0025 #19093",
                 "NSE_INDEX:BANKNIFTY INDEX BANKNIFTY x1 0.05 #26009"});
        QCOMPARE(rows.at(0).brsymbol, QStringLiteral("RELIANCE EQ"));
        QCOMPARE(rows.at(3).brexchange, QStringLiteral("NSEFO"));
    }

    void shoonya() {
        const auto file = [](const char* exchange, const QByteArray& rows) {
            const QByteArray ex(exchange);
            g_files[QString::fromLatin1(ex + "_symbols.txt.zip")] = zip({{ex + "_symbols.txt", rows}});
        };
        const QByteArray cash = "Exchange,Token,LotSize,Symbol,TradingSymbol,Instrument,TickSize,\n";
        const QByteArray fo =
            "Exchange,Token,LotSize,Symbol,TradingSymbol,Expiry,Instrument,OptionType,StrikePrice,TickSize,\n";
        file("NSE", cash + "NSE,2885,1,RELIANCE,RELIANCE-EQ,EQ,0.1,\nNSE,26000,1,Nifty 50,NIFTY INDEX,INDEX,0,\n");
        file("BSE", cash + "BSE,500325,1,RELIANCE,RELIANCE,A,0.05,\n");
        file("NFO", fo + "NFO,71505,65,NIFTY,NIFTY29DEC26C26000,29-DEC-2026,OPTIDX,CE,26000,0.05,\nNFO,1,1,,,,,,,,\n");
        file("BFO", fo + "BFO,849060,2425,ZOMAOPT,ETERNAL27JAN450PE,28-JAN-2027,OPTSTK,PE,450,0.05,\n");
        file("MCX",
             "Exchange,Token,LotSize,GNGD,Symbol,TradingSymbol,Expiry,Instrument,OptionType,StrikePrice,TickSize,\n"
             "MCX,587326,100,0.1,GOLDM,GOLDM29DEC26C150500,29-DEC-2026,OPTFUT,CE,150500,0.5,\n");
        file("CDS", "Exchange,Token,LotSize,Precision,Multiplier,Symbol,TradingSymbol,Expiry,Instrument,OptionType,"
                    "StrikePrice,TickSize,\nCDS,1,1,4,1000,USDINR,USDINR,,UNDCUR,,,\n");
        compare(lines(load("shoonya")),
                {"NSE:RELIANCE EQ RELIANCE x1 0.1 #2885", "NSE_INDEX:NIFTY INDEX NIFTY 50 x1 0.05 #26000",
                 "BSE:RELIANCE EQ RELIANCE x1 0.05 #500325",
                 "NFO:NIFTY29DEC2626000CE CE NIFTY 29-DEC-26 26000 x65 0.05 #71505",
                 "BFO:ETERNAL28JAN27450PE PE ETERNAL 28-JAN-27 450 x2425 0.05 #849060",
                 "MCX:GOLDM29DEC26150500CE CE GOLDM 29-DEC-26 150500 x100 0.5 #587326",
                 "BSE_INDEX:SENSEX INDEX SENSEX x1 0.05 #1", "BSE_INDEX:BANKEX INDEX BANKEX x1 0.05 #12"});
    }

    void tradejini() {
        const QByteArray head = "id,dispName,excToken,lot,tick,asset,freezeQty,isin,desc\n";
        g_files["symbol-store?version=0"] =
            R"({"d":{"symbolStore":[{"name":"Securities"},{"name":"ETF"},{"name":"FutureContracts"},{"name":"NSEOptions"},{"name":"BSEOptions"},{"name":"Index"},{"name":"Spot"}]}})";
        g_files["Securities?version=0"] = head +
                                          "EQT_RELIANCE_A_BSE,RELIANCE,500325,1,0.05,equity,,INE002A01018,RELIANCE "
                                          "INDUSTRIES LTD.\nEQT_AMBALALSA_B_BSE,AMBALALSA-B,524124,1,0.01,equity,,"
                                          "INE432A01017,AMBALAL SARABHAI\n";
        g_files["ETF?version=0"] = head +
                                   "EQT_NIFTYBEES_EQ_NSE,NIFTYBEES,10576,1,0.01,equity,344424,INF204KB14I2,NIP IND "
                                   "ETF NIFTY BEES\n";
        g_files["FutureContracts?version=0"] = head +
                                               "FUTSTK_360ONE_NFO_2026-12-29,360ONE 29DEC FUT,58878,500,0.1,future,"
                                               "20000,,EQT_360ONE_EQ_NSE\n";
        g_files["NSEOptions?version=0"] = head +
                                          "OPTSTK_BAJAJ-AUTO_NFO_2026-12-29_4600_PE,BAJAJ-AUTO 29DEC 4600 PE,46934,"
                                          "75,0.05,option,2250,,EQT_BAJAJ-AUTO_EQ_NSE\n";
        g_files["BSEOptions?version=0"] = head;
        g_files["Index?version=0"] =
            "id,dispName,excToken,asset,symbol,availFlag\nIDX_-8_NSE,MIDCPNIFTY 100,-8,index,NIFTY "
            "MIDCAP 100,Y\n";
        compare(lines(load("tradejini")), {"BSE:RELIANCE EQ RELIANCE INDUSTRIES LTD. x1 0.05 #500325",
                                           "BSE:AMBALALSA EQ AMBALAL SARABHAI x1 0.01 #524124",
                                           "NSE:NIFTYBEES EQ NIP IND ETF NIFTY BEES x1 0.01 #10576",
                                           "NFO:360ONE29DEC26FUT FUT 360ONE 29-DEC-26 x500 0.1 #58878",
                                           "NFO:BAJAJ-AUTO29DEC264600PE PE BAJAJ-AUTO 29-DEC-26 4600 x75 0.05 #46934",
                                           "NSE_INDEX:NIFTYMIDCAP100 INDEX NIFTYMIDCAP100 x1 0.05 #" +
                                               QString::number(norm::stable_token("IDX_-8_NSE"))});
    }

    // These two need a login, so their rows follow the documented columns, not a real list.
    void kotak() {
        const QByteArray head = "pSymbol,pGroup,pExchSeg,pSymbolName,pTrdSymbol,pOptionType,pISIN,lExpiryDate "
                                ",dStrikePrice;,lLotSize,dTickSize \n";
        g_files["masterscrip/file-paths"] =
            R"({"data":{"filesPaths":["https://k/nse_cm.csv","https://k/bse_cm.csv","https://k/nse_fo.csv","https://k/bse_fo.csv","https://k/cde_fo.csv","https://k/mcx_fo.csv","https://k/nse_com.csv"]}})";
        g_files["k/nse_cm.csv"] = head +
                                  "2885,EQ,nse_cm,RELIANCE,RELIANCE-EQ,,INE002A01018,0,0,1,10\n26000,,nse_cm,Nifty "
                                  "50,Nifty 50,,,0,0,1,0\n";
        g_files["k/bse_cm.csv"] = head + "500325,A,bse_cm,RELIANCE,RELIANCE,,INE002A01018,0,0,1,5\n";
        g_files["k/nse_fo.csv"] = head + "71505,XX,nse_fo,NIFTY,NIFTY26DEC26000CE,CE,,1483025400,2600000,65,5\n";
        g_files["k/bse_fo.csv"] = head + "843922,XX,bse_fo,BSXOPT,SENSEX27SEP90000PE,PE,,1822305600,9000000,25,5\n";
        g_files["k/cde_fo.csv"] = head +
                                  "10353,XX,cde_fo,USDINR,USDINR26DEC101.75PE,PE,,1483012800,1017500000,1,25000\n1,XX,"
                                  "cde_fo,USDINR,USDINR,XX,,-1,-1,1,25000\n";
        g_files["k/mcx_fo.csv"] = head + "592356,XX,mcx_fo,GOLD,GOLD30JUN27123000PE,PE,,1814313600,12300000,1,50\n";
        compare(lines(load("kotak", signed_in("trade:::sid:::https://k:::portal:::1"))),
                {"NSE:RELIANCE EQ RELIANCE x1 0.1 #2885", "NSE_INDEX:NIFTY INDEX NIFTY 50 x1 0.05 #26000",
                 "BSE:RELIANCE EQ RELIANCE x1 0.05 #500325",
                 "NFO:NIFTY29DEC2626000CE CE NIFTY 29-DEC-26 26000 x65 0.05 #71505",
                 "BFO:SENSEX30SEP2790000PE PE SENSEX 30-SEP-27 90000 x25 0.05 #843922",
                 "CDS:USDINR29DEC26101.75PE PE USDINR 29-DEC-26 101.75 x1 0.0025 #10353",
                 "MCX:GOLD30JUN27123000PE PE GOLD 30-JUN-27 123000 x1 0.5 #592356"});
        QVERIFY(load("kotak", signed_in("trade")).isEmpty()); // not signed in
    }

    void iifl() {
        g_files["NSECM"] =
            "NSECM|2885|8|RELIANCE|RELIANCE-EQ|EQ|RELIANCE-EQ|1100100002885|1351.6|1106|81195|0.1|1|1|RELIANCE|"
            "INE002A01018|1|1|RELIANCE INDUSTRIES LTD";
        g_files["BSECM"] =
            "BSECM|500325|8|RELIANCE|RELIANCE|A|RELIANCE-A|1100100500325|1351|1106|81195|0.05|1|1|RELIANCE|"
            "INE002A01018|1|1|RELIANCE\nBSECM|1|8|SENSEX|SENSEX|SPOT|SENSEX|11|0|0|1|0.01|1|1|SENSEX||1|1|SENSEX";
        g_files["NSEFO"] =
            "NSEFO|71505|2|NIFTY|NIFTY26DEC26000CE|OPTIDX|NIFTY-OPTIDX|2|900|0.05|1755|0.05|65|1|26000|Nifty 50|"
            "2026-12-29T14:30:00|26000|3|NIFTY 29DEC2026 CE 26000|1|1|NIFTY26DEC26000CE";
        g_files["BSEFO"] =
            "BSEFO|843922|2|BSXOPT|SENSEX27SEP90000PE|OPTIDX|BSXOPT-OPTIDX|2|900|0.05|1000|0.05|25|1|1|SENSEX|"
            "2027-09-30T15:30:00|90000|4|SENSEX 30SEP2027 PE 90000|1|1|SENSEX27SEP90000PE";
        g_files["indexlist?exchangeSegment=1"] = R"({"result":{"indexList":["NIFTY 50_26000"]}})";
        compare(lines(load("iifl", signed_in("trade:::feed"))),
                {"NSE:RELIANCE EQ RELIANCE x1 0.1 #2885",
                 "NFO:NIFTY29DEC2626000CE CE NIFTY 29-DEC-26 26000 x65 0.05 #71505",
                 "BSE:RELIANCE EQ RELIANCE x1 0.05 #500325", "BSE_INDEX:SENSEX INDEX SENSEX x1 0.01 #1",
                 "BFO:SENSEX30SEP2790000PE PE SENSEX 30-SEP-27 90000 x25 0.05 #843922",
                 "NSE_INDEX:NIFTY INDEX NIFTY x1 0.05 #26000"});
        QVERIFY(load("iifl", signed_in("trade")).isEmpty()); // no market-data login
    }

    void archives() {
        const QByteArray text = QByteArray("symbol,token\n").repeated(4000);
        const QByteArray packed = gzip(text);
        QCOMPARE(decompress::gunzip(packed), text);
        QVERIFY(decompress::gunzip(packed.left(packed.size() / 2)).isEmpty()); // a broken download
        QVERIFY(decompress::gunzip("not gzip").isEmpty());

        const QByteArray archive = zip({{"A.txt", "first"}, {"B.txt", text}});
        QCOMPARE(decompress::unzip_entry(archive), QByteArray("first"));
        QCOMPARE(decompress::unzip_entry(archive, "b.TXT"), text);
        QVERIFY(decompress::unzip_entry(archive, "C.txt").isEmpty());
        QVERIFY(decompress::unzip_entry(archive.left(archive.size() - 30), "A.txt").isEmpty());
        QVERIFY(decompress::unzip_entry({}).isEmpty());
    }

    void every_broker_with_a_list_is_registered() {
        QStringList brokers = SymbolResolver::instance().registered_brokers();
        brokers.sort();
        QCOMPARE(brokers, QStringList({"aliceblue", "angelone", "dhan", "fivepaisa", "flattrade", "fyers", "groww",
                                       "icicidirect", "iifl", "kotak", "motilal", "paytm", "samco", "shoonya",
                                       "tradejini", "upstox", "zerodha"}));
        for (const QString& broker : std::as_const(brokers))
            QVERIFY(load(qPrintable(broker)).isEmpty()); // nothing answers: no list, and no crash
    }
};

QTEST_GUILESS_MAIN(TestBrokerLists)
#include "tst_broker_lists.moc"
