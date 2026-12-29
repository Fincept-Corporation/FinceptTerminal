#include "trading/instruments/parsers/NorenSymbolParser.h"

#include "trading/instruments/InstrumentNormalize.h"

namespace fincept::trading {

std::optional<Instrument> noren_build(const QString& broker_id, const NorenRow& r) {
    Instrument inst;
    inst.broker_id = broker_id;
    inst.brexchange = r.brexchange.trimmed().toUpper();
    inst.brsymbol = r.brsymbol.trimmed();
    inst.name = r.name.trimmed().toUpper();
    inst.instrument_token = r.token.toLongLong();
    inst.exchange_token = inst.instrument_token;
    inst.lot_size = r.lot_size > 0 ? r.lot_size : 1;
    inst.tick_size = r.tick_size > 0 ? r.tick_size : 0.05;
    if (inst.instrument_token <= 0 || inst.brsymbol.isEmpty() || inst.brexchange == QLatin1String("NULL"))
        return std::nullopt;

    const QString kind = r.raw_instrument.trimmed().toUpper();
    if (kind == QLatin1String("INDEX") || kind == QLatin1String("UNDIND")) {
        inst.instrument_type = InstrumentType::INDEX;
        norm::complete(inst, inst.brexchange, {}, inst.name);
    } else if (inst.brexchange == QLatin1String("NSE") || inst.brexchange == QLatin1String("BSE")) {
        norm::complete_cash(inst, inst.brexchange, inst.brsymbol, kind);
    } else {
        const QDate expiry = norm::expiry_date(r.expiry_raw);
        if (!expiry.isValid())
            return std::nullopt; // the spot rate of a currency
        inst.instrument_type = norm::contract_type(r.option_type.trimmed().toUpper());
        const bool future = inst.instrument_type == InstrumentType::FUT;
        inst.strike = future ? 0.0 : r.strike;
        if (inst.brexchange == QLatin1String("BFO")) {
            // Shoonya has an internal code for the underlying ("BSXOPT"), Flattrade a rounded strike.
            const norm::ContractName contract = norm::parse_contract_name(inst.brsymbol, expiry);
            inst.name = contract.underlying;
            inst.strike = future ? 0.0 : contract.strike;
        }
        norm::complete(inst, inst.brexchange, expiry);
    }
    return inst;
}

} // namespace fincept::trading
