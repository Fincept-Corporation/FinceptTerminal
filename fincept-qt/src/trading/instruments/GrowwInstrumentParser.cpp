#include "trading/instruments/GrowwInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/parsers/CsvUtil.h"

namespace fincept::trading {
namespace {

QString groww_exchange(const QString& exchange, const QString& segment) {
    static const QHash<QString, QString> kExchanges{{QStringLiteral("NSE/CASH"), QStringLiteral("NSE")},
                                                    {QStringLiteral("BSE/CASH"), QStringLiteral("BSE")},
                                                    {QStringLiteral("NSE/FNO"), QStringLiteral("NFO")},
                                                    {QStringLiteral("BSE/FNO"), QStringLiteral("BFO")},
                                                    {QStringLiteral("NSE/COMMODITY"), QStringLiteral("NCO")},
                                                    {QStringLiteral("MCX/COMMODITY"), QStringLiteral("MCX")}};
    return kExchanges.value(exchange + QLatin1Char('/') + segment);
}

} // namespace

QVector<Instrument> GrowwInstrumentParser::parse(const QByteArray& csv_data) {
    QVector<Instrument> out;
    csv::for_each_row(csv_data, [&out](const csv::Row& row) {
        Instrument inst;
        inst.broker_id = QStringLiteral("groww");
        inst.brsymbol = row.text("trading_symbol");
        inst.brexchange = row.text("exchange").toUpper();
        const QString segment = row.text("segment").toUpper();
        const QString exchange = groww_exchange(inst.brexchange, segment);
        if (inst.brsymbol.isEmpty() || exchange.isEmpty() || row.text("is_reserved") == QLatin1String("1"))
            return;
        const QString token = row.text("exchange_token"); // a name for an NSE index ("NIFTY")
        inst.exchange_token = token.toLongLong();
        inst.instrument_token = inst.exchange_token > 0 ? inst.exchange_token : norm::stable_token(token);
        inst.name = row.text("name").toUpper();
        inst.lot_size = qMax(1, row.text("lot_size").toInt());
        inst.freeze_quantity = row.text("freeze_quantity").toInt();
        const double tick = row.number("tick_size") / (segment == QLatin1String("COMMODITY") ? 100.0 : 1.0); // paise
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        const QString type = row.text("instrument_type").toUpper();
        if (type == QLatin1String("IDX")) {
            inst.instrument_type = InstrumentType::INDEX;
            norm::complete(inst, exchange, {}, inst.brsymbol);
        } else if (segment == QLatin1String("CASH")) {
            norm::complete_cash(inst, exchange, inst.brsymbol, row.text("series"));
        } else {
            inst.instrument_type = norm::contract_type(type);
            if (inst.instrument_type != InstrumentType::FUT)
                inst.strike = row.number("strike_price");
            inst.name = row.text("underlying_symbol").toUpper();
            norm::complete(inst, exchange, norm::expiry_date(row.text("expiry_date")));
        }
        out.append(std::move(inst));
    });
    LOG_DEBUG("GrowwParser", logf("Groww instruments parsed", {{"count", out.size()}}));
    return out;
}

} // namespace fincept::trading
