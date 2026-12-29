#pragma once
// ExchangeOptions — listed options and futures of the exchanges outside the US and India, as
// plain values: whose exchange lists the options of a symbol, the clock its contracts run on, and
// the parsers of scripts/derivatives/exchange_options.py ("underlyings", "futures"; its "chain"
// reply is read by market::parse_free_chain).
//
// Qt Core only, no network and no texts: ExchangeOptionsService and FreeOptionChainService fetch.
// Tests: tst_exchange_options, on recorded replies.

#include "services/options/DerivMarketData.h"

#include <QByteArray>
#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::services::options::exchange {

struct Underlying {
    QString symbol; ///< Yahoo's ("^TWII", "2330.TW"), else the exchange's root ("TEO")
    QString name;   ///< "TAIEX options (TXO)"
    QString kind;   ///< index | share | etf | commodity | currency
    QString root;   ///< "TXO"
    QString currency;
    double multiplier = 0; ///< 0 = the exchange's list does not say
    QString style;         ///< european | american
    QString source;        ///< "TAIFEX"
    QString delay;         ///< "end of day of 2026-12-24", "15 min"
};

struct UnderlyingList {
    QString status = QStringLiteral("ok"); ///< ok | not_available | feed_unavailable | bad_request | parse_error
    QString message;                       ///< plain sentence when not ok
    QString country;                       ///< ISO-2
    QVector<Underlying> rows;
    bool ok() const { return status == QLatin1String("ok") && !rows.isEmpty(); }
};

struct FutureRow {
    QString root;
    QString name;
    QString contract; ///< "2027-03"
    QDate expiry;     ///< invalid = not in the source
    double last = market::kNoValue;
    double settle = market::kNoValue;
    double change = market::kNoValue;
    qint64 volume = 0;
    qint64 open_interest = 0;
    QString currency;
    double multiplier = 0; ///< 0 = not in the source
    QDate as_of;
    QString delay;
};

struct FuturesList {
    QString status = QStringLiteral("ok");
    QString message;
    QString country;
    QString source;
    QDateTime fetched_at; ///< UTC
    QVector<FutureRow> rows;
    bool ok() const { return status == QLatin1String("ok") && !rows.isEmpty(); }
};

UnderlyingList parse_underlyings(const QByteArray& json);
FuturesList parse_futures(const QByteArray& json);

/// What a page opens on: the first index of the list, else its first row; empty without rows.
QString default_underlying(const UnderlyingList& list);

/// (root, name) of every future in the list, in its order.
QVector<QPair<QString, QString>> futures_roots(const FuturesList& list);
/// The contract months of one root (upper or lower case) as the curve the CURVES page draws. Months are
/// compared at the settlement price, which every month has at the same moment.
market::FuturesCurve futures_curve(const FuturesList& list, const QString& root);

/// True for the countries exchange_options.py knows, those it only explains included.
bool is_served(const QString& country);
/// Whose exchange is asked for options of `symbol`; empty = the US feeds (deriv_market.py), as always
/// for India and the US. `home` is the user's own country when it is served, else empty: it answers
/// for no symbol at all, currency pairs and names no market is known for.
QString listing_country(const QString& symbol, const QString& home);

/// Puts the chain on its exchange's clock: every expiry ends when trading ends there. Before
/// market::analyse_chain.
void set_clock(market::FreeChain& chain);

/// "28 Dec 13:45 Taipei": the chain's quote time where it is traded. Empty without one.
QString quote_clock(const market::FreeChain& chain);

} // namespace fincept::services::options::exchange
