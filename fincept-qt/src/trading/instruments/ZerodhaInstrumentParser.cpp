#include "trading/instruments/ZerodhaInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/parsers/CsvUtil.h"

namespace fincept::trading {

QVector<Instrument> ZerodhaInstrumentParser::parse(const QByteArray& csv_data) {
    QVector<Instrument> out;
    csv::for_each_row(csv_data, [&out](const csv::Row& row) {
        Instrument inst;
        inst.broker_id = QStringLiteral("zerodha");
        inst.instrument_token = row.text("instrument_token").toLongLong();
        inst.brsymbol = row.text("tradingsymbol");
        if (inst.instrument_token <= 0 || inst.brsymbol.isEmpty())
            return;
        inst.exchange_token = row.text("exchange_token").toLongLong();
        inst.name = row.text("name").toUpper();
        inst.brexchange = row.text("exchange").toUpper();
        inst.lot_size = qMax(1, row.text("lot_size").toInt());
        const double tick = row.number("tick_size");
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        const QString type = row.text("instrument_type");
        if (row.text("segment") == QLatin1String("INDICES")) {
            inst.instrument_type = InstrumentType::INDEX;
            norm::complete(inst, inst.brexchange, {}, inst.brsymbol);
        } else if (type != QLatin1String("EQ")) {
            inst.instrument_type = parse_instrument_type(type);
            if (inst.instrument_type != InstrumentType::FUT)
                inst.strike = row.number("strike");
            norm::complete(inst, inst.brexchange, norm::expiry_date(row.text("expiry")));
        } else if (inst.brexchange == QLatin1String("NSE") || inst.brexchange == QLatin1String("BSE")) {
            norm::complete_cash(inst, inst.brexchange, inst.brsymbol);
        } else {
            return; // the spot rate of a commodity
        }
        out.append(std::move(inst));
    });
    LOG_DEBUG("ZerodhaParser", logf("Zerodha instruments parsed", {{"count", out.size()}}));
    return out;
}

} // namespace fincept::trading
