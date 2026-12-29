#include "trading/instruments/parsers/FivePaisaInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/CsvUtil.h"

#include <QStringList>
#include <QStringView>

namespace fincept::trading {
namespace {

QByteArray download_fivepaisa(const BrokerCredentials&) {
    // Public ScripMaster CSV (all segments) — no auth.
    return http_get_blocking("https://openapi.5paisa.com/VendorsAPI/Service1.svc/ScripMaster/segment/all", {}, 120000);
}

// Map the 5paisa (Exch,ExchType) tuple to a canonical exchange. Returns "" if
// the tuple is unmapped (caller skips the row).
QString canon_exchange(const QString& exch, const QString& exch_type) {
    const QString e = exch.trimmed().toUpper();
    const QString t = exch_type.trimmed().toUpper();
    if (e == "N" && t == "C")
        return "NSE";
    if (e == "B" && t == "C")
        return "BSE";
    if (e == "N" && t == "D")
        return "NFO";
    if (e == "B" && t == "D")
        return "BFO";
    if (e == "N" && t == "U")
        return "CDS";
    if (e == "B" && t == "U")
        return "BCD";
    if (e == "M" && t == "D")
        return "MCX";
    return {};
}

QVector<Instrument> parse_fivepaisa(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_row(payload, [&out](const csv::Row& row) {
        const QString exch = canon_exchange(row.text("Exch"), row.text("ExchType"));
        Instrument inst;
        inst.broker_id = "fivepaisa";
        inst.instrument_token = row.text("ScripCode").toLongLong();
        inst.exchange_token = inst.instrument_token;
        inst.brsymbol = row.text("Name").toUpper();
        if (exch.isEmpty() || inst.instrument_token <= 0 || inst.brsymbol.isEmpty())
            return;
        inst.lot_size = qMax(1, row.text("LotSize").toInt());
        const double tick = row.number("TickSize");
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        if (exch != "NSE" && exch != "BSE") {
            inst.instrument_type = norm::contract_type(row.text("ScripType"));
            if (inst.instrument_type != InstrumentType::FUT)
                inst.strike = row.number("StrikeRate");
            inst.name = row.text("SymbolRoot").toUpper();
            norm::complete(inst, exch, norm::expiry_date(row.text("Expiry")));
        } else if (inst.instrument_token > 999900) { // codes no share has
            inst.instrument_type = InstrumentType::INDEX;
            inst.name = inst.brsymbol;
            norm::complete(inst, exch, {}, inst.brsymbol);
        } else {
            inst.name = row.text("FullName").toUpper();
            norm::complete_cash(inst, exch, inst.brsymbol, row.text("Series"));
        }
        inst.brexchange = inst.exchange;
        out.append(inst);
    });
    LOG_DEBUG("FivePaisaSource", QString("Parsed %1 FivePaisa instruments").arg(out.size()));
    return out;
}

} // namespace

void register_fivepaisa_source() {
    SymbolResolver::instance().register_source({QStringLiteral("fivepaisa"),
                                                [](const BrokerCredentials& c) { return download_fivepaisa(c); },
                                                [](const QByteArray& p) { return parse_fivepaisa(p); }});
}

} // namespace fincept::trading
