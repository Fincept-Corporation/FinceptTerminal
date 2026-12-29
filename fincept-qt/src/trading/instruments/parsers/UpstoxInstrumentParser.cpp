#include "trading/instruments/parsers/UpstoxInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDecompress.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

namespace fincept::trading {
namespace {

QByteArray download_upstox(const BrokerCredentials&) {
    const QByteArray gz =
        http_get_blocking("https://assets.upstox.com/market-quote/instruments/exchange/complete.json.gz");
    if (gz.isEmpty())
        return {};
    return decompress::gunzip(gz);
}

// Upstox segment → canonical exchange. Empty for one this build does not know.
QString seg_to_exchange(const QString& seg) {
    static const QHash<QString, QString> m = {
        {"NSE_EQ", "NSE"},          {"NSE_FO", "NFO"}, {"NCD_FO", "CDS"},          {"NSE_COM", "NCO"},
        {"NSE_INDEX", "NSE_INDEX"}, {"BSE_EQ", "BSE"}, {"BSE_INDEX", "BSE_INDEX"}, {"BSE_FO", "BFO"},
        {"BCD_FO", "BCD"},          {"MCX_FO", "MCX"},
    };
    return m.value(seg.trimmed().toUpper(), QString());
}

QVector<Instrument> parse_upstox(const QByteArray& json) {
    QVector<Instrument> out;
    if (json.isEmpty())
        return out;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        LOG_ERROR("UpstoxSource", "Upstox master JSON parse failed: " + err.errorString());
        return out;
    }

    const QJsonArray arr = doc.array();
    out.reserve(arr.size());
    for (const QJsonValue& v : arr) {
        const QJsonObject o = v.toObject();
        const auto text = [&o](const char* key) { return o.value(QLatin1String(key)).toString().trimmed(); };

        Instrument inst;
        inst.broker_id = "upstox";
        inst.brexchange = text("segment").toUpper();
        inst.broker_token = text("instrument_key");
        const QString exch = seg_to_exchange(inst.brexchange);
        const QString type = text("instrument_type").toUpper();
        if (exch.isEmpty() || inst.broker_token.isEmpty() || type == "COM") // COM: spot rates
            continue;
        inst.instrument_token = norm::stable_token(inst.broker_token);
        inst.exchange_token = text("exchange_token").toLongLong();
        inst.brsymbol = text("trading_symbol");
        inst.name = text("name").toUpper();
        inst.lot_size = qMax(1, o.value("lot_size").toInt());
        inst.freeze_quantity = static_cast<int>(o.value("freeze_quantity").toDouble());
        const double tick = o.value("tick_size").toDouble() / 100.0; // paise
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        if (type == "INDEX") {
            inst.instrument_type = InstrumentType::INDEX;
            norm::complete(inst, exch, {}, inst.name);
        } else if (inst.brexchange.endsWith("_EQ")) {
            norm::complete_cash(inst, exch, inst.brsymbol, type); // the type is the series or BSE group
        } else {
            inst.instrument_type = norm::contract_type(type);
            if (inst.instrument_type != InstrumentType::FUT)
                inst.strike = o.value("strike_price").toDouble();
            // `name` is the company ("360 ONE WAM LIMITED"), or "GOLD" for a GOLDM contract.
            inst.name = text("underlying_symbol").toUpper();
            // The end of the expiry day in India, still the same day in UTC.
            const auto expiry_ms = static_cast<qint64>(o.value("expiry").toDouble());
            norm::complete(inst, exch, QDateTime::fromMSecsSinceEpoch(expiry_ms, QTimeZone::UTC).date());
        }
        if (!inst.symbol.isEmpty())
            out.append(inst);
    }

    LOG_DEBUG("UpstoxSource", QString("Parsed %1 Upstox instruments").arg(out.size()));
    return out;
}

} // namespace

void register_upstox_source() {
    SymbolResolver::instance().register_source({QStringLiteral("upstox"),
                                                [](const BrokerCredentials& c) { return download_upstox(c); },
                                                [](const QByteArray& p) { return parse_upstox(p); }});
}

} // namespace fincept::trading
