#include "trading/instruments/IciciInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentDecompress.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/parsers/CsvUtil.h"

namespace fincept::trading {
namespace {

constexpr const char* kIciciParserTag = "IciciParser";

// A share, a bond or an index. Without a token when it is delisted, or no listing at all: BSE's
// offers for sale carry the ticker of the share.
Instrument icici_cash(const csv::Row& row, const QString& exchange) {
    const bool nse = exchange == QLatin1String("NSE");
    const QString token = row.text("Token");
    const QString series = row.text("Series");

    Instrument inst;
    inst.name = row.text("CompanyName").toUpper();
    // BSE's column of this name holds prices.
    inst.tick_size = nse ? row.number("ticksize") : 0.01;
    if (!nse && inst.name.endsWith(QLatin1String(" OFS")))
        return inst;
    const bool index = nse ? series == QLatin1String("0")
                           : row.text("ScripID").isEmpty() && row.text("ScripCode").startsWith(QLatin1String("9999"));
    if (index) {
        inst.instrument_type = InstrumentType::INDEX;
        inst.broker_token = token;
        inst.instrument_token = norm::stable_token(token);
        norm::complete(inst, exchange, {}, nse ? token : inst.name);
    } else {
        inst.instrument_token = token.toLongLong();
        norm::complete_cash(inst, exchange, row.text("ExchangeCode"), nse ? series : QString());
    }
    return inst;
}

Instrument icici_contract(const csv::Row& row, const QString& exchange) {
    Instrument inst;
    inst.instrument_token = row.text("Token").toLongLong();
    inst.instrument_type = norm::contract_type(row.text("OptionType"));
    if (inst.instrument_type != InstrumentType::FUT)
        inst.strike = row.number("StrikePrice");
    // The underlying: a share's ticker, or the long name of an index ("NIFTY BANK").
    const QString underlying = row.text("ExchangeCode").toUpper();
    if (row.text("InstrumentName").endsWith(QLatin1String("STK")))
        inst.name = underlying;
    else if (underlying == QLatin1String("NIFTY MIDCAP")) // the Midcap Select; 100 has no contracts
        inst.name = QStringLiteral("MIDCPNIFTY");
    else
        inst.name = norm::normalise_index_symbol(underlying);
    inst.tick_size = row.number("TickSize") / 100.0; // paise
    norm::complete(inst, exchange, norm::expiry_date(row.text("ExpiryDate")));
    return inst;
}

} // namespace

QVector<Instrument> IciciInstrumentParser::parse(const QByteArray& zip) {
    struct Segment {
        const char* file;
        const char* exchange;
        Instrument (*read)(const csv::Row&, const QString&);
    };
    static constexpr Segment kSegments[] = {{"NSEScripMaster.txt", "NSE", &icici_cash},
                                            {"BSEScripMaster.txt", "BSE", &icici_cash},
                                            {"FONSEScripMaster.txt", "NFO", &icici_contract},
                                            {"FOBSEScripMaster.txt", "BFO", &icici_contract},
                                            {"MCXScripMaster.txt", "MCX", &icici_contract}};
    QVector<Instrument> out;
    for (const Segment& segment : kSegments) {
        const QByteArray rows = decompress::unzip_entry(zip, QString::fromLatin1(segment.file));
        if (rows.isEmpty())
            return {}; // logged; half a list would replace a whole one
        const QString exchange = QString::fromLatin1(segment.exchange);
        csv::for_each_row(rows, [&](const csv::Row& row) {
            Instrument inst = segment.read(row, exchange);
            inst.brsymbol = row.text("ShortName");
            if (inst.instrument_token <= 0 || inst.brsymbol.isEmpty() || inst.symbol.isEmpty())
                return;
            inst.broker_id = QStringLiteral("icicidirect");
            inst.exchange_token = inst.instrument_token;
            inst.brexchange = exchange;
            inst.lot_size = qMax(1, row.text("LotSize").toInt());
            if (inst.tick_size <= 0.0)
                inst.tick_size = 0.05;
            out.append(std::move(inst));
        });
    }
    LOG_DEBUG(kIciciParserTag, logf("ICICI instruments parsed", {{"count", out.size()}}));
    return out;
}

} // namespace fincept::trading
