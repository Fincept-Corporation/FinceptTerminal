#include "trading/instruments/parsers/MotilalInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/CsvUtil.h"

#include <QRegularExpression>
#include <QStringList>
#include <QStringView>

namespace fincept::trading {
namespace {

// Public scrip-master + index CSVs per exchange (no auth). Each file has its own
// header row, so download joins them into one payload with section markers and
// parse rebuilds a csv::header_index per section.
const QString kScripMarker = QStringLiteral("#SCRIP:");
const QString kIndexMarker = QStringLiteral("#INDEX:");

QByteArray download_motilal(const BrokerCredentials&) {
    const auto scrips = [](const char* exchange, bool required) {
        const QString name = QString::fromLatin1(exchange);
        return ListFile{kScripMarker + name,
                        QStringLiteral("https://openapi.motilaloswal.com/getscripmastercsv?name=") + name, required};
    };
    const auto indices = [](const char* exchange) {
        const QString name = QString::fromLatin1(exchange);
        return ListFile{kIndexMarker + name,
                        QStringLiteral("https://openapi.motilaloswal.com/getindexdatacsv?name=") + name, false};
    };
    return http_get_files_blocking({scrips("NSE", true), scrips("BSE", true), scrips("NSEFO", true),
                                    scrips("BSEFO", true), scrips("MCX", true), scrips("NSECD", false), indices("NSE"),
                                    indices("BSE")});
}

// Motilal exchange code → canonical exchange. Unmapped codes are skipped.
QString canon_exchange(const QString& raw) {
    const QString e = raw.trimmed().toUpper();
    if (e == "NSE")
        return "NSE";
    if (e == "BSE")
        return "BSE";
    if (e == "NSEFO")
        return "NFO";
    if (e == "NSECD")
        return "CDS";
    if (e == "MCX")
        return "MCX";
    if (e == "BSEFO")
        return "BFO";
    if (e == "BSECD")
        return "BCD";
    return {};
}

// A share, bond or contract; nothing for spot rates (instrument "COM", "UND…").
// `bse_tickers`: BSE token → ticker, filled from the cash rows, which come first.
std::optional<Instrument> parse_scrip(const csv::Row& row, QHash<QString, QString>& bse_tickers) {
    Instrument inst;
    inst.brexchange = row.text("exchangename").toUpper();
    const QString exch = canon_exchange(inst.brexchange);
    const QString token = row.text("scripcode");
    inst.instrument_token = token.toLongLong();
    if (exch.isEmpty() || inst.instrument_token <= 0)
        return std::nullopt;
    inst.brsymbol = row.text("scripname");
    inst.lot_size = qMax(1, row.text("marketlot").toInt());
    // Rounded to three decimals, which currencies need four of.
    const double tick = exch == "CDS" || exch == "BCD" ? 0.0025 : row.number("ticksize");
    inst.tick_size = tick > 0.0 ? tick : 0.05;

    const QString ticker = row.text("scripshortname").toUpper();
    const QString option = row.text("optiontype").toUpper(); // for cash rows the series or BSE group
    if (exch == "NSE" || exch == "BSE") {
        inst.name = row.text("scripfullname").section('-', 0, -2).toUpper(); // "RELIANCE INDUSTRIES LTD-RELIANCE EQ"
        norm::complete_cash(inst, exch, ticker, option);
        if (exch == "BSE")
            bse_tickers.insert(token, ticker);
        return inst;
    }
    const QString kind = row.text("instrumentname");
    if (!kind.startsWith("FUT") && !kind.startsWith("OPT"))
        return std::nullopt;
    inst.name = ticker;
    if (exch == "BFO") { // an internal code there: "WIPR" for WIPRO, whose token is given as well
        static const QHash<QString, QString> kIndices{
            {"BSX", "SENSEX"}, {"SX50", "SENSEX50"}, {"BKX", "BANKEX"}, {"BIT", "FOCIT"}};
        inst.name = kIndices.value(ticker, bse_tickers.value(row.text("ultoken"), ticker));
    }
    inst.instrument_type = norm::contract_type(option);
    if (inst.instrument_type != InstrumentType::FUT)
        inst.strike = row.number("strikeprice");
    // The expiry column counts from 1980; the name has the date: "NIFTY 25-Aug-2026 CE 7500".
    static const QRegularExpression kDate(QStringLiteral("\\d{2}-[A-Za-z]{3}-\\d{4}"));
    norm::complete(inst, exch, norm::expiry_date(kDate.match(inst.brsymbol).captured(0)));
    return inst;
}

std::optional<Instrument> parse_index(const csv::Row& row) {
    Instrument inst;
    inst.brexchange = row.text("exchangename").toUpper();
    inst.brsymbol = row.text("indexname");
    inst.instrument_token = row.text("indexcode").toLongLong();
    if (inst.brsymbol.isEmpty())
        return std::nullopt;
    if (inst.instrument_token == 0)
        inst.instrument_token = norm::stable_token(inst.brsymbol);
    inst.instrument_type = InstrumentType::INDEX;
    norm::complete(inst, inst.brexchange, {}, inst.brsymbol);
    inst.name = inst.symbol;
    return inst;
}

QVector<Instrument> parse_motilal(const QByteArray& payload) {
    QVector<Instrument> out;
    QHash<QString, QString> bse_tickers;
    const auto add = [&out](std::optional<Instrument> inst) {
        if (!inst || inst->symbol.isEmpty())
            return;
        inst->broker_id = "motilal";
        inst->exchange_token = inst->instrument_token;
        out.append(*std::move(inst));
    };
    csv::for_each_section_row(payload, kScripMarker,
                              [&](const QString&, const csv::Row& row) { add(parse_scrip(row, bse_tickers)); });
    csv::for_each_section_row(payload, kIndexMarker,
                              [&](const QString&, const csv::Row& row) { add(parse_index(row)); });
    LOG_DEBUG("MotilalSource", QString("Parsed %1 Motilal instruments").arg(out.size()));
    return out;
}

} // namespace

void register_motilal_source() {
    SymbolResolver::instance().register_source({QStringLiteral("motilal"),
                                                [](const BrokerCredentials& c) { return download_motilal(c); },
                                                [](const QByteArray& p) { return parse_motilal(p); }});
}

} // namespace fincept::trading
