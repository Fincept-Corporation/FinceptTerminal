#include "trading/instruments/parsers/KotakInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/CsvUtil.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QStringView>
#include <QTimeZone>

namespace fincept::trading {
namespace {

const QString kMarker = QStringLiteral("#SEG:");

// Map a master CSV filename to its segment key.
QString segment_for_file(const QString& url) {
    const QString f = url.toLower();
    if (f.contains("nse_cm"))
        return "NSE_CM";
    if (f.contains("bse_cm"))
        return "BSE_CM";
    if (f.contains("nse_fo"))
        return "NSE_FO";
    if (f.contains("bse_fo"))
        return "BSE_FO";
    if (f.contains("cde_fo"))
        return "CDE_FO";
    if (f.contains("mcx_fo"))
        return "MCX_FO";
    return {};
}

QByteArray download_kotak(const BrokerCredentials& creds) {
    // access_token packed: trading_token:::trading_sid:::base_url:::portal_token:::server_id
    const QStringList parts = creds.access_token.split(":::");
    if (parts.size() < 4) {
        // Never the token itself: only how many parts it had.
        LOG_WARN("KotakSource", logf("Kotak instrument master not fetched: the session token is not in the expected "
                                     "form; sign in to Kotak again",
                                     {{"broker", "kotak"}, {"token_parts", static_cast<int>(parts.size())}, {"expected", 4}}));
        return {};
    }
    const QString base_url = parts[2];
    const QString token = parts[3];
    if (base_url.isEmpty() || token.isEmpty())
        return {};

    const QByteArray paths_resp =
        http_get_blocking(base_url + "/script-details/1.0/masterscrip/file-paths", {{"Authorization", token}}, 30000);
    if (paths_resp.isEmpty())
        return {};
    const QJsonArray files =
        QJsonDocument::fromJson(paths_resp).object().value("data").toObject().value("filesPaths").toArray();

    QVector<ListFile> lists;
    for (const QJsonValue& file : files) {
        const QString url = file.toString();
        const QString seg = segment_for_file(url);
        if (!seg.isEmpty()) // not nse_com and the like
            lists.append({kMarker + seg, url, seg != QLatin1String("CDE_FO")});
    }
    return http_get_files_blocking(lists);
}

QVector<Instrument> parse_kotak(const QByteArray& payload) {
    QVector<Instrument> out;
    csv::for_each_section_row(payload, kMarker, [&out](const QString& seg, const csv::Row& row) {
        Instrument inst;
        inst.broker_id = "kotak";
        inst.instrument_token = row.text("pSymbol").toLongLong();
        inst.exchange_token = inst.instrument_token;
        inst.brsymbol = row.text("pTrdSymbol");
        inst.name = row.text("pSymbolName").toUpper();
        if (inst.instrument_token <= 0)
            return;
        inst.lot_size = qMax(1, row.text("lLotSize").toInt());
        inst.freeze_quantity = row.text("lFreezeQty").toInt();
        // Prices are in paise, those of currencies in ten-millionths of a rupee.
        const double unit = seg == "CDE_FO" ? 1e7 : 100.0;
        const double tick = row.number("dTickSize") / unit;
        inst.tick_size = tick > 0.0 ? tick : 0.05;

        if (seg == "NSE_CM" || seg == "BSE_CM") {
            inst.brexchange = seg == "NSE_CM" ? "NSE" : "BSE";
            if (row.text("pISIN").isEmpty()) {
                inst.instrument_type = InstrumentType::INDEX;
                norm::complete(inst, inst.brexchange, {}, inst.name);
            } else {
                norm::complete_cash(inst, inst.brexchange, inst.name, row.text("pGroup"));
            }
        } else {
            // Unix seconds, on NSE counted from 1980. Without one, it is a spot rate.
            const qint64 seconds = row.text("lExpiryDate").toLongLong();
            if (seconds <= 0)
                return;
            const qint64 epoch = seg == "NSE_FO" || seg == "CDE_FO" ? 315513000 : 0;
            const QDate expiry = QDateTime::fromSecsSinceEpoch(seconds + epoch, QTimeZone::UTC).date();
            inst.brexchange = row.text("pExchSeg");
            inst.instrument_type = norm::contract_type(row.text("pOptionType").toUpper());
            if (inst.instrument_type != InstrumentType::FUT)
                inst.strike = row.number("dStrikePrice") / unit;
            if (seg == "BSE_FO") { // BSE's own list has internal codes as names ("BSXOPT")
                const QString underlying = norm::parse_contract_name(inst.brsymbol, expiry).underlying;
                if (!underlying.isEmpty())
                    inst.name = underlying;
            }
            norm::complete(inst,
                           seg == "NSE_FO"   ? "NFO"
                           : seg == "BSE_FO" ? "BFO"
                           : seg == "CDE_FO" ? "CDS"
                                             : "MCX",
                           expiry);
        }
        if (!inst.symbol.isEmpty())
            out.append(inst);
    });
    LOG_DEBUG("KotakSource", QString("Parsed %1 Kotak instruments").arg(out.size()));
    return out;
}

} // namespace

void register_kotak_source() {
    SymbolResolver::instance().register_source({QStringLiteral("kotak"),
                                                [](const BrokerCredentials& c) { return download_kotak(c); },
                                                [](const QByteArray& p) { return parse_kotak(p); }});
}

} // namespace fincept::trading
