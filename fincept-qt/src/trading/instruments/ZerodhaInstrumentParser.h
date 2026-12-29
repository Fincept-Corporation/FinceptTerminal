#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses Kite Connect's instruments CSV (GET https://api.kite.trade/instruments), read by
/// column name:
///   instrument_token, exchange_token, tradingsymbol, name, last_price, expiry, strike,
///   tick_size, lot_size, instrument_type, segment, exchange
///
/// Names are in double quotes. An index has the type EQ too: only the segment "INDICES" tells
/// it from a share.
class ZerodhaInstrumentParser {
  public:
    static QVector<Instrument> parse(const QByteArray& csv_data);
};

} // namespace fincept::trading
