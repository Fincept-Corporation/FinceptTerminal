#include "core/market/MarketProfile.h"

#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "storage/repositories/SettingsRepository.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QTimeZone>

#include <algorithm>
#include <iterator>

namespace fincept::core::market {

namespace {

constexpr const char* kMpSettingsKey = "dashboard.market_region";
constexpr const char* kMpCountryKey = "general.home_country";
constexpr const char* kMpTrContext = "MarketProfile";

[[maybe_unused]] const char* const kMpHint = QT_TRANSLATE_NOOP("MarketProfile", "e.g. %1"); // symbol_hint()

using MpList = QVector<ProfileInstrument>;

ProfileInstrument mp_item(const char* sym, const char* label, const char* group = "", double weight = 0) {
    return {QString::fromLatin1(sym), QString::fromUtf8(label), QString::fromLatin1(group), weight};
}

// ── Shared building blocks ──────────────────────────────────────────────────

MpList mp_crypto(const QString& ccy) {
    MpList l;
    if (ccy != QLatin1String("USD")) {
        l.append({QStringLiteral("BTC-") + ccy, QStringLiteral("BTC/") + ccy, {}, 0});
        l.append({QStringLiteral("ETH-") + ccy, QStringLiteral("ETH/") + ccy, {}, 0});
    }
    l += MpList{mp_item("BTC-USD", "Bitcoin"),  mp_item("ETH-USD", "Ethereum"), mp_item("SOL-USD", "Solana"),
                mp_item("XRP-USD", "XRP"),      mp_item("BNB-USD", "BNB"),      mp_item("DOGE-USD", "Dogecoin"),
                mp_item("ADA-USD", "Cardano")};
    return l;
}

const char* const kMpMetals = QT_TRANSLATE_NOOP("MarketProfile", "Metals");
const char* const kMpEnergy = QT_TRANSLATE_NOOP("MarketProfile", "Energy");
const char* const kMpAgri = QT_TRANSLATE_NOOP("MarketProfile", "Agriculture");

ProfileInstrument mp_cmd(const char* sym, const char* label, const char* group) {
    return mp_item(sym, label, group);
}

MpList mp_us_sectors() {
    // Approximate S&P 500 sector weights (percent) — cell area only.
    return {mp_item("XLK", QT_TRANSLATE_NOOP("MarketProfile", "Technology"), "", 32),
            mp_item("XLF", QT_TRANSLATE_NOOP("MarketProfile", "Financials"), "", 13.5),
            mp_item("XLY", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary"), "", 10.5),
            mp_item("XLC", QT_TRANSLATE_NOOP("MarketProfile", "Communication Services"), "", 10),
            mp_item("XLV", QT_TRANSLATE_NOOP("MarketProfile", "Health Care"), "", 9),
            mp_item("XLI", QT_TRANSLATE_NOOP("MarketProfile", "Industrials"), "", 8.5),
            mp_item("XLP", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples"), "", 5),
            mp_item("XLE", QT_TRANSLATE_NOOP("MarketProfile", "Energy"), "", 3),
            mp_item("XLU", QT_TRANSLATE_NOOP("MarketProfile", "Utilities"), "", 2.4),
            mp_item("XLRE", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"), "", 2),
            mp_item("XLB", QT_TRANSLATE_NOOP("MarketProfile", "Materials"), "", 1.8)};
}

MpList mp_global_sectors() {
    return {mp_item("IXN", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("IXG", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("IXJ", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("RXI", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary")),
            mp_item("IXP", QT_TRANSLATE_NOOP("MarketProfile", "Communication Services")),
            mp_item("EXI", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("KXI", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples")),
            mp_item("IXC", QT_TRANSLATE_NOOP("MarketProfile", "Energy")),
            mp_item("JXI", QT_TRANSLATE_NOOP("MarketProfile", "Utilities")),
            mp_item("MXI", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("REET", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"))};
}

MpList mp_stoxx_sectors() {
    return {mp_item("EXV1.DE", QT_TRANSLATE_NOOP("MarketProfile", "Banks")),
            mp_item("EXH2.DE", QT_TRANSLATE_NOOP("MarketProfile", "Financial Services")),
            mp_item("EXH5.DE", QT_TRANSLATE_NOOP("MarketProfile", "Insurance")),
            mp_item("EXV3.DE", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("EXV4.DE", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("EXH4.DE", QT_TRANSLATE_NOOP("MarketProfile", "Industrial Goods & Services")),
            mp_item("EXV5.DE", QT_TRANSLATE_NOOP("MarketProfile", "Automobiles & Parts")),
            mp_item("EXH1.DE", QT_TRANSLATE_NOOP("MarketProfile", "Oil & Gas")),
            mp_item("EXH9.DE", QT_TRANSLATE_NOOP("MarketProfile", "Utilities")),
            mp_item("EXV6.DE", QT_TRANSLATE_NOOP("MarketProfile", "Basic Resources")),
            mp_item("EXV7.DE", QT_TRANSLATE_NOOP("MarketProfile", "Chemicals")),
            mp_item("EXV8.DE", QT_TRANSLATE_NOOP("MarketProfile", "Construction & Materials")),
            mp_item("EXH3.DE", QT_TRANSLATE_NOOP("MarketProfile", "Food & Beverage")),
            mp_item("EXH7.DE", QT_TRANSLATE_NOOP("MarketProfile", "Personal & Household Goods")),
            mp_item("EXH8.DE", QT_TRANSLATE_NOOP("MarketProfile", "Retail")),
            mp_item("EXH6.DE", QT_TRANSLATE_NOOP("MarketProfile", "Media")),
            mp_item("EXV2.DE", QT_TRANSLATE_NOOP("MarketProfile", "Telecommunications")),
            mp_item("EXV9.DE", QT_TRANSLATE_NOOP("MarketProfile", "Travel & Leisure")),
            mp_item("EXI5.DE", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"))};
}

MpList mp_india_sectors() {
    return {mp_item("^NSEBANK", QT_TRANSLATE_NOOP("MarketProfile", "Banks")),
            mp_item("NIFTY_FIN_SERVICE.NS", QT_TRANSLATE_NOOP("MarketProfile", "Financial Services")),
            mp_item("^CNXIT", QT_TRANSLATE_NOOP("MarketProfile", "IT")),
            mp_item("^CNXAUTO", QT_TRANSLATE_NOOP("MarketProfile", "Auto")),
            mp_item("^CNXPHARMA", QT_TRANSLATE_NOOP("MarketProfile", "Pharma")),
            mp_item("^CNXFMCG", QT_TRANSLATE_NOOP("MarketProfile", "FMCG")),
            mp_item("^CNXENERGY", QT_TRANSLATE_NOOP("MarketProfile", "Energy")),
            mp_item("^CNXMETAL", QT_TRANSLATE_NOOP("MarketProfile", "Metal")),
            mp_item("^CNXINFRA", QT_TRANSLATE_NOOP("MarketProfile", "Infrastructure")),
            mp_item("^CNXPSUBANK", QT_TRANSLATE_NOOP("MarketProfile", "PSU Banks")),
            mp_item("^CNXREALTY", QT_TRANSLATE_NOOP("MarketProfile", "Realty")),
            mp_item("^CNXMEDIA", QT_TRANSLATE_NOOP("MarketProfile", "Media"))};
}

MpList mp_topix17_sectors() {
    return {mp_item("1617.T", QT_TRANSLATE_NOOP("MarketProfile", "Foods")),
            mp_item("1618.T", QT_TRANSLATE_NOOP("MarketProfile", "Energy Resources")),
            mp_item("1619.T", QT_TRANSLATE_NOOP("MarketProfile", "Construction & Materials")),
            mp_item("1620.T", QT_TRANSLATE_NOOP("MarketProfile", "Raw Materials & Chemicals")),
            mp_item("1621.T", QT_TRANSLATE_NOOP("MarketProfile", "Pharmaceutical")),
            mp_item("1622.T", QT_TRANSLATE_NOOP("MarketProfile", "Automobiles & Transport Equipment")),
            mp_item("1623.T", QT_TRANSLATE_NOOP("MarketProfile", "Steel & Nonferrous Metals")),
            mp_item("1624.T", QT_TRANSLATE_NOOP("MarketProfile", "Machinery")),
            mp_item("1625.T", QT_TRANSLATE_NOOP("MarketProfile", "Electric Appliances & Precision")),
            mp_item("1626.T", QT_TRANSLATE_NOOP("MarketProfile", "IT & Services")),
            mp_item("1627.T", QT_TRANSLATE_NOOP("MarketProfile", "Electric Power & Gas")),
            mp_item("1628.T", QT_TRANSLATE_NOOP("MarketProfile", "Transportation & Logistics")),
            mp_item("1629.T", QT_TRANSLATE_NOOP("MarketProfile", "Commercial & Wholesale Trade")),
            mp_item("1630.T", QT_TRANSLATE_NOOP("MarketProfile", "Retail Trade")),
            mp_item("1631.T", QT_TRANSLATE_NOOP("MarketProfile", "Banks")),
            mp_item("1632.T", QT_TRANSLATE_NOOP("MarketProfile", "Financials (ex Banks)")),
            mp_item("1633.T", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"))};
}

MpList mp_asx_sectors() {
    return {mp_item("^AXFJ", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("^AXMJ", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("^AXHJ", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("^AXDJ", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary")),
            mp_item("^AXNJ", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("^AXPJ", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate (A-REIT)")),
            mp_item("^AXEJ", QT_TRANSLATE_NOOP("MarketProfile", "Energy")),
            mp_item("^AXSJ", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples")),
            mp_item("^AXTJ", QT_TRANSLATE_NOOP("MarketProfile", "Communication Services")),
            mp_item("^AXIJ", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("^AXUJ", QT_TRANSLATE_NOOP("MarketProfile", "Utilities"))};
}

MpList mp_tsx_sectors() {
    return {mp_item("XFN.TO", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("XEG.TO", QT_TRANSLATE_NOOP("MarketProfile", "Energy")),
            mp_item("XMA.TO", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("XIT.TO", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("XRE.TO", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate")),
            mp_item("XUT.TO", QT_TRANSLATE_NOOP("MarketProfile", "Utilities")),
            mp_item("XST.TO", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples"))};
}

MpList mp_csi300_sectors() {
    return {mp_item("000914.SS", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("000915.SS", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("000910.SS", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("000912.SS", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples")),
            mp_item("000911.SS", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary")),
            mp_item("000913.SS", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("000909.SS", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("000916.SS", QT_TRANSLATE_NOOP("MarketProfile", "Communication Services")),
            mp_item("000917.SS", QT_TRANSLATE_NOOP("MarketProfile", "Utilities")),
            mp_item("000908.SS", QT_TRANSLATE_NOOP("MarketProfile", "Energy"))};
}

MpList mp_hang_seng_sectors() {
    return {mp_item("^HSNF", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("^HSNC", QT_TRANSLATE_NOOP("MarketProfile", "Commerce & Industry")),
            mp_item("^HSNP", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate")),
            mp_item("^HSNU", QT_TRANSLATE_NOOP("MarketProfile", "Utilities"))};
}

MpList mp_idx_sectors() {
    return {mp_item("IDXFINANCE.JK", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("IDXENERGY.JK", QT_TRANSLATE_NOOP("MarketProfile", "Energy")),
            mp_item("IDXBASIC.JK", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("IDXINDUST.JK", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("IDXNONCYC.JK", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples")),
            mp_item("IDXCYCLIC.JK", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary")),
            mp_item("IDXHEALTH.JK", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("IDXPROPERT.JK", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate")),
            mp_item("IDXTECHNO.JK", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("IDXINFRA.JK", QT_TRANSLATE_NOOP("MarketProfile", "Infrastructure")),
            mp_item("IDXTRANS.JK", QT_TRANSLATE_NOOP("MarketProfile", "Transportation & Logistics"))};
}

MpList mp_bist_sectors() {
    return {mp_item("XBANK.IS", QT_TRANSLATE_NOOP("MarketProfile", "Banks")),
            mp_item("XHOLD.IS", QT_TRANSLATE_NOOP("MarketProfile", "Holding Companies")),
            mp_item("XUSIN.IS", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("XUTEK.IS", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
            mp_item("XULAS.IS", QT_TRANSLATE_NOOP("MarketProfile", "Transportation & Logistics")),
            mp_item("XKMYA.IS", QT_TRANSLATE_NOOP("MarketProfile", "Chemicals")),
            mp_item("XMANA.IS", QT_TRANSLATE_NOOP("MarketProfile", "Metal")),
            mp_item("XGIDA.IS", QT_TRANSLATE_NOOP("MarketProfile", "Food & Beverage")),
            mp_item("XTCRT.IS", QT_TRANSLATE_NOOP("MarketProfile", "Retail Trade")),
            mp_item("XELKT.IS", QT_TRANSLATE_NOOP("MarketProfile", "Electricity")),
            mp_item("XILTM.IS", QT_TRANSLATE_NOOP("MarketProfile", "Telecommunications")),
            mp_item("XSGRT.IS", QT_TRANSLATE_NOOP("MarketProfile", "Insurance")),
            mp_item("XGMYO.IS", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate")),
            mp_item("XINSA.IS", QT_TRANSLATE_NOOP("MarketProfile", "Construction")),
            mp_item("XMADN.IS", QT_TRANSLATE_NOOP("MarketProfile", "Mining")),
            mp_item("XTRZM.IS", QT_TRANSLATE_NOOP("MarketProfile", "Travel & Leisure"))};
}

MpList mp_b3_sectors() {
    return {mp_item("IFNC.SA", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("IMAT.SA", QT_TRANSLATE_NOOP("MarketProfile", "Materials")),
            mp_item("UTIL.SA", QT_TRANSLATE_NOOP("MarketProfile", "Utilities")),
            mp_item("ICON.SA", QT_TRANSLATE_NOOP("MarketProfile", "Consumer")),
            mp_item("INDX.SA", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("IMOB.SA", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"))};
}

MpList mp_tiger200_sectors() {
    return {mp_item("139260.KS", QT_TRANSLATE_NOOP("MarketProfile", "IT")),
            mp_item("139270.KS", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
            mp_item("139290.KS", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Discretionary")),
            mp_item("227550.KS", QT_TRANSLATE_NOOP("MarketProfile", "Industrials")),
            mp_item("227540.KS", QT_TRANSLATE_NOOP("MarketProfile", "Health Care")),
            mp_item("315270.KS", QT_TRANSLATE_NOOP("MarketProfile", "Communication Services")),
            mp_item("139230.KS", QT_TRANSLATE_NOOP("MarketProfile", "Heavy Industry")),
            mp_item("139250.KS", QT_TRANSLATE_NOOP("MarketProfile", "Energy & Chemicals")),
            mp_item("139240.KS", QT_TRANSLATE_NOOP("MarketProfile", "Steel & Materials")),
            mp_item("139220.KS", QT_TRANSLATE_NOOP("MarketProfile", "Construction & Machinery")),
            mp_item("227560.KS", QT_TRANSLATE_NOOP("MarketProfile", "Consumer Staples"))};
}

const char* const kMpSetCsi = QT_TRANSLATE_NOOP("MarketProfile", "CSI 300 sector indices");
const char* const kMpSetHangSeng = QT_TRANSLATE_NOOP("MarketProfile", "Hang Seng sub-indices");
const char* const kMpSetIdx = QT_TRANSLATE_NOOP("MarketProfile", "IDX sector indices");
const char* const kMpSetBist = QT_TRANSLATE_NOOP("MarketProfile", "BIST sector indices");
const char* const kMpSetB3 = QT_TRANSLATE_NOOP("MarketProfile", "B3 sector indices");
const char* const kMpSetMoex = QT_TRANSLATE_NOOP("MarketProfile", "MOEX sector indices");
const char* const kMpSetTiger = QT_TRANSLATE_NOOP("MarketProfile", "KOSPI 200 sectors (TIGER ETFs)");
const char* const kMpSetUs = QT_TRANSLATE_NOOP("MarketProfile", "S&P 500 sectors (SPDR ETFs)");
const char* const kMpSetGlobal = QT_TRANSLATE_NOOP("MarketProfile", "Global sectors (iShares Global ETFs, US-listed)");
const char* const kMpSetStoxx = QT_TRANSLATE_NOOP("MarketProfile", "STOXX Europe 600 sectors (iShares ETFs, Xetra)");
const char* const kMpSetNse = QT_TRANSLATE_NOOP("MarketProfile", "NSE sectoral indices");
const char* const kMpSetTopix = QT_TRANSLATE_NOOP("MarketProfile", "TOPIX-17 sectors (NEXT FUNDS ETFs)");
const char* const kMpSetAsx = QT_TRANSLATE_NOOP("MarketProfile", "S&P/ASX 200 sector indices");
const char* const kMpSetTsx = QT_TRANSLATE_NOOP("MarketProfile", "S&P/TSX capped sectors (iShares ETFs)");

QStringList mp_us_movers() {
    return {"AAPL", "MSFT", "NVDA", "AMZN", "GOOGL", "META", "TSLA", "AVGO", "JPM", "LLY", "V",  "XOM", "UNH",
            "MA",   "WMT",  "COST", "HD",   "PG",    "JNJ",  "NFLX", "ORCL", "BAC", "CRM", "AMD", "KO", "PEP"};
}

// Facts that do not depend on a data source. `exchanges` and `options` are space separated.
struct MpFacts {
    const char* id;
    const char* country;
    const char* iso3;
    const char* exchanges;
    const char* benchmark_etf;
    const char* options;
    bool red_up;
    const char* calling_code;
    const char* central_bank;
    int tax_month;
    int tax_day;
    int long_term_months;
    double corporate_tax;
};

// Tax years, holding periods and corporate rates: docs/COUNTRY_COVERAGE.md names the sources.
const MpFacts kMpFacts[] = {
    {"US", "US", "USA", "NMS NGM NCM NYQ ASE", "SPY", "SPY QQQ IWM DIA AAPL MSFT NVDA TSLA", false, "+1",
     "Federal Reserve", 1, 1, 12, 21},
    {"CA", "CA", "CAN", "TOR", "XIU.TO", "", false, "+1", "Bank of Canada", 1, 1, 0, 26},
    {"BR", "BR", "BRA", "SAO", "BOVA11.SA", "", false, "+55", "Banco Central do Brasil", 1, 1, 0, 34},
    {"UK", "GB", "GBR", "LSE", "ISF.L", "", false, "+44", "Bank of England", 4, 6, 0, 25},
    {"DE", "DE", "DEU", "GER", "EXS1.DE", "", false, "+49", "European Central Bank", 1, 1, 0, 30.13},
    {"FR", "FR", "FRA", "PAR", "CAC.PA", "", false, "+33", "European Central Bank", 1, 1, 0, 25.83},
    {"IT", "IT", "ITA", "MIL", "ETFMIB.MI", "", false, "+39", "European Central Bank", 1, 1, 0, 27.81},
    {"ES", "ES", "ESP", "MCE", "BBVAI.MC", "", false, "+34", "European Central Bank", 1, 1, 0, 25},
    {"EU", "", "", "GER PAR MIL MCE AMS BRU VIE ISE LIS HEL", "EXSA.DE", "", false, "", "European Central Bank", 1, 1,
     0, 0},
    {"TR", "TR", "TUR", "IST", "ZPX30.IS", "", false, "+90", "Central Bank of the Republic of Turkey", 1, 1, 0, 25},
    {"RU", "RU", "RUS", "", "TMOS.ME", "", false, "+7", "Bank of Russia", 1, 1, 36, 25},
    {"IN", "IN", "IND", "NSI", "NIFTYBEES.NS", "NIFTY BANKNIFTY FINNIFTY MIDCPNIFTY", false, "+91",
     "Reserve Bank of India", 4, 1, 12, 25.17},
    {"JP", "JP", "JPN", "JPX", "1306.T", "", true, "+81", "Bank of Japan", 1, 1, 0, 29.74},
    {"CN", "CN", "CHN", "SHH SHZ", "510300.SS", "", true, "+86", "People's Bank of China", 1, 1, 0, 25},
    {"HK", "HK", "HKG", "HKG", "2800.HK", "", false, "+852", "Hong Kong Monetary Authority", 4, 1, 0, 16.5},
    {"TW", "TW", "TWN", "TAI TWO", "0050.TW", "", true, "+886", "Central Bank of the Republic of China (Taiwan)", 1, 1,
     0, 20},
    {"KR", "KR", "KOR", "KSC KOE", "069500.KS", "", true, "+82", "Bank of Korea", 1, 1, 0, 27.5},
    {"ID", "ID", "IDN", "JKT", "XIIT.JK", "", false, "+62", "Bank Indonesia", 1, 1, 0, 22},
    {"MY", "MY", "MYS", "KLS", "0820EA.KL", "", false, "+60", "Bank Negara Malaysia", 1, 1, 0, 24},
    {"SG", "SG", "SGP", "SES", "ES3.SI", "", false, "+65", "Monetary Authority of Singapore", 1, 1, 0, 17},
    {"VN", "VN", "VNM", "", "E1VFVN30.VN", "", false, "+84", "State Bank of Vietnam", 1, 1, 0, 20},
    {"AU", "AU", "AUS", "ASX", "STW.AX", "", false, "+61", "Reserve Bank of Australia", 7, 1, 12, 30},
    {"GLOBAL", "", "", "NMS NGM NCM NYQ ASE", "ACWI", "", false, "", "", 1, 1, 0, 0},
};

// Bond funds and exchange-traded funds listed in the market itself (space separated).
struct MpFunds {
    const char* id;
    const char* bonds;
    const char* etfs;
};
const MpFunds kMpFunds[] = {
    {"US", "^TNX ^TYX ^IRX ^FVX TLT IEF SHY BND AGG LQD HYG JNK", "SPY QQQ DIA EEM GLD XLK XLE XLF XLV VNQ IWM VTI"},
    {"CA", "XBB.TO ZAG.TO XSB.TO XLB.TO XCB.TO", "XIU.TO XIC.TO VFV.TO ZEB.TO XEG.TO XGD.TO XEQT.TO XDIV.TO"},
    {"BR", "IMAB11.SA IRFM11.SA B5P211.SA FIXA11.SA",
     "BOVA11.SA IVVB11.SA SMAL11.SA DIVO11.SA HASH11.SA GOLD11.SA BOVV11.SA XINA11.SA"},
    {"UK", "IGLT.L IGLS.L GLTL.L INXG.L SLXX.L VGOV.L", "ISF.L VUKE.L VMID.L VUSA.L CSP1.L VWRL.L EQQQ.L SGLN.L"},
    {"DE", "EXHA.DE EXX6.DE EXVM.DE IBCN.DE EUN4.DE EUNH.DE",
     "EXS1.DE EXS3.DE EXSA.DE EUNL.DE VWCE.DE SXR8.DE EXXT.DE 4GLD.DE"},
    {"FR", "OBLI.PA MTA.PA MTD.PA MTE.PA", "CAC.PA CACC.PA ESE.PA CW8.PA EWLD.PA PANX.PA PUST.PA PAEEM.PA"},
    {"IT", "IITB.MI BTP10.MI IBTM.MI IBGM.MI IEAC.MI",
     "ETFMIB.MI CSMIB.MI CSSPX.MI SWDA.MI VWCE.MI EIMI.MI EQQQ.MI PHAU.MI"},
    {"ES", "IEGA.AS IBGM.AS IBGL.AS IEAC.AS", "BBVAI.MC LYXIB.MC IBEXA.MC BBVAE.MC"},
    {"EU", "IEGA.AS IBGS.AS IBGM.AS IBGL.AS IEAC.AS IBCI.AS",
     "EXSA.DE EXW1.DE EUNL.DE VWCE.DE SXR8.DE CSPX.AS IWDA.AS VUSA.AS"},
    {"TR", "", "ZPX30.IS OPX30.IS ZPT10.IS GLDTR.IS ZGOLD.IS GMSTR.IS ZRE20.IS USDTR.IS"},
    {"RU", "RGBI.ME", "TMOS.ME SBMX.ME"},
    {"IN", "LTGILTBEES.NS GILT5YBEES.NS EBBETF0430.NS EBBETF0431.NS EBBETF0433.NS LIQUIDBEES.NS",
     "NIFTYBEES.NS BANKBEES.NS JUNIORBEES.NS ITBEES.NS GOLDBEES.NS SILVERBEES.NS MON100.NS"},
    {"JP", "2510.T 2561.T 236A.T 2511.T 2621.T 1482.T", "1306.T 1321.T 1570.T 1343.T 1489.T 2558.T 1655.T 1540.T"},
    {"CN", "511010.SS 511260.SS 511090.SS 511020.SS 511220.SS 511380.SS",
     "510300.SS 510050.SS 510500.SS 588000.SS 159915.SZ 512880.SS 518880.SS 513100.SS"},
    {"HK", "2819.HK 2829.HK 3141.HK", "2800.HK 2828.HK 3033.HK 3067.HK 2823.HK 3188.HK 3110.HK 2840.HK"},
    {"TW", "00679B.TWO 00687B.TWO 00720B.TWO 00937B.TWO 00933B.TWO",
     "0050.TW 006208.TW 0056.TW 00878.TW 00919.TW 00929.TW 00881.TW 00646.TW"},
    {"KR", "114260.KS 148070.KS 152380.KS 273130.KS 439870.KS",
     "069500.KS 102110.KS 229200.KS 122630.KS 360750.KS 133690.KS 091160.KS 132030.KS"},
    {"ID", "XISB.JK", "XIIT.JK R-LQ45X.JK XIJI.JK XBLQ.JK XCID.JK XIPI.JK"},
    {"MY", "0800EA.KL", "0820EA.KL 0838EA.KL 0828EA.KL 0829EA.KL 0827EA.KL"},
    {"SG", "A35.SI MBH.SI N6M.SI QL3.SI", "ES3.SI G3B.SI CLR.SI CFA.SI SRT.SI S27.SI O87.SI"},
    {"VN", "", "E1VFVN30.VN FUEVFVND.VN FUEVN100.VN FUESSVFL.VN FUESSV50.VN FUEKIV30.VN FUEMAV30.VN"},
    {"AU", "VAF.AX IAF.AX VGB.AX BOND.AX CRED.AX ILB.AX", "STW.AX VAS.AX A200.AX VHY.AX IVV.AX NDQ.AX VGS.AX GOLD.AX"},
    {"GLOBAL", "^TNX ^TYX ^IRX ^FVX TLT IEF SHY BND AGG LQD HYG JNK",
     "SPY QQQ DIA EEM GLD XLK XLE XLF XLV VNQ IWM VTI"},
};

QStringList mp_words(const char* s) {
    return QString::fromLatin1(s).split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

void mp_apply_facts(QVector<MarketProfile>& all) {
    for (MarketProfile& p : all) {
        const auto f = std::find_if(std::begin(kMpFacts), std::end(kMpFacts),
                                    [&p](const MpFacts& x) { return p.id == QLatin1String(x.id); });
        if (f == std::end(kMpFacts))
            continue;
        p.country = QString::fromLatin1(f->country);
        p.country_iso3 = QString::fromLatin1(f->iso3);
        p.primary_exchanges = mp_words(f->exchanges);
        p.benchmark_etf = QString::fromLatin1(f->benchmark_etf);
        p.option_underlyings = mp_words(f->options);
        p.red_up = f->red_up;
        p.calling_code = QString::fromLatin1(f->calling_code);
        p.central_bank = QString::fromLatin1(f->central_bank);
        p.tax_year_month = f->tax_month;
        p.tax_year_day = f->tax_day;
        p.long_term_months = f->long_term_months;
        p.corporate_tax_pct = f->corporate_tax;
        for (const MpFunds& x : kMpFunds) {
            if (p.id == QLatin1String(x.id)) {
                p.bonds = mp_words(x.bonds);
                p.etfs = mp_words(x.etfs);
            }
        }
    }
}

QVector<MarketProfile> mp_build_all() {
    QVector<MarketProfile> out;
    const MpList us_cmd = {mp_cmd("GC=F", "Gold", kMpMetals),         mp_cmd("SI=F", "Silver", kMpMetals),
                           mp_cmd("HG=F", "Copper", kMpMetals),       mp_cmd("CL=F", "WTI Crude", kMpEnergy),
                           mp_cmd("BZ=F", "Brent Crude", kMpEnergy),  mp_cmd("NG=F", "Natural Gas (HH)", kMpEnergy),
                           mp_cmd("RB=F", "Gasoline (RBOB)", kMpEnergy), mp_cmd("ZC=F", "Corn", kMpAgri),
                           mp_cmd("ZW=F", "Wheat", kMpAgri),          mp_cmd("ZS=F", "Soybeans", kMpAgri)};
    const MpList eu_cmd = {mp_cmd("BZ=F", "Brent Crude", kMpEnergy),  mp_cmd("TTF=F", "Dutch TTF Gas", kMpEnergy),
                           mp_cmd("CL=F", "WTI Crude", kMpEnergy),    mp_cmd("NG=F", "Natural Gas (HH)", kMpEnergy),
                           mp_cmd("GC=F", "Gold", kMpMetals),         mp_cmd("SI=F", "Silver", kMpMetals),
                           mp_cmd("HG=F", "Copper", kMpMetals),       mp_cmd("PL=F", "Platinum", kMpMetals),
                           mp_cmd("ZW=F", "Wheat", kMpAgri),          mp_cmd("CC=F", "Cocoa", kMpAgri)};
    const MpList eu_fx = {mp_item("EURUSD=X", "EUR/USD"),        mp_item("EURGBP=X", "EUR/GBP"),
                          mp_item("EURJPY=X", "EUR/JPY"),        mp_item("EURCHF=X", "EUR/CHF"),
                          mp_item("EURCNY=X", "EUR/CNY"),        mp_item("EURSEK=X", "EUR/SEK"),
                          mp_item("DX-Y.NYB", "US Dollar Index")};
    const MpList asia_cmd = {mp_cmd("GC=F", "Gold", kMpMetals),       mp_cmd("SI=F", "Silver", kMpMetals),
                             mp_cmd("HG=F", "Copper", kMpMetals),     mp_cmd("PL=F", "Platinum", kMpMetals),
                             mp_cmd("BZ=F", "Brent Crude", kMpEnergy), mp_cmd("CL=F", "WTI Crude", kMpEnergy),
                             mp_cmd("NG=F", "Natural Gas (HH)", kMpEnergy), mp_cmd("ZS=F", "Soybeans", kMpAgri),
                             mp_cmd("ZW=F", "Wheat", kMpAgri),        mp_cmd("SB=F", "Sugar", kMpAgri)};

    // ── United States ────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "US";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "United States");
        p.base_currency = "USD";
        p.countries = {"US"};
        p.benchmark = "^GSPC";
        p.volatility = {"^VIX", "^VIX9D", "^VIX3M", "^VVIX"};
        p.screener_regions = {"us"};
        p.large_cap_floor = 2e9;
        p.news_region = "US";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^GSPC", "S&P 500"),      mp_item("^DJI", "Dow Jones"),
                     mp_item("^IXIC", "Nasdaq Comp."), mp_item("^NDX", "Nasdaq 100"),
                     mp_item("^RUT", "Russell 2000"),  mp_item("^SP400", "S&P MidCap 400"),
                     mp_item("^NYA", "NYSE Composite"), mp_item("^SOX", "PHLX Semiconductor"),
                     mp_item("^DJT", "Dow Transports")};
        p.fx = {mp_item("DX-Y.NYB", "US Dollar Index"), mp_item("EURUSD=X", "EUR/USD"), mp_item("USDJPY=X", "USD/JPY"),
                mp_item("GBPUSD=X", "GBP/USD"),        mp_item("USDCAD=X", "USD/CAD"), mp_item("AUDUSD=X", "AUD/USD"),
                mp_item("USDCHF=X", "USD/CHF"),        mp_item("USDCNY=X", "USD/CNY"), mp_item("USDMXN=X", "USD/MXN")};
        p.commodities = us_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_us_sectors();
        p.sector_set_name = kMpSetUs;
        p.movers = mp_us_movers();
        p.venues = {"NYSE", "NASDAQ", "CME"};
        out.append(p);
    }
    // ── Canada ───────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "CA";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Canada");
        p.base_currency = "CAD";
        p.countries = {"CA", "US"};
        p.benchmark = "^GSPTSE";
        p.volatility = {"^VIX"};
        p.screener_regions = {"ca"};
        p.news_region = "CANADA";
        p.large_cap_floor = 2e9;
        p.rates_curve = "treasury";
        p.indices = {mp_item("^GSPTSE", "S&P/TSX Comp."), mp_item("^GSPC", "S&P 500"), mp_item("^DJI", "Dow Jones"),
                     mp_item("^IXIC", "Nasdaq Comp."),   mp_item("^RUT", "Russell 2000")};
        p.fx = {mp_item("USDCAD=X", "USD/CAD"), mp_item("EURCAD=X", "EUR/CAD"), mp_item("GBPCAD=X", "GBP/CAD"),
                mp_item("CADJPY=X", "CAD/JPY"), mp_item("AUDCAD=X", "AUD/CAD"), mp_item("EURUSD=X", "EUR/USD"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = us_cmd;
        p.crypto = mp_crypto("CAD");
        p.sectors = mp_tsx_sectors();
        p.sector_set_name = kMpSetTsx;
        p.movers = {"RY.TO", "TD.TO",  "SHOP.TO", "ENB.TO", "CNR.TO", "CP.TO",  "BMO.TO",
                    "BN.TO", "CNQ.TO", "SU.TO",   "TRI.TO", "ATD.TO", "BNS.TO", "CM.TO"};
        p.venues = {"TSX", "NYSE"};
        out.append(p);
    }
    // ── Brazil / Latin America ───────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "BR";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Brazil");
        p.base_currency = "BRL";
        p.countries = {"BR", "US"};
        p.benchmark = "^BVSP";
        p.volatility = {"^VXEWZ", "^VIX"}; // Cboe Brazil ETF volatility
        p.screener_regions = {"br"};
        p.large_cap_floor = 1e10;
        p.news_region = "LATAM";
        p.rates_curve = "treasury";
        // No Merval: Yahoo returns no data for ^MERV (or any Merval ticker) any more.
        p.indices = {mp_item("^BVSP", "Ibovespa"),         mp_item("IBXX.SA", "IBrX 100"),
                     mp_item("SMLL.SA", "Small Cap (B3)"), mp_item("IFIX.SA", "IFIX (REITs)"),
                     mp_item("^MXX", "IPC Mexico"),        mp_item("^GSPC", "S&P 500"),
                     mp_item("^DJI", "Dow Jones")};
        p.fx = {mp_item("USDBRL=X", "USD/BRL"), mp_item("EURBRL=X", "EUR/BRL"), mp_item("USDMXN=X", "USD/MXN"),
                mp_item("EURUSD=X", "EUR/USD"), mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = {mp_cmd("BZ=F", "Brent Crude", kMpEnergy), mp_cmd("CL=F", "WTI Crude", kMpEnergy),
                         mp_cmd("GC=F", "Gold", kMpMetals),         mp_cmd("SI=F", "Silver", kMpMetals),
                         mp_cmd("HG=F", "Copper", kMpMetals),       mp_cmd("KC=F", "Coffee", kMpAgri),
                         mp_cmd("SB=F", "Sugar", kMpAgri),          mp_cmd("ZS=F", "Soybeans", kMpAgri),
                         mp_cmd("ZC=F", "Corn", kMpAgri),           mp_cmd("LE=F", "Live Cattle", kMpAgri)};
        p.crypto = mp_crypto("USD"); // Yahoo has no BTC-BRL / ETH-BRL
        p.sectors = mp_b3_sectors();
        p.sector_set_name = kMpSetB3;
        p.movers = {"PETR4.SA", "VALE3.SA", "ITUB4.SA", "BBDC4.SA", "ABEV3.SA", "BBAS3.SA",
                    "WEGE3.SA", "B3SA3.SA", "RENT3.SA", "SUZB3.SA", "PRIO3.SA", "AXIA3.SA"}; // AXIA3 = ex-Eletrobras ELET3
        p.venues = {"B3", "BMV", "NYSE"};
        out.append(p);
    }
    // ── United Kingdom ───────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "UK";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "United Kingdom");
        p.base_currency = "GBP";
        p.countries = {"GB", "EU", "US"};
        p.benchmark = "^FTSE";
        p.volatility = {"^VIX"};
        p.screener_regions = {"gb"};
        p.large_cap_floor = 1e11; // GBp: Yahoo compares LSE caps in pence
        p.news_region = "UK";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^FTSE", "FTSE 100"),     mp_item("^FTMC", "FTSE 250"),
                     mp_item("^FTAS", "FTSE All-Share"), mp_item("^FTAI", "FTSE AIM All-Share"),
                     mp_item("^STOXX", "STOXX 600"),   mp_item("^STOXX50E", "Euro Stoxx 50"),
                     mp_item("^GDAXI", "DAX"),         mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("GBPUSD=X", "GBP/USD"), mp_item("EURGBP=X", "EUR/GBP"), mp_item("GBPJPY=X", "GBP/JPY"),
                mp_item("GBPCHF=X", "GBP/CHF"), mp_item("EURUSD=X", "EUR/USD"), mp_item("USDJPY=X", "USD/JPY"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("GBP");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"AZN.L",  "SHEL.L", "HSBA.L", "ULVR.L", "BP.L",   "RIO.L",  "GSK.L", "REL.L",
                    "DGE.L",  "BATS.L", "LSEG.L", "BARC.L", "LLOY.L", "NG.L",   "GLEN.L", "RR.L"};
        p.venues = {"LSE", "XETRA", "PARIS", "NYSE"};
        out.append(p);
    }
    // ── Germany ──────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "DE";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Germany");
        p.base_currency = "EUR";
        p.countries = {"DE", "EU", "US"};
        p.benchmark = "^GDAXI";
        p.volatility = {"^VIX"};
        p.screener_regions = {"de"};
        p.large_cap_floor = 2e9;
        p.news_region = "EU";
        p.rates_curve = "euro-curve";
        p.indices = {mp_item("^GDAXI", "DAX"),
                     mp_item("^MDAXI", "MDAX"),
                     mp_item("^SDAXI", "SDAX"),
                     mp_item("^TECDAX", "TecDAX"),
                     mp_item("^STOXX50E", "Euro Stoxx 50"),
                     mp_item("^STOXX", "STOXX 600"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = eu_fx;
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("EUR");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"SAP.DE", "SIE.DE",  "ALV.DE", "DTE.DE", "AIR.DE", "MUV2.DE", "RHM.DE",  "MBG.DE",
                    "BMW.DE", "VOW3.DE", "BAS.DE", "IFX.DE", "DHL.DE", "DBK.DE",  "EOAN.DE", "ADS.DE"};
        p.venues = {"XETRA", "FRA", "PARIS", "SIX"};
        out.append(p);
    }
    // ── France ───────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "FR";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "France");
        p.base_currency = "EUR";
        p.countries = {"FR", "EU", "US"};
        p.benchmark = "^FCHI";
        p.volatility = {"^VIX"};
        p.screener_regions = {"fr"};
        p.large_cap_floor = 2e9;
        p.news_region = "EU";
        p.rates_curve = "euro-curve";
        p.indices = {mp_item("^FCHI", "CAC 40"), mp_item("^CN20", "CAC Next 20"),       mp_item("^SBF120", "SBF 120"),
                     mp_item("^GDAXI", "DAX"),   mp_item("^STOXX50E", "Euro Stoxx 50"), mp_item("^STOXX", "STOXX 600"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = eu_fx;
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("EUR");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"MC.PA",  "TTE.PA", "OR.PA", "RMS.PA", "SAN.PA", "AIR.PA", "SU.PA",  "AI.PA",
                    "BNP.PA", "CS.PA",  "EL.PA", "SAF.PA", "DG.PA",  "GLE.PA", "KER.PA", "ORA.PA"};
        p.venues = {"PARIS", "AMSTERDAM", "XETRA"};
        out.append(p);
    }
    // ── Italy ────────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "IT";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Italy");
        p.base_currency = "EUR";
        p.countries = {"IT", "EU", "US"};
        p.benchmark = "FTSEMIB.MI";
        p.volatility = {"^VIX"};
        p.screener_regions = {"it"};
        p.large_cap_floor = 2e9;
        p.news_region = "EU";
        p.rates_curve = "euro-curve";
        p.indices = {mp_item("FTSEMIB.MI", "FTSE MIB"),
                     mp_item("ITMC.MI", "FTSE Italia Mid Cap"),
                     mp_item("ITLMS.MI", "FTSE Italia All-Share"),
                     mp_item("^GDAXI", "DAX"),
                     mp_item("^STOXX50E", "Euro Stoxx 50"),
                     mp_item("^STOXX", "STOXX 600"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = eu_fx;
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("EUR");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"ENEL.MI", "ISP.MI",   "UCG.MI", "ENI.MI", "RACE.MI", "STLAM.MI", "G.MI",    "PRY.MI",
                    "LDO.MI",  "STMMI.MI", "TRN.MI", "SRG.MI", "PST.MI",  "TIT.MI",   "BAMI.MI", "MONC.MI"};
        p.venues = {"MILAN", "XETRA", "PARIS"};
        out.append(p);
    }
    // ── Spain ────────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "ES";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Spain");
        p.base_currency = "EUR";
        p.countries = {"ES", "EU", "US"};
        p.benchmark = "^IBEX";
        p.volatility = {"^VIX"};
        p.screener_regions = {"es"};
        p.large_cap_floor = 2e9;
        p.news_region = "EU";
        p.rates_curve = "euro-curve";
        p.indices = {
            mp_item("^IBEX", "IBEX 35"), mp_item("INDC.MC", "IBEX Medium Cap"), mp_item("INDS.MC", "IBEX Small Cap"),
            mp_item("^FCHI", "CAC 40"),  mp_item("^STOXX50E", "Euro Stoxx 50"), mp_item("^STOXX", "STOXX 600"),
            mp_item("^GSPC", "S&P 500")};
        p.fx = eu_fx;
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("EUR");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"SAN.MC", "ITX.MC", "IBE.MC", "BBVA.MC", "TEF.MC",  "CABK.MC", "AENA.MC", "FER.MC",
                    "REP.MC", "ACS.MC", "AMS.MC", "ELE.MC",  "CLNX.MC", "IAG.MC",  "SAB.MC",  "NTGY.MC"};
        p.venues = {"BME", "XETRA", "PARIS"};
        out.append(p);
    }
    // ── Turkey ───────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "TR";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Turkey");
        p.base_currency = "TRY";
        p.countries = {"TR", "EU", "US"};
        p.benchmark = "XU100.IS";
        p.volatility = {"^VIX"};
        p.screener_regions = {"tr"};
        p.large_cap_floor = 3e10;
        p.news_region = "MENA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("XU100.IS", "BIST 100"),
                     mp_item("XU030.IS", "BIST 30"),
                     mp_item("XUTUM.IS", "BIST All Shares"),
                     mp_item("XK100.IS", "BIST Participation 100"),
                     mp_item("^STOXX", "STOXX 600"),
                     mp_item("^GDAXI", "DAX"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDTRY=X", "USD/TRY"), mp_item("EURTRY=X", "EUR/TRY"), mp_item("GBPTRY=X", "GBP/TRY"),
                mp_item("CHFTRY=X", "CHF/TRY"), mp_item("EURUSD=X", "EUR/USD"), mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = {mp_cmd("GC=F", "Gold", kMpMetals),        mp_cmd("SI=F", "Silver", kMpMetals),
                         mp_cmd("BZ=F", "Brent Crude", kMpEnergy), mp_cmd("TTF=F", "Dutch TTF Gas", kMpEnergy),
                         mp_cmd("CL=F", "WTI Crude", kMpEnergy),   mp_cmd("HG=F", "Copper", kMpMetals),
                         mp_cmd("PL=F", "Platinum", kMpMetals),    mp_cmd("ZW=F", "Wheat", kMpAgri),
                         mp_cmd("CT=F", "Cotton", kMpAgri),        mp_cmd("ZC=F", "Corn", kMpAgri)};
        p.crypto = mp_crypto("USD"); // Yahoo has no BTC-TRY / ETH-TRY
        p.sectors = mp_bist_sectors();
        p.sector_set_name = kMpSetBist;
        p.movers = {"THYAO.IS", "ASELS.IS", "GARAN.IS", "KCHOL.IS", "TUPRS.IS", "BIMAS.IS", "AKBNK.IS", "ISCTR.IS",
                    "EREGL.IS", "SAHOL.IS", "YKBNK.IS", "FROTO.IS", "TCELL.IS", "SISE.IS",  "PGSUS.IS", "TOASO.IS"};
        p.venues = {"ISTANBUL", "XETRA", "LSE"};
        out.append(p);
    }
    // ── Russia ───────────────────────────────────────────────────────────────
    // Yahoo stopped carrying Moscow in 2022: .ME symbols are quoted by the Moscow Exchange source only.
    {
        MarketProfile p;
        p.id = "RU";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Russia");
        p.base_currency = "RUB";
        p.countries = {"RU", "US"};
        p.news_region = "CIS";
        p.benchmark = "IMOEX.ME";
        p.volatility = {"RVI.ME", "^VIX"}; // Russian Volatility Index
        p.large_cap_floor = 1e11;
        p.rates_curve = "treasury";
        p.indices = {mp_item("IMOEX.ME", "MOEX Russia"),
                     mp_item("RTSI.ME", "RTS"),
                     mp_item("MOEXBC.ME", "MOEX Blue Chip"),
                     mp_item("MCXSM.ME", "MOEX Small Cap"),
                     mp_item("RGBI.ME", "Russian Government Bonds"),
                     mp_item("000001.SS", "SSE Composite"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDRUB=X", "USD/RUB"), mp_item("CNYRUB=X", "CNY/RUB"), mp_item("EURRUB=X", "EUR/RUB"),
                mp_item("USDCNY=X", "USD/CNY"), mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = {mp_cmd("BZ=F", "Brent Crude", kMpEnergy),      mp_cmd("TTF=F", "Dutch TTF Gas", kMpEnergy),
                         mp_cmd("NG=F", "Natural Gas (HH)", kMpEnergy), mp_cmd("GC=F", "Gold", kMpMetals),
                         mp_cmd("SI=F", "Silver", kMpMetals),           mp_cmd("PA=F", "Palladium", kMpMetals),
                         mp_cmd("PL=F", "Platinum", kMpMetals),         mp_cmd("ALI=F", "Aluminium", kMpMetals),
                         mp_cmd("HG=F", "Copper", kMpMetals),           mp_cmd("ZW=F", "Wheat", kMpAgri)};
        p.crypto = mp_crypto("USD");
        p.sectors = {mp_item("MOEXOG.ME", QT_TRANSLATE_NOOP("MarketProfile", "Oil & Gas")),
                     mp_item("MOEXFN.ME", QT_TRANSLATE_NOOP("MarketProfile", "Financials")),
                     mp_item("MOEXMM.ME", QT_TRANSLATE_NOOP("MarketProfile", "Metals & Mining")),
                     mp_item("MOEXIT.ME", QT_TRANSLATE_NOOP("MarketProfile", "Technology")),
                     mp_item("MOEXCN.ME", QT_TRANSLATE_NOOP("MarketProfile", "Consumer")),
                     mp_item("MOEXCH.ME", QT_TRANSLATE_NOOP("MarketProfile", "Chemicals")),
                     mp_item("MOEXEU.ME", QT_TRANSLATE_NOOP("MarketProfile", "Electricity")),
                     mp_item("MOEXTN.ME", QT_TRANSLATE_NOOP("MarketProfile", "Transportation & Logistics")),
                     mp_item("MOEXRE.ME", QT_TRANSLATE_NOOP("MarketProfile", "Real Estate"))};
        p.sector_set_name = kMpSetMoex;
        p.movers = {"SBER.ME", "GAZP.ME", "LKOH.ME", "ROSN.ME", "NVTK.ME", "GMKN.ME", "YDEX.ME", "T.ME",
                    "TATN.ME", "VTBR.ME", "PLZL.ME", "SNGS.ME", "MGNT.ME", "MOEX.ME", "CHMF.ME", "NLMK.ME"};
        p.venues = {"MOEX", "SSE", "HKEX"};
        out.append(p);
    }
    // ── Eurozone ─────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "EU";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Eurozone");
        p.base_currency = "EUR";
        p.countries = {"EU", "DE", "FR", "IT", "ES", "NL"};
        p.benchmark = "^STOXX";
        p.volatility = {"^VIX"};
        p.screener_regions = {"de", "fr", "it", "es", "nl", "be", "at", "ie", "pt", "fi"};
        p.large_cap_floor = 2e9;
        p.news_region = "EU";
        p.rates_curve = "euro-curve";
        p.indices = {mp_item("^STOXX50E", "Euro Stoxx 50"), mp_item("^STOXX", "STOXX 600"),
                     mp_item("^GDAXI", "DAX"),              mp_item("^FCHI", "CAC 40"),
                     mp_item("FTSEMIB.MI", "FTSE MIB"),     mp_item("^IBEX", "IBEX 35"),
                     mp_item("^AEX", "AEX"),                mp_item("^SSMI", "SMI")};
        p.fx = eu_fx;
        p.commodities = eu_cmd;
        p.crypto = mp_crypto("EUR");
        p.sectors = mp_stoxx_sectors();
        p.sector_set_name = kMpSetStoxx;
        p.movers = {"ASML.AS", "SAP.DE", "MC.PA",  "SIE.DE",  "TTE.PA",  "SAN.PA", "OR.PA",   "ALV.DE",
                    "AIR.PA",  "RMS.PA", "DTE.DE", "BNP.PA",  "IBE.MC",  "ENEL.MI", "SU.PA", "INGA.AS"};
        p.venues = {"XETRA", "PARIS", "AMSTERDAM", "MILAN", "BME", "SIX"};
        out.append(p);
    }
    // ── India ────────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "IN";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "India");
        p.base_currency = "INR";
        p.countries = {"IN", "US"};
        p.benchmark = "^NSEI";
        p.volatility = {"^INDIAVIX", "^VIX"};
        p.screener_regions = {"in"};
        p.large_cap_floor = 1e11;
        p.news_region = "INDIA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^NSEI", "Nifty 50"),    mp_item("^BSESN", "Sensex"),     mp_item("^NSEBANK", "Bank Nifty"),
                     mp_item("^CNXIT", "Nifty IT"),   mp_item("^GSPC", "S&P 500"),     mp_item("^N225", "Nikkei 225"),
                     mp_item("^HSI", "Hang Seng")};
        p.fx = {mp_item("USDINR=X", "USD/INR"), mp_item("EURINR=X", "EUR/INR"), mp_item("GBPINR=X", "GBP/INR"),
                mp_item("JPYINR=X", "JPY/INR"), mp_item("EURUSD=X", "EUR/USD"), mp_item("USDCNY=X", "USD/CNY"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("INR");
        p.sectors = mp_india_sectors();
        p.sector_set_name = kMpSetNse;
        p.movers = {"RELIANCE.NS",  "HDFCBANK.NS",   "ICICIBANK.NS", "INFY.NS",   "TCS.NS",      "BHARTIARTL.NS",
                    "ITC.NS",       "LT.NS",         "SBIN.NS",      "HINDUNILVR.NS", "KOTAKBANK.NS", "AXISBANK.NS",
                    "BAJFINANCE.NS", "MARUTI.NS",    "SUNPHARMA.NS", "TMPV.NS"}; // TMPV = Tata Motors after the demerger
        p.venues = {"NSE", "BSE"};
        out.append(p);
    }
    // ── Japan ────────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "JP";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Japan");
        p.base_currency = "JPY";
        p.countries = {"JP", "US"};
        p.benchmark = "^N225";
        p.volatility = {"^VIX"};
        p.screener_regions = {"jp"};
        p.large_cap_floor = 3e11;
        p.news_region = "JAPAN";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^N225", "Nikkei 225"), mp_item("1306.T", "TOPIX ETF (1306)"),
                     mp_item("^HSI", "Hang Seng"),   mp_item("000001.SS", "SSE Composite"),
                     mp_item("^KS11", "KOSPI"),      mp_item("^TWII", "TAIEX"),
                     mp_item("^GSPC", "S&P 500"),    mp_item("^IXIC", "Nasdaq Comp.")};
        p.fx = {mp_item("USDJPY=X", "USD/JPY"), mp_item("EURJPY=X", "EUR/JPY"), mp_item("GBPJPY=X", "GBP/JPY"),
                mp_item("AUDJPY=X", "AUD/JPY"), mp_item("CNYJPY=X", "CNY/JPY"), mp_item("EURUSD=X", "EUR/USD"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("JPY");
        p.sectors = mp_topix17_sectors();
        p.sector_set_name = kMpSetTopix;
        p.movers = {"7203.T", "6758.T", "8306.T", "9984.T", "6861.T", "9432.T", "8035.T", "6501.T",
                    "4063.T", "7974.T", "8316.T", "9983.T", "6098.T", "4502.T", "8058.T", "7011.T"};
        p.venues = {"TSE", "HKEX", "SSE"};
        out.append(p);
    }
    // ── China (mainland) ─────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "CN";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "China");
        p.base_currency = "CNY";
        p.countries = {"CN", "HK", "US"};
        p.benchmark = "000001.SS";
        p.volatility = {"^VIX"};
        p.screener_regions = {"cn"};
        p.large_cap_floor = 2e10;
        p.news_region = "CHINA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("000001.SS", "SSE Composite"), mp_item("399001.SZ", "SZSE Component"),
                     mp_item("000300.SS", "CSI 300"),       mp_item("399006.SZ", "ChiNext"),
                     mp_item("000688.SS", "STAR 50"),       mp_item("000905.SS", "CSI 500"),
                     mp_item("^HSI", "Hang Seng"),          mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDCNY=X", "USD/CNY"),        mp_item("CNH=X", "USD/CNH"),    mp_item("HKDCNY=X", "HKD/CNY"),
                mp_item("EURCNY=X", "EUR/CNY"),        mp_item("JPYCNY=X", "JPY/CNY"), mp_item("GBPCNY=X", "GBP/CNY"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_csi300_sectors();
        p.sector_set_name = kMpSetCsi;
        p.movers = {"600519.SS", "601398.SS", "300750.SZ", "601318.SS", "002594.SZ", "600036.SS",
                    "000858.SZ", "601857.SS", "688981.SS", "000333.SZ", "601288.SS", "600900.SS",
                    "601088.SS", "600028.SS", "300059.SZ", "000001.SZ"};
        p.venues = {"SSE", "SZSE", "HKEX"};
        out.append(p);
    }
    // ── Hong Kong ────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "HK";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Hong Kong");
        p.base_currency = "HKD";
        p.countries = {"HK", "CN", "US"};
        p.benchmark = "^HSI";
        p.volatility = {"^HSIL", "^VIX"}; // HSI Volatility Index
        p.screener_regions = {"hk"};
        p.large_cap_floor = 1.5e10;
        p.news_region = "CHINA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^HSI", "Hang Seng"),      mp_item("HSTECH.HK", "Hang Seng TECH"),
                     mp_item("^HSCE", "HS China Ent."), mp_item("000001.SS", "SSE Composite"),
                     mp_item("000300.SS", "CSI 300"),   mp_item("^TWII", "TAIEX"),
                     mp_item("^N225", "Nikkei 225"),    mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDHKD=X", "USD/HKD"),        mp_item("CNYHKD=X", "CNY/HKD"), mp_item("EURHKD=X", "EUR/HKD"),
                mp_item("GBPHKD=X", "GBP/HKD"),        mp_item("JPYHKD=X", "JPY/HKD"), mp_item("CNH=X", "USD/CNH"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_hang_seng_sectors();
        p.sector_set_name = kMpSetHangSeng;
        p.movers = {"0700.HK", "9988.HK", "0005.HK", "1299.HK", "3690.HK", "0939.HK", "0388.HK", "1810.HK",
                    "0941.HK", "1211.HK", "2318.HK", "9618.HK", "0883.HK", "0001.HK", "0016.HK", "0002.HK"};
        p.venues = {"HKEX", "SSE", "SZSE", "SGX"};
        out.append(p);
    }
    // ── Taiwan ───────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "TW";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Taiwan");
        p.base_currency = "TWD";
        p.countries = {"TW", "US"};
        p.benchmark = "^TWII";
        p.volatility = {"^VIX"};
        p.screener_regions = {"tw"};
        p.large_cap_floor = 5e10;
        p.news_region = "ASIA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^TWII", "TAIEX"),
                     mp_item("0050.TW", "Taiwan 50 ETF (0050)"),
                     mp_item("006201.TWO", "TPEx 50 ETF (006201)"),
                     mp_item("^SOX", "PHLX Semiconductor"),
                     mp_item("^N225", "Nikkei 225"),
                     mp_item("^KS11", "KOSPI"),
                     mp_item("^HSI", "Hang Seng"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDTWD=X", "USD/TWD"),        mp_item("JPYTWD=X", "JPY/TWD"), mp_item("EURTWD=X", "EUR/TWD"),
                mp_item("CNYTWD=X", "CNY/TWD"),        mp_item("HKDTWD=X", "HKD/TWD"), mp_item("USDJPY=X", "USD/JPY"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_global_sectors();
        p.sector_set_name = kMpSetGlobal;
        p.movers = {"2330.TW", "2317.TW", "2454.TW", "2308.TW", "2382.TW", "2881.TW", "2882.TW", "2412.TW",
                    "2891.TW", "3711.TW", "2303.TW", "2886.TW", "1303.TW", "3008.TW", "2002.TW", "1301.TW"};
        p.venues = {"TWSE", "TPEX", "TSE", "HKEX"};
        out.append(p);
    }
    // ── South Korea ──────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "KR";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "South Korea");
        p.base_currency = "KRW";
        p.countries = {"KR", "US"};
        p.benchmark = "^KS11";
        p.volatility = {"^VIX"};
        p.screener_regions = {"kr"};
        p.large_cap_floor = 2.5e12;
        p.news_region = "KOREA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^KS11", "KOSPI"),        mp_item("^KQ11", "KOSDAQ"), mp_item("^N225", "Nikkei 225"),
                     mp_item("^HSI", "Hang Seng"),     mp_item("000001.SS", "SSE Composite"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDKRW=X", "USD/KRW"), mp_item("EURKRW=X", "EUR/KRW"), mp_item("JPYKRW=X", "JPY/KRW"),
                mp_item("CNYKRW=X", "CNY/KRW"), mp_item("USDJPY=X", "USD/JPY"), mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("KRW");
        p.sectors = mp_tiger200_sectors();
        p.sector_set_name = kMpSetTiger;
        p.movers = {"005930.KS", "000660.KS", "373220.KS", "207940.KS", "005380.KS",
                    "000270.KS", "068270.KS", "035420.KS", "105560.KS", "055550.KS"};
        p.venues = {"KRX", "TSE", "HKEX"};
        out.append(p);
    }
    // ── Indonesia ────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "ID";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Indonesia");
        p.base_currency = "IDR";
        p.countries = {"ID", "US"};
        p.benchmark = "^JKSE";
        p.volatility = {"^VIX"};
        p.screener_regions = {"id"};
        p.large_cap_floor = 1e13;
        p.news_region = "SEA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^JKSE", "IDX Composite"), mp_item("^JKLQ45", "LQ45"),
                     mp_item("IDX30.JK", "IDX30"),      mp_item("^JKII", "Jakarta Islamic"),
                     mp_item("^STI", "Straits Times"),  mp_item("^KLSE", "FTSE Bursa Malaysia KLCI"),
                     mp_item("^HSI", "Hang Seng"),      mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDIDR=X", "USD/IDR"),        mp_item("SGDIDR=X", "SGD/IDR"), mp_item("EURIDR=X", "EUR/IDR"),
                mp_item("JPYIDR=X", "JPY/IDR"),        mp_item("CNYIDR=X", "CNY/IDR"), mp_item("AUDIDR=X", "AUD/IDR"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;    // no palm oil or coal: Yahoo's contracts stopped updating
        p.crypto = mp_crypto("USD"); // Yahoo has no BTC-IDR / ETH-IDR
        p.sectors = mp_idx_sectors();
        p.sector_set_name = kMpSetIdx;
        p.movers = {"BBCA.JK", "BBRI.JK", "BMRI.JK", "TLKM.JK", "ASII.JK", "BBNI.JK", "TPIA.JK", "BREN.JK",
                    "AMMN.JK", "ICBP.JK", "UNVR.JK", "UNTR.JK", "KLBF.JK", "ANTM.JK", "INDF.JK", "GOTO.JK"};
        p.venues = {"IDX", "SGX", "HKEX"};
        out.append(p);
    }
    // ── Malaysia ─────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "MY";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Malaysia");
        p.base_currency = "MYR";
        p.countries = {"MY", "US"};
        p.benchmark = "^KLSE";
        p.volatility = {"^VIX"};
        p.screener_regions = {"my"};
        p.large_cap_floor = 5e9;
        p.news_region = "SEA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^KLSE", "FTSE Bursa Malaysia KLCI"),
                     mp_item("^STI", "Straits Times"),
                     mp_item("^JKSE", "IDX Composite"),
                     mp_item("^SET.BK", "SET Index"),
                     mp_item("^HSI", "Hang Seng"),
                     mp_item("^N225", "Nikkei 225"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDMYR=X", "USD/MYR"),        mp_item("SGDMYR=X", "SGD/MYR"), mp_item("EURMYR=X", "EUR/MYR"),
                mp_item("GBPMYR=X", "GBP/MYR"),        mp_item("CNYMYR=X", "CNY/MYR"), mp_item("AUDMYR=X", "AUD/MYR"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_global_sectors();
        p.sector_set_name = kMpSetGlobal;
        p.movers = {"1155.KL", "1295.KL", "1023.KL", "5347.KL", "5819.KL", "1066.KL", "5225.KL", "8869.KL",
                    "4707.KL", "5681.KL", "6033.KL", "3816.KL", "1961.KL", "4197.KL", "6012.KL", "6947.KL"};
        p.venues = {"MYX", "SGX", "HKEX"};
        out.append(p);
    }
    // ── Singapore ────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "SG";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Singapore");
        p.base_currency = "SGD";
        p.countries = {"SG", "US"};
        p.benchmark = "^STI";
        p.volatility = {"^VIX"};
        p.screener_regions = {"sg"};
        p.large_cap_floor = 2e9;
        p.news_region = "SEA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^STI", "Straits Times"),
                     mp_item("^KLSE", "FTSE Bursa Malaysia KLCI"),
                     mp_item("^JKSE", "IDX Composite"),
                     mp_item("^HSI", "Hang Seng"),
                     mp_item("000001.SS", "SSE Composite"),
                     mp_item("^N225", "Nikkei 225"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDSGD=X", "USD/SGD"),        mp_item("EURSGD=X", "EUR/SGD"), mp_item("GBPSGD=X", "GBP/SGD"),
                mp_item("SGDMYR=X", "SGD/MYR"),        mp_item("SGDIDR=X", "SGD/IDR"), mp_item("SGDCNY=X", "SGD/CNY"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_global_sectors();
        p.sector_set_name = kMpSetGlobal;
        p.movers = {"D05.SI", "O39.SI",  "U11.SI",  "Z74.SI", "S68.SI", "C6L.SI", "S63.SI", "BN4.SI",
                    "J36.SI", "C38U.SI", "A17U.SI", "F34.SI", "9CI.SI", "U96.SI", "Y92.SI", "G13.SI"};
        p.venues = {"SGX", "HKEX", "MYX"};
        out.append(p);
    }
    // ── Vietnam ──────────────────────────────────────────────────────────────
    // Yahoo's screener has no Vietnamese shares: tiles use `movers`.
    {
        MarketProfile p;
        p.id = "VN";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Vietnam");
        p.base_currency = "VND";
        p.countries = {"VN", "US"};
        p.benchmark = "^VNINDEX.VN";
        p.volatility = {"^VIX"};
        p.large_cap_floor = 5e13;
        p.news_region = "SEA";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^VNINDEX.VN", "VN-Index"),
                     mp_item("E1VFVN30.VN", "VN30 ETF (E1VFVN30)"),
                     mp_item("FUEVFVND.VN", "VN Diamond ETF (FUEVFVND)"),
                     mp_item("^SET.BK", "SET Index"),
                     mp_item("^JKSE", "IDX Composite"),
                     mp_item("^HSI", "Hang Seng"),
                     mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("USDVND=X", "USD/VND"), mp_item("EURVND=X", "EUR/VND"), mp_item("JPYVND=X", "JPY/VND"),
                mp_item("CNYVND=X", "CNY/VND"), mp_item("USDCNY=X", "USD/CNY"), mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_global_sectors();
        p.sector_set_name = kMpSetGlobal;
        p.movers = {"VCB.VN", "VIC.VN", "FPT.VN", "HPG.VN", "BID.VN", "TCB.VN", "CTG.VN", "VHM.VN",
                    "VNM.VN", "MBB.VN", "GAS.VN", "VPB.VN", "MWG.VN", "MSN.VN", "ACB.VN", "SSI.VN"};
        p.venues = {"HOSE", "HNX", "SGX"};
        out.append(p);
    }
    // ── Australia & New Zealand ──────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "AU";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Australia & New Zealand");
        p.base_currency = "AUD";
        p.countries = {"AU", "NZ", "US"};
        p.benchmark = "^AXJO";
        p.volatility = {"^AXVI", "^VIX"};
        p.screener_regions = {"au"};
        p.large_cap_floor = 2e9;
        p.news_region = "ANZ";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^AXJO", "S&P/ASX 200"), mp_item("^AORD", "All Ordinaries"), mp_item("^NZ50", "NZX 50"),
                     mp_item("^N225", "Nikkei 225"),  mp_item("^HSI", "Hang Seng"),       mp_item("^GSPC", "S&P 500")};
        p.fx = {mp_item("AUDUSD=X", "AUD/USD"), mp_item("NZDUSD=X", "NZD/USD"), mp_item("AUDJPY=X", "AUD/JPY"),
                mp_item("EURAUD=X", "EUR/AUD"), mp_item("AUDCNY=X", "AUD/CNY"), mp_item("AUDNZD=X", "AUD/NZD"),
                mp_item("DX-Y.NYB", "US Dollar Index")};
        p.commodities = asia_cmd;
        p.crypto = mp_crypto("AUD");
        p.sectors = mp_asx_sectors();
        p.sector_set_name = kMpSetAsx;
        p.movers = {"BHP.AX", "CBA.AX", "CSL.AX", "NAB.AX", "WBC.AX", "ANZ.AX", "WES.AX",
                    "MQG.AX", "FMG.AX", "WDS.AX", "TLS.AX", "RIO.AX", "GMG.AX", "TCL.AX"};
        p.venues = {"ASX", "NZX", "TSE"};
        out.append(p);
    }
    // ── Global ───────────────────────────────────────────────────────────────
    {
        MarketProfile p;
        p.id = "GLOBAL";
        p.name = QT_TRANSLATE_NOOP("MarketProfile", "Global");
        p.base_currency = "USD";
        p.benchmark = "^GSPC";
        p.volatility = {"^VIX", "^VIX3M"};
        p.screener_regions = {"us"};
        p.large_cap_floor = 2e9;
        p.news_region = "GLOBAL";
        p.rates_curve = "treasury";
        p.indices = {mp_item("^GSPC", "S&P 500"),         mp_item("^IXIC", "Nasdaq Comp."),
                     mp_item("^STOXX50E", "Euro Stoxx 50"), mp_item("^FTSE", "FTSE 100"),
                     mp_item("^GDAXI", "DAX"),             mp_item("^N225", "Nikkei 225"),
                     mp_item("^HSI", "Hang Seng"),         mp_item("000001.SS", "SSE Composite"),
                     mp_item("^NSEI", "Nifty 50"),         mp_item("^AXJO", "S&P/ASX 200"),
                     mp_item("^BVSP", "Ibovespa")};
        p.fx = {mp_item("DX-Y.NYB", "US Dollar Index"), mp_item("EURUSD=X", "EUR/USD"), mp_item("USDJPY=X", "USD/JPY"),
                mp_item("GBPUSD=X", "GBP/USD"),        mp_item("USDCNY=X", "USD/CNY"), mp_item("AUDUSD=X", "AUD/USD"),
                mp_item("USDCHF=X", "USD/CHF"),        mp_item("USDINR=X", "USD/INR")};
        p.commodities = us_cmd;
        p.crypto = mp_crypto("USD");
        p.sectors = mp_global_sectors();
        p.sector_set_name = kMpSetGlobal;
        p.movers = mp_us_movers();
        p.venues = {"NYSE", "LSE", "XETRA", "TSE", "HKEX", "NSE"};
        out.append(p);
    }
    mp_apply_facts(out);
    return out;
}

GlobalIndex mp_gi(const char* sym, const char* label, const char* region, const char* venue) {
    GlobalIndex g;
    g.symbol = QString::fromLatin1(sym);
    g.label = QString::fromUtf8(label);
    g.region = QString::fromLatin1(region);
    g.venue = QString::fromLatin1(venue);
    return g;
}

} // namespace

const QVector<GlobalIndex>& global_index_universe() {
    static const char* const am = QT_TRANSLATE_NOOP("MarketProfile", "Americas");
    static const char* const eu = QT_TRANSLATE_NOOP("MarketProfile", "Europe");
    static const char* const me = QT_TRANSLATE_NOOP("MarketProfile", "Middle East & Africa");
    static const char* const ap = QT_TRANSLATE_NOOP("MarketProfile", "Asia-Pacific");
    static const QVector<GlobalIndex> kAll = {
        mp_gi("^GSPC", "S&P 500", am, "NYSE"),
        mp_gi("^DJI", "Dow Jones", am, "NYSE"),
        mp_gi("^IXIC", "Nasdaq Comp.", am, "NASDAQ"),
        mp_gi("^RUT", "Russell 2000", am, "NYSE"),
        mp_gi("^GSPTSE", "S&P/TSX Comp.", am, "TSX"),
        mp_gi("^BVSP", "Ibovespa", am, "B3"),
        mp_gi("^MXX", "IPC Mexico", am, "BMV"),
        mp_gi("^STOXX50E", "Euro Stoxx 50", eu, "XETRA"),
        mp_gi("^STOXX", "STOXX 600", eu, "XETRA"),
        mp_gi("^FTSE", "FTSE 100", eu, "LSE"),
        mp_gi("^GDAXI", "DAX", eu, "XETRA"),
        mp_gi("^FCHI", "CAC 40", eu, "PARIS"),
        mp_gi("FTSEMIB.MI", "FTSE MIB", eu, "MILAN"),
        mp_gi("^IBEX", "IBEX 35", eu, "BME"),
        mp_gi("^AEX", "AEX", eu, "AMSTERDAM"),
        mp_gi("^SSMI", "SMI", eu, "SIX"),
        mp_gi("XU100.IS", "BIST 100", eu, "ISTANBUL"),
        mp_gi("^TASI.SR", "Tadawul All Share", me, "TADAWUL"),
        mp_gi("^TA125.TA", "TA-125", me, "TASE"),
        mp_gi("^J203.JO", "FTSE/JSE All Share", me, "JSE"),
        mp_gi("^N225", "Nikkei 225", ap, "TSE"),
        mp_gi("^HSI", "Hang Seng", ap, "HKEX"),
        mp_gi("000001.SS", "SSE Composite", ap, "SSE"),
        mp_gi("399001.SZ", "SZSE Component", ap, "SZSE"),
        mp_gi("^KS11", "KOSPI", ap, "KRX"),
        mp_gi("^TWII", "TAIEX", ap, "TWSE"),
        mp_gi("^NSEI", "Nifty 50", ap, "NSE"),
        mp_gi("^BSESN", "Sensex", ap, "BSE"),
        mp_gi("^STI", "Straits Times", ap, "SGX"),
        mp_gi("^JKSE", "IDX Composite", ap, "IDX"),
        mp_gi("^KLSE", "FTSE Bursa Malaysia KLCI", ap, "MYX"),
        mp_gi("^SET.BK", "SET Index", ap, "SET"),
        mp_gi("^VNINDEX.VN", "VN-Index", ap, "HOSE"),
        mp_gi("^AXJO", "S&P/ASX 200", ap, "ASX"),
        mp_gi("^NZ50", "NZX 50", ap, "NZX"),
    };
    return kAll;
}

const QVector<MarketProfile>& all_market_profiles() {
    static const QVector<MarketProfile> kAll = mp_build_all();
    return kAll;
}

const MarketProfile& market_profile(const QString& id) {
    const auto& all = all_market_profiles();
    for (const auto& p : all)
        if (p.id.compare(id, Qt::CaseInsensitive) == 0)
            return p;
    return all.last(); // GLOBAL
}

QString market_profile_name(const MarketProfile& profile) {
    return QCoreApplication::translate(kMpTrContext, profile.name.toUtf8().constData());
}

QString profile_text(const QString& english) {
    if (english.isEmpty())
        return english;
    return QCoreApplication::translate(kMpTrContext, english.toUtf8().constData());
}

QVector<const MarketProfile*> market_profiles_by_name() {
    QVector<const MarketProfile*> out;
    for (const auto& p : all_market_profiles())
        out.append(&p);
    std::sort(out.begin(), out.end(), [](const MarketProfile* a, const MarketProfile* b) {
        const bool ga = a->id == QLatin1String("GLOBAL"), gb = b->id == QLatin1String("GLOBAL");
        return ga != gb ? gb : QString::localeAwareCompare(market_profile_name(*a), market_profile_name(*b)) < 0;
    });
    return out;
}

QString region_for_country(const QString& iso2) {
    const QString c = iso2.trimmed().toUpper();
    if (c.isEmpty())
        return QStringLiteral("GLOBAL");
    for (const auto& p : all_market_profiles())
        if (p.country == c)
            return p.id;
    static const QHash<QString, QString> kOther = [] {
        QHash<QString, QString> h;
        const auto add = [&h](const char* region, const char* countries) {
            for (const QString& x : mp_words(countries))
                h.insert(x, QString::fromLatin1(region));
        };
        add("US", "PR VI GU AS MP");
        add("UK", "GG JE IM GI");
        add("CN", "");
        add("HK", "MO");
        add("AU", "NZ");
        add("FR", "MC GP MQ RE GF YT");
        add("IT", "SM VA");
        add("ES", "AD");
        // The euro area and the neighbours whose shares trade beside it.
        add("EU", "NL BE AT IE PT FI GR LU SK SI EE LV LT HR MT CY CH LI SE DK NO IS PL CZ HU BG RO");
        return h;
    }();
    return kOther.value(c, QStringLiteral("GLOBAL"));
}

QString region_for_locale(const QLocale& locale) {
    return region_for_country(QLocale::territoryToCode(locale.territory()));
}

QString country_from_hints(const QString& os_country, const QString& locale_country, const QString& time_zone_country) {
    const auto iso = [](const QString& s) {
        const QString c = s.trimmed().toUpper();
        return c.size() == 2 && c.at(0).isLetter() && c.at(1).isLetter() ? c : QString();
    };
    const QString os = iso(os_country);
    if (!os.isEmpty())
        return os;
    const QString loc = iso(locale_country), tz = iso(time_zone_country);
    if (!tz.isEmpty() && (loc.isEmpty() || loc == QLatin1String("US")))
        return tz;
    return loc;
}

QString system_country() {
    QString os;
#ifdef Q_OS_WIN
    // Settings > Time & language > Region > Country: independent of the number format, which is
    // "English (United States)" on many computers elsewhere.
    os = QSettings(QStringLiteral("HKEY_CURRENT_USER\\Control Panel\\International\\Geo"), QSettings::NativeFormat)
             .value(QStringLiteral("Name"))
             .toString();
#endif
    return country_from_hints(os, QLocale::territoryToCode(QLocale::system().territory()),
                              QLocale::territoryToCode(QTimeZone::systemTimeZone().territory()));
}

QString currency_of_country(const QString& iso2) {
    const QString c = iso2.trimmed().toUpper();
    if (c.isEmpty())
        return {};
    for (const auto& p : all_market_profiles())
        if (p.country == c)
            return p.base_currency;
    const QLocale::Territory t = QLocale::codeToTerritory(c);
    if (t == QLocale::AnyTerritory)
        return {};
    return QLocale(QLocale::AnyLanguage, QLocale::AnyScript, t).currencySymbol(QLocale::CurrencyIsoCode);
}

QString default_symbol(const MarketProfile& profile) {
    return profile.movers.value(0);
}

QString example_symbols(const MarketProfile& profile, int n) {
    return profile.movers.mid(0, n).join(QStringLiteral(", "));
}

QString symbol_hint(int n) {
    return QCoreApplication::translate(kMpTrContext, "e.g. %1")
        .arg(example_symbols(MarketProfileStore::instance().current(), n));
}

QString home_symbol_list(const QString& us) {
    const MarketProfile& home = MarketProfileStore::instance().current();
    if (home.id == QLatin1String("US") || home.id == QLatin1String("GLOBAL"))
        return us;
    return home.movers.mid(0, us.count(QLatin1Char(',')) + 1).join(QLatin1Char(','));
}

QString with_home_symbols(QString text) {
    const MarketProfile& home = MarketProfileStore::instance().current();
    if (home.id == QLatin1String("US") || home.id == QLatin1String("GLOBAL") || home.movers.isEmpty())
        return text;
    // Through placeholders: a local ticker must not be taken for the next US one.
    static const char* const kSamples[] = {"AAPL", "MSFT", "NVDA", "GOOGL", "TSLA", "AMD", "KO", "JNJ"};
    const auto mark = [](qsizetype i) { return QChar(char16_t(0xE000 + i)); }; // private use: in no text
    const auto swap = [&text](const char* us, const QString& own) {
        text.replace(QRegularExpression(QStringLiteral("\\b%1\\b").arg(QLatin1String(us))), own);
    };
    const auto count = qsizetype(std::size(kSamples));
    for (qsizetype i = 0; i < count; ++i)
        swap(kSamples[i], mark(i));
    if (!home.benchmark_etf.isEmpty())
        swap("SPY", home.benchmark_etf);
    for (qsizetype i = 0; i < count; ++i)
        text.replace(mark(i), home.movers.value(i % home.movers.size()));
    return text;
}

QString home_benchmark_symbol() {
    return MarketProfileStore::instance().current().benchmark_etf;
}

double currency_scale(const QString& currency) {
    static const QHash<QString, double> k = {
        {"IDR", 10'000}, {"VND", 20'000}, {"KRW", 1'000}, {"JPY", 100},   {"INR", 10},    {"RUB", 100}, {"TRY", 50},
        {"TWD", 30},     {"THB", 30},     {"PHP", 50},    {"CNY", 10},    {"HKD", 10},    {"MYR", 5},   {"BRL", 5},
        {"ZAR", 10},     {"MXN", 20},     {"CLP", 1'000}, {"COP", 5'000}, {"ARS", 1'000}, {"PEN", 5},   {"PKR", 200},
        {"LKR", 200},    {"BDT", 100},    {"NGN", 1'000}, {"KES", 100},   {"EGP", 50},    {"HUF", 500}, {"CZK", 20},
        {"PLN", 5},      {"RON", 5},      {"SEK", 10},    {"NOK", 10},    {"DKK", 5},     {"ISK", 100}, {"ILS", 5},
        {"SAR", 5},      {"AED", 5},      {"QAR", 5},     {"KZT", 500},   {"UAH", 50},    {"MAD", 10},
    };
    return k.value(currency.trimmed().toUpper(), 1.0);
}

double default_paper_balance(const QString& currency) {
    return 100'000.0 * currency_scale(currency);
}

QStringList profile_symbols(const QVector<ProfileInstrument>& list) {
    QStringList out;
    out.reserve(list.size());
    for (const auto& i : list)
        out.append(i.symbol);
    return out;
}

QString profile_label_for(const MarketProfile& profile, const QString& symbol) {
    for (const auto* list : {&profile.indices, &profile.fx, &profile.commodities, &profile.crypto, &profile.sectors})
        for (const auto& i : *list)
            if (i.symbol.compare(symbol, Qt::CaseInsensitive) == 0)
                return profile_text(i.label);
    return {};
}

QString any_profile_label_for(const QString& symbol) {
    for (const auto& p : all_market_profiles()) {
        const QString l = profile_label_for(p, symbol);
        if (!l.isEmpty())
            return l;
    }
    return {};
}

// ── Store ────────────────────────────────────────────────────────────────────

MarketProfileStore& MarketProfileStore::instance() {
    static MarketProfileStore s;
    return s;
}

namespace {
QMutex g_mp_home_mutex;
HomeMarket g_mp_home;

/// The store's state for home_market(), written on every change.
void mp_publish_home(const MarketProfile& p, const QString& country) {
    HomeMarket h;
    h.region = p.id;
    h.name = p.name;
    h.country = country;
    if (!country.isEmpty() && p.country != country) { // a country the EU or GLOBAL profile covers
        const QString own = QLocale::territoryToString(QLocale::codeToTerritory(country));
        if (!own.isEmpty())
            h.name = own;
    }
    h.country_iso3 = p.country == country ? p.country_iso3 : QString();
    const QString ccy = currency_of_country(country);
    h.currency = ccy.isEmpty() ? p.base_currency : ccy;
    h.benchmark = p.benchmark;
    h.benchmark_etf = p.benchmark_etf;
    // Its own exchanges only: `venues` also names the neighbours whose hours it watches. The first
    // suffix of each, and KOSDAQ's beside the KOSPI's (London's second is for foreign companies).
    for (const QString& id : p.venues) {
        const Venue* v = venue_by_code(id);
        if (!v || v->kind != VenueKind::Equity ||
            (p.country.isEmpty() ? v->currency != p.base_currency : v->country != p.country))
            continue;
        for (const QString& s : v->suffixes.mid(0, v->id == QLatin1String("KRX") ? 2 : 1))
            h.suffixes.append(QLatin1Char('.') + s);
    }
    h.examples = p.movers.mid(0, 10);
    h.screener_regions = p.screener_regions;
    h.exchanges = p.primary_exchanges;
    h.large_cap_floor = p.large_cap_floor;
    const QMutexLocker lock(&g_mp_home_mutex);
    g_mp_home = h;
}
} // namespace

HomeMarket home_market() {
    const QMutexLocker lock(&g_mp_home_mutex);
    return g_mp_home;
}

QString home_market_note() {
    const HomeMarket h = home_market();
    if (h.region.isEmpty() || h.region == QLatin1String("US") ||
        (h.region == QLatin1String("GLOBAL") && h.country.isEmpty()))
        return {};
    QString s = QStringLiteral("The user's home market is %1 (currency %2). When they name no market (\"the market\", "
                               "\"top movers\", \"rates\"), answer for %1 first and in %2, not for the US.")
                    .arg(h.name, h.currency);
    if (h.region == QLatin1String("GLOBAL"))
        return s;
    s += QStringLiteral(" Headline index: %1.").arg(h.benchmark);
    if (!h.suffixes.isEmpty())
        s += QStringLiteral(" Its shares carry the Yahoo suffix %1 (%2).")
                 .arg(h.suffixes.join(QStringLiteral(" or ")), h.examples.mid(0, 3).join(QStringLiteral(", ")));
    if (h.screener_regions.isEmpty()) {
        s += QStringLiteral(" No screener covers it: for its movers quote its large caps with yfinance_data "
                            "[\"batch_quotes\", \"%1\"].")
                 .arg(h.examples.join(QStringLiteral("\", \"")));
    } else {
        QStringList regions;
        for (const QString& r : h.screener_regions)
            regions.append(QStringLiteral("\\\"%1\\\"").arg(r));
        s += QStringLiteral(" Its movers: screener_data [\"custom\", \"{\\\"region\\\":[%1],\\\"filters\\\":"
                            "[{\\\"field\\\":\\\"market_cap\\\",\\\"op\\\":\\\"gte\\\",\\\"value\\\":%2}]}\", "
                            "\"15\", \"change_pct\", \"desc\"] (\"asc\" for the losers).")
                 .arg(regions.join(QLatin1Char(',')))
                 .arg(h.large_cap_floor, 0, 'g', 3);
    }
    return s;
}

QVector<QPair<QString, QString>> home_market_environment() {
    const HomeMarket h = home_market();
    return {{QStringLiteral("FINCEPT_HOME_REGION"), h.region},
            {QStringLiteral("FINCEPT_HOME_COUNTRY"), h.country},
            {QStringLiteral("FINCEPT_HOME_ISO3"), h.country_iso3},
            {QStringLiteral("FINCEPT_HOME_CURRENCY"), h.currency},
            {QStringLiteral("FINCEPT_HOME_BENCHMARK"), h.benchmark},
            {QStringLiteral("FINCEPT_HOME_BENCHMARK_ETF"), h.benchmark_etf},
            {QStringLiteral("FINCEPT_HOME_SUFFIXES"), h.suffixes.join(QLatin1Char(','))},
            {QStringLiteral("FINCEPT_HOME_SYMBOLS"), h.examples.join(QLatin1Char(','))}};
}

void MarketProfileStore::ensure_loaded() {
    if (loaded_)
        return;
    loaded_ = true;
    const auto publish = qScopeGuard([this]() { mp_publish_home(market_profile(id_), country_); });
    auto& repo = SettingsRepository::instance();
    const auto r = repo.get(QString::fromLatin1(kMpSettingsKey));
    const auto c = repo.get(QString::fromLatin1(kMpCountryKey));
    const QString saved = r.is_ok() ? r.value().trimmed().toUpper() : QString();
    const QString saved_country = c.is_ok() ? c.value().trimmed().toUpper() : QString();
    const QString system = saved_country.isEmpty() ? system_country() : QString();
    bool known = false;
    for (const auto& p : all_market_profiles())
        known = known || (p.id == saved);
    if (!known) {
        country_ = saved_country.isEmpty() ? system : saved_country;
        id_ = region_for_country(country_);
        user_choice_ = false;
        return;
    }
    id_ = saved;
    user_choice_ = true;
    country_ = saved_country;
    // Until 4.5 "CN" was "China & Hong Kong" and covered Taiwan too: such a choice moves once to the
    // region the computer is set to. The stored country marks it as done.
    if (saved == QLatin1String("CN") && r.is_ok() && c.is_ok() && saved_country.isEmpty()) {
        const QString own = region_for_country(system);
        if (own == QLatin1String("HK") || own == QLatin1String("TW"))
            id_ = own;
        apply(id_, market_profile(id_).country);
    }
    const QString own_country = market_profile(id_).country;
    if (!own_country.isEmpty())
        country_ = own_country;
}

void MarketProfileStore::apply(const QString& region, const QString& country) {
    id_ = region;
    country_ = country;
    user_choice_ = true;
    auto& repo = SettingsRepository::instance();
    for (const auto& [key, value] : {std::pair{kMpSettingsKey, id_}, std::pair{kMpCountryKey, country_}}) {
        const auto w = repo.set(QString::fromLatin1(key), value, "dashboard");
        if (w.is_err())
            LOG_WARN("MarketProfile",
                     QString("could not persist %1: %2").arg(QLatin1String(key), QString::fromStdString(w.error())));
    }
    mp_publish_home(market_profile(id_), country_);
}

const MarketProfile& MarketProfileStore::current() {
    ensure_loaded();
    return market_profile(id_);
}

QString MarketProfileStore::current_id() {
    ensure_loaded();
    return id_;
}

bool MarketProfileStore::is_user_choice() {
    ensure_loaded();
    return user_choice_;
}

void MarketProfileStore::set_current(const QString& id) {
    ensure_loaded();
    const MarketProfile& next = market_profile(id);
    const QString was_id = id_, was_country = country_;
    // A region of several countries keeps the user's own when it is one of them.
    QString country = next.country;
    if (country.isEmpty() && !country_.isEmpty() && region_for_country(country_) == next.id)
        country = country_;
    apply(next.id, country);
    if (id_ != was_id || country_ != was_country)
        emit profile_changed(id_);
}

QString MarketProfileStore::home_country() {
    ensure_loaded();
    return country_;
}

QString MarketProfileStore::home_currency() {
    ensure_loaded();
    const QString own = currency_of_country(country_);
    return own.isEmpty() ? market_profile(id_).base_currency : own;
}

void MarketProfileStore::set_home_country(const QString& iso2) {
    ensure_loaded();
    const QString was_id = id_, was_country = country_;
    const QString country = iso2.trimmed().toUpper();
    apply(region_for_country(country), country);
    if (id_ != was_id || country_ != was_country)
        emit profile_changed(id_);
}

} // namespace fincept::core::market
