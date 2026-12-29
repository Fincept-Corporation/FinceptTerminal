#include "trading/instruments/parsers/SamcoInstrumentParser.h"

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

QByteArray download_samco(const BrokerCredentials&) {
    // Public static CSV — no auth.
    return http_get_blocking("https://developers.stocknote.com/doc/ScripMaster.csv");
}

QVector<Instrument> parse_samco(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_row(payload, [&out](const csv::Row& row) {
        Instrument inst;
        inst.broker_id = "samco";
        inst.broker_token = row.text("symbolCode"); // "758960_NSE"
        inst.instrument_token = norm::stable_token(inst.broker_token);
        inst.exchange_token = inst.instrument_token;
        inst.brsymbol = row.text("tradingSymbol");
        inst.name = row.text("name").toUpper();
        inst.brexchange = row.text("exchange").toUpper();
        if (inst.broker_token.isEmpty() || inst.brsymbol.isEmpty())
            return;
        inst.lot_size = qMax(1, row.text("lotSize").toInt());
        const double tick = row.number("tickSize");
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        if (inst.brexchange == "NSE" || inst.brexchange == "BSE") {
            norm::complete_cash(inst, inst.brexchange, inst.brsymbol);
        } else {
            const QString kind = row.text("instrument"); // OPTSTK, FUTIDX, …; for BSE SO, IO, SF, IF
            const bool option = kind.startsWith('O') || kind.endsWith('O');
            inst.instrument_type = norm::contract_type(option ? inst.brsymbol.right(2).toUpper() : QString());
            if (option)
                inst.strike = row.number("strikePrice");
            norm::complete(inst, inst.brexchange == "MFO" ? "MCX" : inst.brexchange,
                           norm::expiry_date(row.text("expiryDate")));
        }
        out.append(inst);
    });
    if (out.isEmpty())
        return out;

    // Indices are not in the CSV — inject the tradeable ones. brsymbol is the
    // exact name Samco's indexQuote API expects; symbol is canonical.
    struct Idx {
        const char* sym;
        const char* name;
        const char* exch;
    };
    static const Idx kIdx[] = {
        {"NIFTY", "NIFTY 50", "NSE"},
        {"BANKNIFTY", "NIFTY BANK", "NSE"},
        {"FINNIFTY", "NIFTY FIN SERVICE", "NSE"},
        {"MIDCPNIFTY", "NIFTY MID SELECT", "NSE"},
        {"SENSEX", "SENSEX", "BSE"},
        {"BANKEX", "BANKEX", "BSE"},
    };
    for (const auto& ix : kIdx) {
        Instrument inst;
        inst.broker_id = "samco";
        inst.broker_token = QString("%1_INDEX").arg(ix.sym);
        inst.instrument_token = norm::stable_token(inst.broker_token);
        inst.exchange_token = inst.instrument_token;
        inst.symbol = ix.sym;
        inst.brsymbol = ix.name;
        inst.name = ix.sym;
        inst.brexchange = ix.exch;
        inst.exchange = QString("%1_INDEX").arg(ix.exch);
        inst.instrument_type = InstrumentType::INDEX;
        inst.lot_size = 1;
        inst.tick_size = 0.05;
        out.append(inst);
    }

    LOG_DEBUG("SamcoSource", QString("Parsed %1 Samco instruments").arg(out.size()));
    return out;
}

} // namespace

void register_samco_source() {
    SymbolResolver::instance().register_source({QStringLiteral("samco"),
                                                [](const BrokerCredentials& c) { return download_samco(c); },
                                                [](const QByteArray& p) { return parse_samco(p); }});
}

} // namespace fincept::trading
