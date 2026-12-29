#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses Angel One's OpenAPIScripMaster.json, one array of
///   { token, symbol, name, expiry "28JAN2027", strike, lotsize, instrumenttype, exch_seg, tick_size, … }
/// with every value a string, into Instruments.
///
/// Spot rates of currencies, bonds and commodities are left out (they cannot be traded or
/// streamed), and so are NCDEX contracts, whose tokens are not numbers.
class AngelOneInstrumentParser {
  public:
    static QVector<Instrument> parse(const QByteArray& json);
};

} // namespace fincept::trading
