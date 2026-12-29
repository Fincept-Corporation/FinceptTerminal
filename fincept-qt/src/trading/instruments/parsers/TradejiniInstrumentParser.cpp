#include "trading/instruments/parsers/TradejiniInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/CsvUtil.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QStringView>

namespace fincept::trading {
namespace {

const QString kBase = QStringLiteral("https://api.tradejini.com/v2/api/mkt-data/scrips/symbol-store");
const QString kMarker = QStringLiteral("#GRP:");

// Stable fallback group list (used if the store index fetch fails). "Spot" is
// intentionally excluded.
const QStringList kFallbackGroups = {"Securities",       "ETF",
                                     "FutureContracts",  "NSEOptions",
                                     "BSEOptions",       "CurrencyFuture",
                                     "CurrencyOptions",  "CommodityFuture",
                                     "CommodityOptions", "Index"};

QByteArray download_tradejini(const BrokerCredentials&) {
    // Step 1: fetch the group list (public; no auth needed for the scrip store).
    QStringList groups;
    const QByteArray index = http_get_blocking(kBase + "?version=0");
    if (!index.isEmpty()) {
        const QJsonObject root = QJsonDocument::fromJson(index).object();
        const QJsonArray store = root.value("d").toObject().value("symbolStore").toArray();
        for (const QJsonValue& g : store) {
            const QString name = g.toObject().value("name").toString();
            if (!name.isEmpty() && name.compare("Spot", Qt::CaseInsensitive) != 0)
                groups << name;
        }
    }
    if (groups.isEmpty())
        groups = kFallbackGroups;

    // Step 2: each group's CSV.
    static const QStringList kMainGroups{"Securities", "FutureContracts", "NSEOptions", "BSEOptions"};
    QVector<ListFile> files;
    for (const QString& g : std::as_const(groups))
        files.append({kMarker + g, QStringLiteral("%1/%2?version=0").arg(kBase, g), kMainGroups.contains(g)});
    return http_get_files_blocking(files);
}

QVector<Instrument> parse_tradejini(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_section_row(payload, kMarker, [&out](const QString& group, const csv::Row& row) {
        // "EQT_RELIANCE_EQ_NSE", "IDX_-1_NSE", "FUTSTK_360ONE_NFO_2026-12-29",
        // "OPTIDX_NIFTY_NFO_2026-12-29_1500_CE"
        const QString id = row.text("id");
        const QStringList p = id.split('_');
        if (p.size() < 3)
            return;
        Instrument inst;
        inst.broker_id = "tradejini";
        inst.brsymbol = id; // the order symId
        inst.instrument_token = row.text("excToken").toLongLong();
        if (inst.instrument_token <= 0) // indices have negative ones
            inst.instrument_token = norm::stable_token(id);
        inst.exchange_token = inst.instrument_token;
        inst.lot_size = qMax(1, row.text("lot").toInt());
        inst.freeze_quantity = row.text("freezeQty").toInt();
        const double tick = row.number("tick");
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        if (p.first() == "EQT" && p.size() == 4) {
            inst.brexchange = p[3].toUpper();
            inst.name = row.text("desc").toUpper();
            norm::complete_cash(inst, inst.brexchange, p[1], p[2]);
        } else if (p.first() == "IDX") {
            inst.brexchange = p[2].toUpper();
            inst.instrument_type = InstrumentType::INDEX;
            norm::complete(inst, inst.brexchange, {}, row.text("symbol"));
            inst.name = inst.symbol;
        } else if ((p.first().startsWith("FUT") || p.first().startsWith("OPT")) && p.size() >= 4) {
            inst.brexchange = p[2].toUpper();
            inst.instrument_type = norm::contract_type(p.value(5));
            inst.strike = p.value(4).toDouble();
            inst.name = p[1].toUpper();
            norm::complete(inst, inst.brexchange, norm::expiry_date(p[3]));
        } else {
            LOG_DEBUG("TradejiniSource", QString("Row of an unknown kind in %1: %2").arg(group, id));
            return;
        }
        if (!inst.symbol.isEmpty())
            out.append(inst);
    });
    LOG_DEBUG("TradejiniSource", QString("Parsed %1 Tradejini instruments").arg(out.size()));
    return out;
}

} // namespace

void register_tradejini_source() {
    SymbolResolver::instance().register_source({QStringLiteral("tradejini"),
                                                [](const BrokerCredentials& c) { return download_tradejini(c); },
                                                [](const QByteArray& p) { return parse_tradejini(p); }});
}

} // namespace fincept::trading
