#pragma once
// Stand-in: the prices and positions the test sets.
#include "trading/TradingTypes.h"

#include <QHash>
#include <QObject>

#include <functional>

namespace fincept::trading {

class AccountDataStream {
  public:
    QString broker_id() const { return QStringLiteral("fake"); }
    BrokerQuote cached_quote(const QString&) const { return quote; }
    QVector<BrokerPosition> cached_positions() const { return positions; }
    QVector<BrokerHolding> cached_holdings() const { return holdings; }
    BrokerQuote quote;
    QVector<BrokerPosition> positions;
    QVector<BrokerHolding> holdings;
};

class DataStreamManager {
  public:
    static DataStreamManager& instance() {
        static DataStreamManager manager;
        return manager;
    }
    AccountDataStream* stream_for(const QString&) { return &stream; }
    void open_quote_feed(QObject*, const QString& consumer, const QString&, const QString&,
                         std::function<void(const BrokerQuote&)> on_quote, const QString&) {
        feeds.insert(consumer, on_quote);
    }
    void close_quote_feed(const QString& consumer, const QString&) { feeds.remove(consumer); }
    void price(double ltp) {
        stream.quote.ltp = ltp;
        const auto all = feeds; // a feed may close itself
        for (const auto& on_quote : all)
            on_quote(stream.quote);
    }
    AccountDataStream stream;
    QHash<QString, std::function<void(const BrokerQuote&)>> feeds;
};

} // namespace fincept::trading
