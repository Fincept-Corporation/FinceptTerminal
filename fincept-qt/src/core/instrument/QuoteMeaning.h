#pragma once
// QuoteMeaning — what the move of a quote means. A share that rises has gained; a yield, a volatility
// gauge or a currency pair has only moved. Pure (Qt Core): tests/tst_markets_logic.cpp.

#include "core/instrument/Instrument.h"

#include <QSet>
#include <QString>

namespace fincept::core::instrument {

/// A yield, quoted in percent ("^TNX" 4.25). Its moves are told in basis points: the percent change of
/// a percentage says nothing.
inline bool is_yield(const QString& symbol) {
    static const QSet<QString> kYields{QStringLiteral("^IRX"), QStringLiteral("^FVX"), QStringLiteral("^TNX"),
                                       QStringLiteral("^TYX")};
    return kYields.contains(symbol);
}

/// A gauge of expected swings ("^VIX", "^INDIAVIX"): it rises when markets fall.
inline bool is_volatility_gauge(const QString& symbol) {
    static const QSet<QString> kOthers{QStringLiteral("^VXN"),   QStringLiteral("^VXD"),  QStringLiteral("^RVX"),
                                       QStringLiteral("^OVX"),   QStringLiteral("^GVZ"),  QStringLiteral("^MOVE"),
                                       QStringLiteral("^SKEW"),  QStringLiteral("^V2TX"), QStringLiteral("^VHSI"),
                                       QStringLiteral("^VKOSPI")};
    return kOthers.contains(symbol) || (symbol.startsWith(QLatin1Char('^')) && symbol.contains(QLatin1String("VIX")));
}

/// Whether a rise is a gain: shares, funds and indices of them, futures, coins. For counts of what
/// advances and for lists of gainers and losers.
inline bool rise_is_gain(const QString& symbol, AssetClass cls) {
    return cls != AssetClass::Fx && symbol != QLatin1String("DX-Y.NYB") && !is_yield(symbol) &&
           !is_volatility_gauge(symbol);
}

} // namespace fincept::core::instrument
