#pragma once
// InstrumentResolve — which listing a caller means by a symbol string.
//
// The same contract reaches us in several spellings: the canonical one
// ("NIFTY28MAR2422000CE"), the broker's own ("NIFTY24MAR22000CE", "RELIANCE-EQ"),
// with an exchange prefix, ours or the broker's ("NFO:…", "NSE_FO:…"), or without,
// sometimes with the broker's token ("NSE:RELIANCE:2885"). Live subscriptions and
// quote polls used to look every one of them up as a canonical symbol on NSE, so held
// options, futures, commodities and BSE shares were never found and showed no live price.
//
// These are the pure rules behind InstrumentService::resolve(): header-only, Qt
// Core only, covered by tests/tst_broker_listing.cpp.

#include "trading/instruments/InstrumentTypes.h"

#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>

#include <limits>

namespace fincept::trading {

/// A symbol string taken apart. All upper-case; `exchange` / `token` empty or 0 when
/// the string did not carry them.
struct InstrumentQuery {
    QString exchange;
    QString name;
    qint64 token = 0;
};

/// "NFO:NIFTY24MAR22000CE", "NSE:RELIANCE:2885", "RELIANCE" — a prefix in the string
/// wins over `exchange_hint`.
inline InstrumentQuery parse_instrument_query(const QString& symbol, const QString& exchange_hint = {}) {
    InstrumentQuery q;
    const QStringList parts = symbol.trimmed().toUpper().split(QLatin1Char(':'));
    if (parts.size() >= 2) {
        q.exchange = parts.at(0).trimmed();
        q.name = parts.at(1).trimmed();
        if (parts.size() >= 3)
            q.token = parts.at(2).trimmed().toLongLong();
    } else {
        q.name = parts.value(0).trimmed();
    }
    if (q.exchange.isEmpty())
        q.exchange = exchange_hint.trimmed().toUpper();
    return q;
}

inline constexpr int kNoListing = std::numeric_limits<int>::max();

/// How well a listing on `listed` answers a question about `wanted`: lower is better,
/// kNoListing = it is not the one meant.
///
/// No exchange given: NSE before BSE (as everywhere in the app), then the derivative
/// and commodity segments, where a contract name is unique. An exchange given: that
/// one, or — for a cash exchange — its own segments, because "NSE:" also prefixes NSE
/// futures, options and indices on some brokers. Never the other exchange: a BSE
/// price must not appear under a question about NSE.
inline int instrument_listing_rank(const QString& listed, const QString& wanted) {
    static const QStringList kPreference{
        QStringLiteral("NSE"), QStringLiteral("BSE"),       QStringLiteral("NFO"),       QStringLiteral("BFO"),
        QStringLiteral("MCX"), QStringLiteral("CDS"),       QStringLiteral("BCD"),       QStringLiteral("NCDEX"),
        QStringLiteral("NCO"), QStringLiteral("NSE_INDEX"), QStringLiteral("BSE_INDEX"), QStringLiteral("MCX_INDEX")};
    const int pref = int(kPreference.indexOf(listed));
    const int rank = pref < 0 ? int(kPreference.size()) : pref;
    if (wanted.isEmpty())
        return rank;
    if (listed == wanted)
        return 0;
    static const QStringList kNseSegments{QStringLiteral("NFO"), QStringLiteral("CDS"), QStringLiteral("NCO"),
                                          QStringLiteral("NSE_INDEX")};
    static const QStringList kBseSegments{QStringLiteral("BFO"), QStringLiteral("BCD"), QStringLiteral("BSE_INDEX")};
    const bool own_segment = (wanted == QLatin1String("NSE") && kNseSegments.contains(listed)) ||
                             (wanted == QLatin1String("BSE") && kBseSegments.contains(listed)) ||
                             (wanted == QLatin1String("MCX") && listed == QLatin1String("MCX_INDEX"));
    return own_segment ? 1 + rank : kNoListing;
}

/// The same for one row of a broker's list: `wanted` may also be the broker's own name for the
/// segment ("NSE_FO").
inline int instrument_listing_rank(const Instrument& inst, const QString& wanted) {
    const int rank = instrument_listing_rank(inst.exchange, wanted);
    const bool own_name = rank == kNoListing && inst.brexchange.compare(wanted, Qt::CaseInsensitive) == 0;
    return own_name ? 0 : rank;
}

/// Name → listings, as InstrumentService caches them: keyed (NAME, EXCHANGE). A null value
/// is a name that several contracts share, which identifies none of them.
using InstrumentsByName = QMap<QPair<QString, QString>, const Instrument*>;

/// The best listing called `name` in `by_name`, or null.
inline const Instrument* best_listing(const InstrumentsByName& by_name, const QString& name, const QString& wanted) {
    const Instrument* best = nullptr;
    int best_rank = kNoListing;
    for (auto it = by_name.lowerBound({name, QString()}); it != by_name.cend() && it.key().first == name; ++it) {
        if (!it.value())
            continue;
        if (const int rank = instrument_listing_rank(*it.value(), wanted); rank < best_rank) {
            best_rank = rank;
            best = it.value();
        }
    }
    return best;
}

/// The listing meant by `q`: canonical names first, then the broker's own, each also
/// without the "-EQ" series suffix. Null when neither list knows it.
inline const Instrument* resolve_listing(const InstrumentsByName& by_symbol, const InstrumentsByName& by_brsymbol,
                                         const InstrumentQuery& q) {
    if (q.name.isEmpty())
        return nullptr;
    if (const Instrument* i = best_listing(by_symbol, q.name, q.exchange))
        return i;
    if (const Instrument* i = best_listing(by_brsymbol, q.name, q.exchange))
        return i;
    if (q.name.endsWith(QLatin1String("-EQ")))
        return best_listing(by_symbol, q.name.chopped(3), q.exchange);
    return nullptr;
}

} // namespace fincept::trading
