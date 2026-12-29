#pragma once
// BrokerListing — between the app's names for instruments and a broker's, for the adapters of
// brokers with an instrument list. Names in the app: InstrumentService ("NIFTY28DEC2625000CE" on
// "NFO"); the contract the adapters keep: BrokerInterface.h.
//
// Worker threads only: the first use of a broker reads its stored list.

#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentService.h"

#include <QHash>
#include <QVector>

namespace fincept::trading {

/// The app's name for an exchange or segment as brokers write it; one it does not know as it is.
inline QString app_exchange(const QString& raw) {
    static const QHash<QString, QString> kNames{
        {"NSECM", "NSE"},
        {"NSE_CM", "NSE"},
        {"NSE_EQ", "NSE"},
        {"BSECM", "BSE"},
        {"BSE_CM", "BSE"},
        {"BSE_EQ", "BSE"},
        {"NSEFO", "NFO"},
        {"NSE_FO", "NFO"},
        {"NSE_FNO", "NFO"},
        {"BSEFO", "BFO"},
        {"BSE_FO", "BFO"},
        {"BSE_FNO", "BFO"},
        {"NSECD", "CDS"},
        {"NCD_FO", "CDS"},
        {"CDE_FO", "CDS"},
        {"BSECD", "BCD"},
        {"BCD_FO", "BCD"},
        {"MCXFO", "MCX"},
        {"MCX_FO", "MCX"},
        {"MFO", "MCX"},
        {"MCX_COMM", "MCX"},
        {"NSE_CURRENCY", "CDS"},
        {"BSE_CURRENCY", "BCD"},
        {"NSE_COM", "NCO"},
        {"NSE_INDICES", "NSE_INDEX"},
        {"BSE_INDICES", "BSE_INDEX"},
    };
    const QString name = raw.trimmed().toUpper();
    return kNames.value(name, name);
}

/// The listing a caller means by `symbol` (any spelling InstrumentService::resolve() takes).
/// Nothing: the broker does not know it, or its list could not be loaded.
inline std::optional<Instrument> broker_listing(const QString& symbol, const QString& exchange,
                                                const QString& broker_id) {
    auto& names = InstrumentService::instance();
    names.load_from_db_worker(broker_id);
    return names.resolve(symbol, broker_id, exchange);
}

/// Why broker_listing() has nothing, for the user.
inline QString no_listing_reason(const QString& symbol, const QString& exchange, const QString& broker_id,
                                 const QString& broker_name) {
    if (!InstrumentService::instance().is_loaded(broker_id))
        return broker_name + ": the instrument list is not loaded yet. Try again in a minute.";
    return broker_name + " has no instrument " + symbol + (exchange.isEmpty() ? QString() : " on " + exchange) + '.';
}

struct ListingName {
    QString symbol;
    QString exchange;
};

/// The app's name for what the broker calls `symbol` on `exchange`, by its number there when the
/// broker gives one. Outside the list (delisted, a new listing) it keeps the broker's name.
inline ListingName app_name(const QString& symbol, const QString& exchange, const QString& broker_id,
                            qint64 token = 0) {
    auto& names = InstrumentService::instance();
    names.load_from_db_worker(broker_id);
    const QString ours = app_exchange(exchange);
    std::optional<Instrument> listing;
    if (token > 0)
        listing = names.find_by_token(token, ours, broker_id);
    if (!listing && !symbol.isEmpty())
        listing = names.resolve(symbol, broker_id, ours);
    return listing ? ListingName{listing->symbol, listing->exchange} : ListingName{symbol, ours};
}

/// One symbol of a get_quotes() call: how it was asked for, and what it is.
struct QuoteTarget {
    QString asked;
    Instrument listing;

    /// `quote` under the name it was asked for, with its change since the previous close.
    BrokerQuote named(BrokerQuote quote) const {
        quote.symbol = asked;
        quote.exchange = listing.exchange;
        quote.change = quote.close > 0 ? quote.ltp - quote.close : 0.0;
        quote.change_pct = quote.close > 0 ? quote.change / quote.close * 100.0 : 0.0;
        return quote;
    }
};

/// The listings behind `symbols`; one the broker does not know is left out.
inline QVector<QuoteTarget> quote_targets(const QVector<QString>& symbols, const QString& broker_id) {
    QVector<QuoteTarget> out;
    out.reserve(symbols.size());
    for (const QString& symbol : symbols) {
        if (const auto listing = broker_listing(symbol, {}, broker_id))
            out.append({symbol, *listing});
    }
    return out;
}

} // namespace fincept::trading
