#include "trading/instruments/DhanInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/parsers/CsvUtil.h"

namespace fincept::trading {
namespace {

// Segments: E shares, G gold receipts, I indices, D equity derivatives, C currency, M commodities.
QString dhan_exchange(const QString& exchange, const QString& segment) {
    static const QHash<QString, QString> kExchanges{
        {QStringLiteral("NSE/E"), QStringLiteral("NSE")}, {QStringLiteral("NSE/G"), QStringLiteral("NSE")},
        {QStringLiteral("NSE/I"), QStringLiteral("NSE")}, {QStringLiteral("NSE/D"), QStringLiteral("NFO")},
        {QStringLiteral("NSE/C"), QStringLiteral("CDS")}, {QStringLiteral("NSE/M"), QStringLiteral("NCO")},
        {QStringLiteral("BSE/E"), QStringLiteral("BSE")}, {QStringLiteral("BSE/I"), QStringLiteral("BSE")},
        {QStringLiteral("BSE/D"), QStringLiteral("BFO")}, {QStringLiteral("BSE/C"), QStringLiteral("BCD")},
        {QStringLiteral("MCX/M"), QStringLiteral("MCX")}};
    return kExchanges.value(exchange + QLatin1Char('/') + segment);
}

} // namespace

QVector<Instrument> DhanInstrumentParser::parse(const QByteArray& csv_data) {
    QVector<Instrument> out;
    csv::for_each_row(csv_data, [&out](const csv::Row& row) {
        Instrument inst;
        inst.broker_id = QStringLiteral("dhan");
        inst.instrument_token = row.text("SEM_SMST_SECURITY_ID").toLongLong();
        inst.exchange_token = inst.instrument_token;
        inst.brsymbol = row.text("SEM_TRADING_SYMBOL");
        inst.brexchange = row.text("SEM_EXM_EXCH_ID").toUpper();
        const QString segment = row.text("SEM_SEGMENT").toUpper();
        const QString exchange = dhan_exchange(inst.brexchange, segment);
        if (inst.instrument_token <= 0 || inst.brsymbol.isEmpty() || exchange.isEmpty())
            return;
        inst.lot_size = qMax(1, static_cast<int>(row.number("SEM_LOT_UNITS")));

        const bool index = segment == QLatin1String("I");
        const double tick = row.number("SEM_TICK_SIZE") / (index ? 1.0 : 100.0); // paise
        inst.tick_size = tick > 0.0 ? tick : 0.05;
        if (index) {
            inst.instrument_type = InstrumentType::INDEX;
            inst.name = row.text("SM_SYMBOL_NAME").toUpper();
            norm::complete(inst, exchange, {}, inst.brsymbol);
        } else if (segment == QLatin1String("E") || segment == QLatin1String("G")) {
            inst.name = row.text("SM_SYMBOL_NAME").toUpper();
            norm::complete_cash(inst, exchange, inst.brsymbol, row.text("SEM_SERIES"));
        } else {
            inst.instrument_type = norm::contract_type(row.text("SEM_OPTION_TYPE"));
            const bool future = inst.instrument_type == InstrumentType::FUT;
            if (!future)
                inst.strike = row.number("SEM_STRIKE_PRICE");
            inst.name = inst.brsymbol.section(QLatin1Char('-'), 0, future ? -3 : -4).toUpper();
            norm::complete(inst, exchange, norm::expiry_date(row.text("SEM_EXPIRY_DATE")));
        }
        out.append(std::move(inst));
    });
    LOG_DEBUG("DhanParser", logf("Dhan instruments parsed", {{"count", out.size()}}));
    return out;
}

} // namespace fincept::trading
