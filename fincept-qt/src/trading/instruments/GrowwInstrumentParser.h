#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses Groww's instruments CSV (https://growwapi-assets.groww.in/instruments/instrument.csv),
/// read by column name. Contracts marked `is_reserved` are left out: the exchange has not opened
/// them for trading yet.
class GrowwInstrumentParser {
  public:
    static QVector<Instrument> parse(const QByteArray& csv_data);
};

} // namespace fincept::trading
