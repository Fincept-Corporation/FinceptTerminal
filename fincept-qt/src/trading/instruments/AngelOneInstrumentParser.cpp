#include "trading/instruments/AngelOneInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentNormalize.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::trading {
namespace {

constexpr const char* kAngelParserTag = "AngelOneParser";

// The type is told by the list's own column: RELIANCE and BAJFINANCE end in "CE" too. UNKNOWN is
// a row that is only a reference rate ("UNDCUR", "COMDTY", …).
InstrumentType angel_type(const QString& raw, const QString& brsymbol) {
    if (raw.isEmpty())
        return InstrumentType::EQ;
    if (raw == QLatin1String("AMXIDX"))
        return InstrumentType::INDEX;
    if (raw.startsWith(QLatin1String("FUT")) || raw.startsWith(QLatin1String("OPT")))
        return norm::contract_type(raw.startsWith(QLatin1Char('O')) ? brsymbol.right(2) : QString());
    return InstrumentType::UNKNOWN;
}

} // namespace

QVector<Instrument> AngelOneInstrumentParser::parse(const QByteArray& json) {
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isArray()) {
        LOG_ERROR(kAngelParserTag, logf("Angel One instrument list unreadable", {{"error", error.errorString()}}));
        return {};
    }

    const QJsonArray rows = doc.array();
    QVector<Instrument> out;
    out.reserve(rows.size());
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        const auto text = [&o](const char* key) { return o.value(QLatin1String(key)).toString().trimmed(); };

        Instrument inst;
        inst.instrument_token = text("token").toLongLong();
        inst.brsymbol = text("symbol").toUpper();
        inst.brexchange = text("exch_seg").toUpper();
        inst.instrument_type = angel_type(text("instrumenttype").toUpper(), inst.brsymbol);
        if (inst.instrument_type == InstrumentType::UNKNOWN || inst.instrument_token <= 0 || inst.brsymbol.isEmpty())
            continue;

        inst.broker_id = QStringLiteral("angelone");
        inst.exchange_token = inst.instrument_token;
        inst.name = text("name").toUpper();
        inst.lot_size = qMax(1, text("lotsize").toInt());
        inst.freeze_quantity = text("freeze_qty").toInt();

        // Prices are whole numbers of the segment's smallest unit: paise, or a ten-millionth
        // of a rupee for currencies.
        const double unit = inst.brexchange == QLatin1String("CDS") ? 1e7 : 100.0;
        const double tick = text("tick_size").toDouble() / unit;
        inst.tick_size = tick > 0.0 ? tick : 0.05;
        if (inst.instrument_type == InstrumentType::EQ) {
            norm::complete_cash(inst, inst.brexchange, inst.brsymbol);
        } else {
            const QDate expiry = norm::expiry_date(text("expiry"));
            if (inst.instrument_type == InstrumentType::CE || inst.instrument_type == InstrumentType::PE)
                inst.strike = text("strike").toDouble() / unit;
            if (inst.name.isEmpty()) // now and then on a share's BSE contracts
                inst.name = norm::parse_contract_name(inst.brsymbol, expiry).underlying;
            norm::complete(inst, inst.brexchange, expiry, inst.brsymbol);
        }
        out.append(std::move(inst));
    }
    LOG_DEBUG(kAngelParserTag, logf("Angel One instruments parsed", {{"count", out.size()}}));
    return out;
}

} // namespace fincept::trading
