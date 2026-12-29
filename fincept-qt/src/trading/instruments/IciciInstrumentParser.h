#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses ICICI Direct's SecurityMaster.zip, the list its Breeze API works from: one CSV file
/// per segment, read by column name.
///
/// `brsymbol` is ICICI's own code for the share or the UNDERLYING (Breeze's `stock_code`:
/// "RELIND", and "NIFTY" for every NIFTY contract; an order names expiry, strike and right
/// next to it). `broker_token` is the text by which an index streams ("NIFTY 50"); it is empty
/// for everything else.
class IciciInstrumentParser {
  public:
    static QVector<Instrument> parse(const QByteArray& zip);
};

} // namespace fincept::trading
