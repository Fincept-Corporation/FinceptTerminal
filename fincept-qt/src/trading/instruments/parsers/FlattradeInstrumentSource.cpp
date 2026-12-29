#include "trading/instruments/parsers/FlattradeInstrumentSource.h"

#include "core/logging/Logger.h"
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentDownload.h"
#include "trading/instruments/InstrumentSource.h"
#include "trading/instruments/SymbolResolver.h"
#include "trading/instruments/parsers/NorenSymbolParser.h"

#include <QStringList>

namespace fincept::trading {
namespace {

QByteArray download_flattrade(const BrokerCredentials&) {
    const auto file = [](const char* name, bool required) {
        return ListFile{
            {}, // every file has the same columns and says which exchange a row is on
            QStringLiteral("https://flattrade.s3.ap-south-1.amazonaws.com/scripmaster/%1").arg(QLatin1String(name)),
            required};
    };
    return http_get_files_blocking(
        {file("NSE_Equity.csv", true), file("BSE_Equity.csv", true), file("Nfo_Equity_Derivatives.csv", true),
         file("Nfo_Index_Derivatives.csv", true), file("Bfo_Index_Derivatives.csv", true), file("Commodity.csv", true),
         file("Bfo_Equity_Derivatives.csv", false), file("Currency_Derivatives.csv", false)});
}

QVector<Instrument> parse_flattrade(const QByteArray& payload) {
    QVector<Instrument> out;
    if (payload.isEmpty())
        return out;

    // Uniform 9-col layout across all files:
    // Exchange, Token, Lotsize, Symbol, Tradingsymbol, Instrument, Expiry, Strike, Optiontype
    const QString text = QString::fromUtf8(payload);
    const QList<QStringView> lines = QStringView(text).split(u'\n');
    for (const QStringView lv : lines) {
        const QString line = lv.trimmed().toString();
        if (line.isEmpty())
            continue;
        const QStringList c = line.split(',');
        if (c.size() < 9)
            continue;
        NorenRow r;
        r.brexchange = c[0].trimmed().toUpper();
        r.token = c[1];
        r.lot_size = c[2].toInt();
        r.name = c[3];
        r.brsymbol = c[4];
        r.raw_instrument = c[5];
        r.expiry_raw = c[6];
        r.strike = c[7].toDouble();
        r.option_type = c[8];
        r.tick_size = (r.brexchange == "CDS") ? 0.0025 : 0.05; // no tick column in master
        if (auto inst = noren_build(QStringLiteral("flattrade"), r)) // no token in a file's header row
            out.append(*std::move(inst));
    }

    LOG_DEBUG("FlattradeSource", QString("Parsed %1 Flattrade instruments").arg(out.size()));
    return out;
}

} // namespace

void register_flattrade_source() {
    SymbolResolver::instance().register_source({QStringLiteral("flattrade"),
                                                [](const BrokerCredentials& c) { return download_flattrade(c); },
                                                [](const QByteArray& p) { return parse_flattrade(p); }});
}

} // namespace fincept::trading
