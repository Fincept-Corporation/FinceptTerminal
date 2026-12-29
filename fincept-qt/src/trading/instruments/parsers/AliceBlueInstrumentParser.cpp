#include "trading/instruments/parsers/AliceBlueInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/CsvUtil.h"

#include <QHash>
#include <QStringList>
#include <QStringView>

namespace fincept::trading {
namespace {

const QString kMarker = QStringLiteral("#EX:");

QByteArray download_aliceblue(const BrokerCredentials&) {
    const auto file = [](const char* key, bool required) {
        const QString name = QString::fromLatin1(key);
        return ListFile{
            kMarker + name,
            QStringLiteral("https://v2api.aliceblueonline.com/restpy/static/contract_master/V2/%1.csv").arg(name),
            required};
    };
    return http_get_files_blocking({file("NSE", true), file("BSE", true), file("NFO", true), file("BFO", true),
                                    file("MCX", true), file("CDS", false), file("BCD", false), file("INDICES", false)});
}

QVector<Instrument> parse_aliceblue(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_section_row(payload, kMarker, [&out](const QString& section, const csv::Row& row) {
        Instrument inst;
        inst.broker_id = "aliceblue";
        inst.instrument_token = row.text("Token").toLongLong();
        inst.brexchange = row.text("Exch").toUpper();
        if (inst.brexchange.isEmpty())
            return;

        if (section == "INDICES") { // three columns: exch, symbol, token
            inst.brsymbol = row.text("symbol");
            if (inst.instrument_token == 0)
                inst.instrument_token = norm::stable_token(inst.brexchange + inst.brsymbol);
            inst.instrument_type = InstrumentType::INDEX;
            norm::complete(inst, inst.brexchange, {}, inst.brsymbol);
            inst.name = inst.symbol;
        } else {
            inst.brsymbol = row.text("Trading Symbol");
            if (inst.brsymbol.isEmpty())
                inst.brsymbol = row.text("Symbol");
            inst.lot_size = qMax(1, row.text("Lot Size").toInt());
            const double tick = row.number("Tick Size");
            inst.tick_size = tick > 0.0 ? tick : 0.05;
            if (inst.brexchange == "NSE" || inst.brexchange == "BSE") {
                inst.name = row.text("Instrument Name").toUpper();
                const bool bse_debt = inst.brexchange == "BSE" && row.text("Instrument Type") == "D";
                norm::complete_cash(inst, inst.brexchange, inst.brsymbol, bse_debt ? "F" : QString());
            } else {
                const QDate expiry = norm::expiry_date(row.text("Expiry Date"));
                inst.name = row.text("Symbol").toUpper();
                inst.instrument_type = norm::contract_type(row.text("Option Type").toUpper());
                if (inst.instrument_type != InstrumentType::FUT) {
                    inst.strike = row.number("Strike Price");
                    if (inst.brexchange == "BFO") // rounded in the list: 112 for the 112.5 strike
                        inst.strike = norm::parse_contract_name(inst.brsymbol, expiry).strike;
                }
                norm::complete(inst, inst.brexchange, expiry);
            }
        }
        inst.exchange_token = inst.instrument_token;
        if (inst.instrument_token > 0 && !inst.symbol.isEmpty())
            out.append(inst);
    });
    LOG_DEBUG("AliceBlueSource", QString("Parsed %1 AliceBlue instruments").arg(out.size()));
    return out;
}

} // namespace

void register_aliceblue_source() {
    SymbolResolver::instance().register_source({QStringLiteral("aliceblue"),
                                                [](const BrokerCredentials& c) { return download_aliceblue(c); },
                                                [](const QByteArray& p) { return parse_aliceblue(p); }});
}

} // namespace fincept::trading
