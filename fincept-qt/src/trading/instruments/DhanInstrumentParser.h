#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses Dhan's scrip-master CSV (https://images.dhan.co/api-data/api-scrip-master.csv), read
/// by column name. `instrument_token` is Dhan's numeric securityId, which orders, quotes and
/// history are asked by.
///
/// The underlying of a contract is taken from its trading symbol ("BAJAJ-AUTO-Feb2027-5400-PE"):
/// the column for it is empty for NSE and holds an internal code for BSE ("BSXOPT").
class DhanInstrumentParser {
  public:
    static QVector<Instrument> parse(const QByteArray& csv_data);
};

} // namespace fincept::trading
