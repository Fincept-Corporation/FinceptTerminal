#include "trading/instruments/FyersInstrumentParser.h"

#include "core/logging/Logger.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/websocket/FyersFeedTopic.h"

#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QTimeZone>

namespace fincept::trading {
namespace {

constexpr const char* kFyersParserTag = "FyersParser";

// One row of either list form.
struct FyersListRow {
    QString ticker;    // "NSE:BANKNIFTY26DECFUT"
    QString ex_symbol; // "BANKNIFTY": the share or the underlying
    QString option;    // "CE", "PE", "XX" or empty
    QString series;    // cash JSON only: "EQ", "BE", "W1", "A", "F", …
    QString display;   // cash JSON only: "NIFTY Bank"
    qint64 fytoken = 0;
    qint64 ex_token = 0;
    qint64 expiry = 0; // epoch seconds
    double strike = 0.0;
    double tick = 0.0;
    int lot = 0;
    int freeze = 0; // cash JSON only: the most of one order
    int kind = -1;  // exInstType
    int segment = 0;
};

FyersListRow fyers_json_row(const QString& ticker, const QJsonObject& o) {
    FyersListRow r;
    r.ticker = ticker;
    r.ex_symbol = o.value("exSymbol").toString().trimmed();
    r.option = o.value("optType").toString().trimmed();
    r.series = o.value("exSeries").toString().trimmed();
    r.display = o.value("display_format_mob").toString().trimmed();
    r.fytoken = o.value("fyToken").toString().toLongLong();
    r.ex_token = o.value("exToken").toVariant().toLongLong();
    r.expiry = o.value("expiryDate").toVariant().toLongLong();
    r.strike = o.value("strikePrice").toDouble();
    r.tick = o.value("tickSize").toDouble();
    r.lot = o.value("minLotSize").toInt();
    r.freeze = o.value("qtyFreeze").toString().toInt();
    r.kind = o.value("exInstType").toInt(-1);
    r.segment = o.value("segment").toInt();
    return r;
}

// 0 fyToken, 1 description, 2 kind, 3 lot, 4 tick, 5 ISIN, 6 session, 7 updated, 8 expiry, 9 ticker,
// 10 exchange, 11 segment, 12 exchange token, 13 underlying, 14 its token, 15 strike, 16 option type, …
constexpr int kFyersCsvColumns = 17; // the ones read here; five more follow

FyersListRow fyers_csv_row(const QList<QByteArray>& c) {
    FyersListRow r;
    r.ticker = QString::fromUtf8(c.at(9)).trimmed();
    r.ex_symbol = QString::fromUtf8(c.at(13)).trimmed();
    r.option = QString::fromUtf8(c.at(16)).trimmed();
    r.fytoken = c.at(0).toLongLong();
    r.ex_token = c.at(12).toLongLong();
    r.expiry = c.at(8).toLongLong();
    r.strike = c.at(15).toDouble();
    r.tick = c.at(4).toDouble();
    r.lot = c.at(3).toInt();
    r.kind = c.at(2).toInt();
    r.segment = c.at(11).toInt();
    return r;
}

// Fyers' segments: 10 cash, 11 equity derivatives, 12 currency, 20 commodities. Empty = a
// segment this build does not know.
QString fyers_exchange(const QString& exchange, int segment) {
    static const QHash<QString, QHash<int, QString>> kExchanges{
        {QStringLiteral("NSE"),
         {{10, QStringLiteral("NSE")},
          {11, QStringLiteral("NFO")},
          {12, QStringLiteral("CDS")},
          {20, QStringLiteral("NCO")}}},
        {QStringLiteral("BSE"),
         {{10, QStringLiteral("BSE")}, {11, QStringLiteral("BFO")}, {12, QStringLiteral("BCD")}}},
        {QStringLiteral("MCX"), {{20, QStringLiteral("MCX")}}}};
    return kExchanges.value(exchange).value(segment);
}

// Only the name tells a future from what cannot be traded: each segment numbers its kinds
// differently.
InstrumentType fyers_type(const FyersListRow& r) {
    if (r.kind == 10)
        return InstrumentType::INDEX;
    if (r.segment == 10)
        return InstrumentType::EQ;
    const InstrumentType contract = norm::contract_type(r.option);
    const bool real = contract != InstrumentType::FUT || r.ticker.endsWith(QLatin1String("FUT"));
    return real ? contract : InstrumentType::UNKNOWN;
}

// The name an index streams under. Fyers publishes a table of them, but not for every index.
// The rest follow the exchange's own name, in the letter case of the display name.
QString fyers_index_feed_name(const FyersListRow& r, const QHash<QString, QString>& published) {
    const QString ticker = r.ticker.toUpper();
    if (const auto it = published.constFind(ticker); it != published.cend())
        return *it;
    static const QHash<QString, QString> kIrregular{
        {QStringLiteral("NSE:NIFTYALPHALOWVOL-INDEX"), QStringLiteral("NIFTY AlphaLowVol")},
        {QStringLiteral("NSE:NIFTY100ESGSECLDR-INDEX"), QStringLiteral("Nifty100ESGSecLdr")},
        {QStringLiteral("NSE:NIFTY200MOMENTM30-INDEX"), QStringLiteral("Nifty200Momentm30")},
        {QStringLiteral("BSE:100LARGECAPTMC-INDEX"), QStringLiteral("LCTMCI")},
        {QStringLiteral("BSE:DIVIDENDSTABILITY-INDEX"), QStringLiteral("BSEDSI")},
        {QStringLiteral("BSE:ENHANCEDVALUE-INDEX"), QStringLiteral("BSEEVI")},
        {QStringLiteral("BSE:LOWVOLATILITY-INDEX"), QStringLiteral("BSELVI")},
        {QStringLiteral("BSE:PRIVATEBANKS-INDEX"), QStringLiteral("BSEPBI")}};
    if (const auto it = kIrregular.constFind(ticker); it != kIrregular.cend())
        return *it;
    if (const QString main = fyers_main_index_feed(ticker); !main.isEmpty())
        return main;
    return r.display.compare(r.ex_symbol, Qt::CaseInsensitive) == 0 ? r.display : r.ex_symbol;
}

// The row as an Instrument, or one without a token when it is of no use. An index still lacks
// its symbol: that comes from its feed name.
Instrument fyers_instrument(const FyersListRow& r) {
    Instrument inst;
    const int colon = static_cast<int>(r.ticker.indexOf(QLatin1Char(':')));
    const QString native_exchange = r.ticker.left(qMax(colon, 0)).toUpper();
    const QString exchange = fyers_exchange(native_exchange, r.segment);
    if (exchange.isEmpty())
        return inst;

    inst.broker_id = QStringLiteral("fyers");
    inst.instrument_token = r.fytoken;
    inst.exchange_token = r.ex_token;
    // Without the exchange: the option chain puts brexchange + ":" in front itself.
    inst.brsymbol = r.ticker.mid(colon + 1);
    inst.brexchange = native_exchange;
    inst.name = r.ex_symbol.toUpper();
    inst.lot_size = qMax(1, r.lot);
    inst.freeze_quantity = r.freeze;
    inst.tick_size = r.tick > 0.0 ? r.tick : 0.05;
    inst.instrument_type = fyers_type(r);
    inst.exchange = norm::normalise_exchange(exchange, inst.instrument_type);
    if (inst.instrument_type == InstrumentType::INDEX)
        return inst;
    if (inst.instrument_type == InstrumentType::EQ) {
        norm::complete_cash(inst, exchange, r.ex_symbol, r.series);
        return inst;
    }
    if (inst.instrument_type == InstrumentType::UNKNOWN)
        return {};

    // The date in India. By offset: a Windows without the time zone tables knows no "Asia/Kolkata".
    constexpr int kIstOffsetSecs = 5 * 3600 + 30 * 60;
    if (inst.instrument_type != InstrumentType::FUT)
        inst.strike = r.strike;
    norm::complete(inst, exchange, QDateTime::fromSecsSinceEpoch(r.expiry + kIstOffsetSecs, QTimeZone::UTC).date());
    return inst;
}

} // namespace

QVector<Instrument> FyersInstrumentParser::parse(const QByteArray& payload) {
    QVector<Instrument> result;
    QHash<QString, QString> feed_names;            // "NSE:NIFTY50-INDEX" → "Nifty 50"
    QList<QPair<qsizetype, FyersListRow>> indices; // named once every document has been read

    const auto add = [&result, &indices](const FyersListRow& row) {
        Instrument inst = fyers_instrument(row);
        if (inst.instrument_token <= 0 || inst.brsymbol.isEmpty())
            return;
        if (inst.instrument_type == InstrumentType::INDEX)
            indices.append({result.size(), row});
        result.append(std::move(inst));
    };

    qsizetype start = 0;
    while (start < payload.size()) {
        qsizetype end = payload.indexOf(kDocumentSeparator, start);
        if (end < 0)
            end = payload.size();
        const QByteArray doc = QByteArray::fromRawData(payload.constData() + start, end - start);
        start = end + 1;

        if (!doc.trimmed().startsWith('{')) {
            qsizetype line_start = 0;
            while (line_start < doc.size()) {
                qsizetype line_end = doc.indexOf('\n', line_start);
                if (line_end < 0)
                    line_end = doc.size();
                const QList<QByteArray> cells =
                    QByteArray::fromRawData(doc.constData() + line_start, line_end - line_start).split(',');
                line_start = line_end + 1;
                if (cells.size() >= kFyersCsvColumns)
                    add(fyers_csv_row(cells));
            }
            continue;
        }

        QJsonParseError error;
        const QJsonObject rows = QJsonDocument::fromJson(doc, &error).object();
        if (error.error != QJsonParseError::NoError) {
            LOG_ERROR(kFyersParserTag, logf("Fyers instrument list unreadable",
                                            {{"error", error.errorString()}, {"bytes", doc.size()}}));
            continue;
        }
        for (auto it = rows.constBegin(); it != rows.constEnd(); ++it) {
            if (it.value().isString())
                feed_names.insert(it.key().toUpper(), it.value().toString());
            else if (it.value().isObject())
                add(fyers_json_row(it.key(), it.value().toObject()));
        }
    }

    for (const auto& [at, row] : std::as_const(indices)) {
        Instrument& inst = result[at];
        inst.broker_token = fyers_index_feed_name(row, feed_names);
        // The exchange's own name for it, as on every other broker; Fyers' ticker is not.
        inst.symbol = norm::normalise_index_symbol(inst.broker_token);
    }

    LOG_DEBUG(kFyersParserTag,
              logf("Fyers instruments parsed",
                   {{"count", result.size()}, {"indices", indices.size()}, {"feed_names", feed_names.size()}}));
    return result;
}

} // namespace fincept::trading
