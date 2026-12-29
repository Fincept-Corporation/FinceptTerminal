#pragma once
#include "trading/instruments/InstrumentTypes.h"

#include <QByteArray>
#include <QVector>

namespace fincept::trading {

/// Parses Fyers' public instrument lists into Instruments.
///
/// The payload is any number of documents joined by kDocumentSeparator, told apart by their
/// content:
///   - a cash list, a JSON object "NSE:SBIN-EQ" → { fyToken, exSymbol, exInstType, … }. Only
///     the JSON form carries the display name some index feeds go by.
///   - a derivative list, the header-less 21-column CSV form of the same rows, a sixth of
///     the size.
///   - Fyers' feed names of its indices, a JSON object "NSE:NIFTY50-INDEX" → "Nifty 50".
///
/// `brsymbol` has no exchange prefix ("SBIN-EQ"); `broker_token` holds an index's feed name
/// (see websocket/FyersFeedTopic.h) and is empty for everything else.
class FyersInstrumentParser {
  public:
    static constexpr char kDocumentSeparator = '\x1e'; // ASCII record separator

    static QVector<Instrument> parse(const QByteArray& payload);
};

} // namespace fincept::trading
