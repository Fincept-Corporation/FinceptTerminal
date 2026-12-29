#include "trading/instruments/parsers/PaytmInstrumentParser.h"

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

QByteArray download_paytm(const BrokerCredentials&) {
    // Public static CSV — no auth.
    return http_get_blocking("https://developer.paytmmoney.com/data/v1/scrips/security_master.csv", {}, 120000);
}

QVector<Instrument> parse_paytm(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_row(payload, [&out](const csv::Row& row) {
        const QString raw_exch = row.text("exchange").toUpper(); // "NSE"/"BSE", also for derivatives
        const QString type = row.text("instrument_type").toUpper();
        Instrument inst;
        inst.broker_id = "paytm";
        inst.broker_token = row.text("security_id");
        inst.instrument_token = inst.broker_token.toLongLong();
        inst.exchange_token = inst.instrument_token;
        inst.brsymbol = row.text("symbol");
        inst.brexchange = raw_exch;
        inst.name = row.text("name").toUpper();
        inst.lot_size = qMax(1, row.text("lot_size").toInt());
        inst.freeze_quantity = row.text("freeze_quantity").toInt();
        const double tick = row.number("tick_size") / 100.0; // paise
        inst.tick_size = tick > 0.0 ? tick : 0.05;
        if (inst.instrument_token <= 0)
            return;

        if (type == "ES" || type == "ETF") {
            norm::complete_cash(inst, raw_exch, inst.brsymbol, row.text("series"));
        } else if (type == "I") {
            inst.instrument_type = InstrumentType::INDEX;
            inst.brsymbol = inst.name; // the list leaves an index's symbol empty
            norm::complete(inst, raw_exch, {}, inst.name);
        } else if (type.startsWith("FUT") || type.startsWith("OPT")) {
            // "BAJAJ-AUTO-Dec2026-6000-CE", "FOCIT-Dec2026-FUT"
            inst.instrument_type = norm::contract_type(inst.brsymbol.section('-', -1).toUpper());
            const bool future = inst.instrument_type == InstrumentType::FUT;
            if (!future)
                inst.strike = row.number("strike_price");
            inst.name = inst.brsymbol.section('-', 0, future ? -3 : -4).toUpper();
            norm::complete(inst, raw_exch == "BSE" ? "BFO" : "NFO", norm::expiry_date(row.text("expiry_date")));
        } else {
            return;
        }
        if (!inst.symbol.isEmpty())
            out.append(inst);
    });
    LOG_DEBUG("PaytmSource", QString("Parsed %1 Paytm instruments").arg(out.size()));
    return out;
}

} // namespace

void register_paytm_source() {
    SymbolResolver::instance().register_source({QStringLiteral("paytm"),
                                                [](const BrokerCredentials& c) { return download_paytm(c); },
                                                [](const QByteArray& p) { return parse_paytm(p); }});
}

} // namespace fincept::trading
