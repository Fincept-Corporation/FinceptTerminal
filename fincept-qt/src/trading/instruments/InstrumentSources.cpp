#include "trading/instruments/InstrumentSources.h"

#include "trading/instruments/AngelOneInstrumentParser.h"
#include "trading/instruments/DhanInstrumentParser.h"
#include "trading/instruments/FyersInstrumentParser.h"
#include "trading/instruments/GrowwInstrumentParser.h"
#include "trading/instruments/IciciInstrumentParser.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/ZerodhaInstrumentParser.h"
#include "trading/instruments/parsers/AliceBlueInstrumentParser.h"
#include "trading/instruments/parsers/FivePaisaInstrumentParser.h"
#include "trading/instruments/parsers/FlattradeInstrumentSource.h"
#include "trading/instruments/parsers/KotakInstrumentParser.h"
#include "trading/instruments/parsers/MotilalInstrumentParser.h"
#include "trading/instruments/parsers/PaytmInstrumentParser.h"
#include "trading/instruments/parsers/SamcoInstrumentParser.h"
#include "trading/instruments/parsers/ShoonyaInstrumentSource.h"
#include "trading/instruments/parsers/TradejiniInstrumentParser.h"
#include "trading/instruments/parsers/UpstoxInstrumentParser.h"
#include "trading/instruments/parsers/XtsInstrumentParser.h"

namespace fincept::trading {
namespace {

// Derivatives in the CSV form, a sixth of the size of the JSON one.
QByteArray download_fyers_lists(const BrokerCredentials&) {
    const QString base = QStringLiteral("https://public.fyers.in/sym_details/");
    const QString mark(1, QLatin1Char(FyersInstrumentParser::kDocumentSeparator));
    return http_get_files_blocking({{mark, base + QStringLiteral("NSE_CM_sym_master.json")},
                                    {mark, base + QStringLiteral("BSE_CM_sym_master.json")},
                                    {mark, base + QStringLiteral("NSE_FO.csv")},
                                    {mark, base + QStringLiteral("BSE_FO.csv")},
                                    {mark, base + QStringLiteral("MCX_COM.csv")},
                                    {mark, base + QStringLiteral("NSE_CD.csv"), false},
                                    {mark, base + QStringLiteral("NSE_COM.csv"), false},
                                    {mark, base + QStringLiteral("BSE_CD.csv"), false},
                                    {mark, base + QStringLiteral("index_hsm_mapping.json"), false}});
}

// A broker whose whole list is one public file.
void register_public_list(const char* broker_id, const char* url, QVector<Instrument> (*parse)(const QByteArray&)) {
    SymbolResolver::instance().register_source(
        {QString::fromLatin1(broker_id),
         [url](const BrokerCredentials&) { return http_get_blocking(QString::fromLatin1(url)); }, parse});
}

} // namespace

void register_instrument_sources() {
    static bool done = false;
    if (done)
        return;
    done = true;

    register_public_list("zerodha", "https://api.kite.trade/instruments", &ZerodhaInstrumentParser::parse);
    register_public_list("angelone",
                         "https://margincalculator.angelbroking.com/OpenAPI_File/files/OpenAPIScripMaster.json",
                         &AngelOneInstrumentParser::parse);
    register_public_list("groww", "https://growwapi-assets.groww.in/instruments/instrument.csv",
                         &GrowwInstrumentParser::parse);
    register_public_list("dhan", "https://images.dhan.co/api-data/api-scrip-master.csv", &DhanInstrumentParser::parse);
    register_public_list("icicidirect", "https://directlink.icicidirect.com/MotherAppMaster/SecurityMaster.zip",
                         &IciciInstrumentParser::parse);
    SymbolResolver::instance().register_source(
        {QStringLiteral("fyers"), &download_fyers_lists, &FyersInstrumentParser::parse});

    register_upstox_source();
    register_fivepaisa_source();
    register_kotak_source();
    register_motilal_source();
    register_paytm_source();
    register_aliceblue_source();
    register_shoonya_source();
    register_flattrade_source();
    register_samco_source();
    register_tradejini_source();
    register_iifl_source();
}

} // namespace fincept::trading
