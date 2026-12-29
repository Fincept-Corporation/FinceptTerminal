#pragma once
// HeldMapping — what an account holds as rows of the derivatives position book. Pure, Qt Core only; covered by
// tests/tst_held_contracts.cpp. HeldContracts reads the accounts and keeps the prices.

#include "services/options/BookTypes.h"
#include "services/options/OptionExpiry.h"
#include "trading/charges/ContractName.h"

#include <QDateTime>
#include <QString>

#include <cmath>
#include <functional>
#include <optional>

namespace fincept::services::options::held {

/// One position or holding of a broker account or a paper portfolio.
struct Row {
    QString account; ///< its name, for the user
    QString account_id;
    QString symbol;   ///< the app's name of it, without the exchange
    QString exchange; ///< "NFO", "MCX", "NSE" …; empty for US brokers
    QString product;
    QString currency;
    double quantity = 0;   ///< negative = short
    double multiplier = 0; ///< money per point for one unit of `quantity`; 0 = not said
    double entry = 0;
    double last = 0; ///< 0 = none
};

/// "NFO:NIFTY29DEC2624000CE": what a broker is asked for, and the key of its price.
inline QString contract_key(const Row& row) {
    return row.exchange.isEmpty() ? row.symbol : row.exchange + QLatin1Char(':') + row.symbol;
}

/// The exchange whose hours the row's price follows, as core::market::venue_by_code() knows it.
inline QString venue_code(const QString& exchange, bool us_option) {
    if (us_option)
        return QStringLiteral("NYSE");
    if (exchange == QLatin1String("MCX") || exchange == QLatin1String("NCO"))
        return QStringLiteral("MCX");
    if (exchange == QLatin1String("CDS") || exchange == QLatin1String("BCD"))
        return QStringLiteral("CDS");
    return QStringLiteral("NSE"); // BSE keeps the same hours
}

/// Whether options of this exchange are exercised into a future: commodities and currencies in India.
inline bool on_a_future(const QString& exchange) {
    return exchange == QLatin1String("MCX") || exchange == QLatin1String("NCO") || exchange == QLatin1String("CDS") ||
           exchange == QLatin1String("BCD");
}

/// When trading in the contract ends, UTC. Commodities go on into the evening: `session_close` gives the end of
/// the exchange's session on a day. Invalid when the name does not say the day it expires.
inline QDateTime contract_end(const trading::ContractParts& contract, const QString& exchange,
                              const std::function<QDateTime(const QDate&)>& session_close) {
    if (!contract.expiry.isValid())
        return {};
    if (contract.us_option)
        return option_expiry_moment(contract.expiry, ExpiryVenue::US);
    if (exchange == QLatin1String("CDS") || exchange == QLatin1String("BCD"))
        return QDateTime(contract.expiry, QTime(12, 30), india_time_zone()).toUTC();
    if (exchange == QLatin1String("MCX") || exchange == QLatin1String("NCO"))
        return session_close(contract.expiry);
    return option_expiry_moment(contract.expiry, ExpiryVenue::India);
}

/// The row as a position with one leg. `contract` = trading::contract_parts(row.symbol), or none for shares, whose
/// name is then the underlying.
inline book::BookPosition book_position(const Row& row, const std::optional<trading::ContractParts>& contract) {
    book::BookPosition p;
    p.id = row.account_id + QLatin1Char('|') + contract_key(row) + QLatin1Char('|') + row.product;
    p.book = row.account;
    p.name = row.account;
    p.currency = row.currency;
    p.notes = row.product;
    book::BookLeg leg;
    leg.quantity = row.quantity;
    leg.entry_price = row.entry;
    leg.contract = contract_key(row).toUpper();
    if (!contract) {
        p.kind = QStringLiteral("stock");
        p.underlying = row.symbol;
        p.multiplier = 1;
        leg.type = book::LegType::Stock;
        if (row.multiplier > 0)
            leg.quantity *= row.multiplier; // shares have no multiplier of their own in the book
    } else {
        p.kind = contract->is_option() ? QStringLiteral("option") : QStringLiteral("future");
        p.underlying = contract->underlying;
        p.multiplier = row.multiplier > 0 ? row.multiplier : contract->us_option ? 100 : 1;
        leg.type = !contract->is_option()                                 ? book::LegType::Future
                   : contract->kind == trading::ContractParts::Kind::Call ? book::LegType::Call
                                                                          : book::LegType::Put;
        leg.strike = contract->strike;
        leg.expiry = contract->expiry;
    }
    p.legs = {leg};
    return p;
}

} // namespace fincept::services::options::held
