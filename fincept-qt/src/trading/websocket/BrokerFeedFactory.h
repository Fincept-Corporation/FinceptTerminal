#pragma once
#include "trading/TradingTypes.h"

class QObject;

namespace fincept::trading {

class BrokerWebSocketBase;

/// The live price feed of a broker account, not opened yet. Null when the broker has none, or
/// when the account is not signed in to it (`signed_out`, if given, tells the two apart).
BrokerWebSocketBase* make_broker_feed(const QString& broker_id, const BrokerCredentials& creds, QObject* parent,
                                      bool* signed_out = nullptr);

} // namespace fincept::trading
