// src/algo_engine/PublicQuoteFeed.h
#pragma once
// Prices for a paper deployment without a broker: the terminal's public quotes
// (DataHub market:quote:<symbol>), the same ones the built-in paper account trades on. They are
// refreshed about every 30 seconds, and some exchanges deliver them 15 minutes late.
//
// The quotes carry the exchange's own time of the last trade: the candle aggregator builds its
// bars on that clock, so a late feed closes them late and not wrongly.

#include "trading/TradingTypes.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>

namespace fincept::algo {

class PublicQuoteFeed : public QObject {
    Q_OBJECT
  public:
    static PublicQuoteFeed& instance();

    /// Any thread. `cb` runs on `owner`'s thread for every quote, until close() or until the
    /// owner is destroyed. Opening the same consumer again replaces its feed and asks for a
    /// price at once.
    void open(QObject* owner, const QString& consumer_id, const QString& yahoo_symbol,
              std::function<void(const fincept::trading::BrokerQuote&)> cb);
    void close(const QString& consumer_id);

  private:
    PublicQuoteFeed() = default;

    QHash<QString, QObject*> feeds_; // consumer → its hub subscriber. GUI thread.
};

} // namespace fincept::algo
