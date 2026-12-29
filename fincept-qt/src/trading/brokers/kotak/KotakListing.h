#pragma once
// KotakListing — what Kotak Neo calls an instrument when it is asked for prices, over HTTP and in its
// live feed. Header-only; covered by tests/tst_broker_kotak.cpp.

#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>

namespace fincept::trading {

/// "nse_cm", "nse_fo", "mcx_fo", …: its list has the exchanges of shares under their own names.
inline QString kotak_segment(const Instrument& listing) {
    if (listing.brexchange == QLatin1String("NSE"))
        return QStringLiteral("nse_cm");
    if (listing.brexchange == QLatin1String("BSE"))
        return QStringLiteral("bse_cm");
    return listing.brexchange.toLower();
}

/// Kotak's name of an index ("Nifty 50"), or empty when it has published none. Its list of
/// instruments has a ticker only ("NIFTY-IN"), which its prices do not know. The names are from
/// https://github.com/Kotak-Neo/Kotak-Neo/blob/main/docs/market-data-apis/quotes.md
inline QString kotak_index_name(const Instrument& index) {
    static const QHash<QString, QString> kNames = [] {
        QHash<QString, QString> names;
        const auto add = [&names](const char* exchange, const char* given) {
            const QStringList list = QString::fromLatin1(given).split(QLatin1Char(','));
            for (const QString& name : list)
                names.insert(QLatin1String(exchange) + norm::normalise_index_symbol(name), name);
        };
        add("NSE_INDEX:",
            "NIFTY AlphaLowVol,Nifty Commodities,Nifty Consumption,Nifty Div Opps 50,Nifty Energy,Nifty Infra,"
            "Nifty Media,Nifty Metal,Nifty MNC,Nifty Serv Sector,NIFTY SMLCAP 100,Nifty100 Liq 15,"
            "NIFTY LARGEMID250,NIFTY MIDSML 400,Nifty FinSrv25 50,NIFTY100 EQL Wgt,NIFTY100 LowVol30,"
            "NIFTY500 MULTICAP,NIFTY Alpha 50,NIFTY CONSR DURBL,NIFTY HEALTHCARE,Nifty GrowSect 15,"
            "Nifty200Momentm30,Nifty Mid Liq 15,Nifty Pvt Bank,NIFTY OIL AND GAS,Nifty 100,Nifty 200,Nifty Auto,"
            "Nifty FMCG,NIFTY MIDCAP 100,Nifty Next 50,Nifty Pharma,Nifty PSU Bank,NIFTY100 Qualty30,"
            "NIFTY MIDCAP 150,NIFTY200 QUALTY30,NIFTY SMLCAP 250,NIFTY SMLCAP 50,Nifty Realty,Nifty 500,Nifty 50,"
            "Nifty IT,Nifty Bank,Nifty Midcap 50,INDIA VIX,Nifty PSE,Nifty Fin Service,Nifty CPSE,"
            "NIFTY MID SELECT,NIFTY MICROCAP250");
        add("BSE_INDEX:",
            "SNSX50,SENSEX,BANKEX,BSE100,BSE200,BSE500,BSE CG,BSE CD,BSEPSU,TECK,AUTO,OILGAS,DOL30,DOL100,DOL200,"
            "REALTY,POWER,BSEIPO,SMEIPO,INFRA,CPSE,MIDCAP,SMLCAP,BSEFMC,BSE HC,BSE IT,MFG,ALLCAP,COMDTY,CONDIS,"
            "ENERGY,FINSER,INDSTR,LRGCAP,MIDSEL,SMLSEL,TELCOM,UTILS,SNXT50,BHRT22,ESG100,MID150,SML250,LMI250,"
            "MSL400,BSEDSI,BSEEVI,BSELVI,BSEMOI,BSEQUI,DFRGRI,LCTMCI,BSEPBI,BSESER,SNXN30,SNSX60,SS6535,POWENE,"
            "200EQW,INTECO,CAPINS,FOCIT,PRECON,FOCMID,BBGEFS,SENEQW,SELIPO,PSUBNK,INSLDR,BS1000,NXT500,BSM250,"
            "NXT250,1000EQ,IND150,BSE5S,BN5TIP,BSLMIP,BSHOIP,BS5TIP,BDISB,BSEBIP,BSREIT,BSMSIP");
        return names;
    }();
    return kNames.value(index.exchange + QLatin1Char(':') + index.symbol);
}

/// "nse_cm|2885"; an index goes by its name, "nse_cm|Nifty 50", or if it has none by its number.
inline QString kotak_key(const Instrument& listing) {
    const QString name = listing.instrument_type == InstrumentType::INDEX ? kotak_index_name(listing) : QString();
    return kotak_segment(listing) + QLatin1Char('|') +
           (name.isEmpty() ? QString::number(listing.instrument_token) : name);
}

} // namespace fincept::trading
