#include "trading/websocket/BrokerFeedFactory.h"

#include "trading/brokers/alpaca/AlpacaWebSocket.h"
#include "trading/websocket/AliceBlueWebSocket.h"
#include "trading/websocket/AngelOneWebSocket.h"
#include "trading/websocket/DhanWebSocket.h"
#include "trading/websocket/FivePaisaWebSocket.h"
#include "trading/websocket/FyersWebSocket.h"
#include "trading/websocket/IIFLWebSocket.h"
#include "trading/websocket/IciciDirectWebSocket.h"
#include "trading/websocket/KotakWebSocket.h"
#include "trading/websocket/MotilalPoller.h"
#include "trading/websocket/ShoonyaWebSocket.h"
#include "trading/websocket/UpstoxWebSocket.h"
#include "trading/websocket/ZerodhaWebSocket.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <functional>

namespace fincept::trading {
namespace {

struct FeedEntry {
    // What this feed signs in with. An empty one means the account is not signed in.
    std::function<QStringList(const BrokerCredentials&)> login;
    std::function<BrokerWebSocketBase*(const QStringList& login, const BrokerCredentials&, QObject* parent)> make;
};

const QHash<QString, FeedEntry>& feed_table() {
    const auto packed = [](const QString& value) { return value.split(QStringLiteral(":::")); };
    static const QHash<QString, FeedEntry> table{
        {"zerodha",
         {[](const BrokerCredentials& c) { return QStringList{c.api_key, c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new ZerodhaWebSocket(l[0], l[1], p);
          }}},
        {"fyers",
         {[](const BrokerCredentials& c) { return QStringList{c.api_key, c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new FyersWebSocket(l[0], l[1], p);
          }}},
        {"alpaca",
         {[](const BrokerCredentials& c) { return QStringList{c.api_key, c.api_secret}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new AlpacaWebSocket(l[0], l[1], p);
          }}},
        {"angelone",
         {[](const BrokerCredentials& c) {
              const QJsonObject extra = QJsonDocument::fromJson(c.additional_data.toUtf8()).object();
              return QStringList{c.api_key, extra.value("client_code").toString(), c.access_token,
                                 extra.value("feed_token").toString()};
          },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new AngelOneWebSocket(l[0], l[1], l[2], l[3], p);
          }}},
        {"upstox",
         {[](const BrokerCredentials& c) { return QStringList{c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) { return new UpstoxWebSocket(l[0], p); }}},
        {"dhan",
         {[](const BrokerCredentials& c) { return QStringList{c.access_token, c.api_key}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) { return new DhanWebSocket(l[0], l[1], p); }}},
        // access_token = "session token:::session id:::server:::access token:::data centre"
        {"kotak",
         {[packed](const BrokerCredentials& c) {
              const QStringList parts = packed(c.access_token);
              return QStringList{c.user_id, parts.value(0), parts.value(1), parts.value(2)};
          },
          [](const QStringList& l, const BrokerCredentials& c, QObject* p) {
              const QJsonObject extra = QJsonDocument::fromJson(c.additional_data.toUtf8()).object();
              return new KotakWebSocket({l[0], l[1], l[2], l[3], extra.value("feed_url").toString()}, p);
          }}},
        // access_token = "trade_token:::feed_token", or the one token for both
        {"iifl",
         {[packed](const BrokerCredentials& c) { return QStringList{packed(c.access_token).last(), c.user_id}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) { return new IIFLWebSocket(l[0], l[1], p); }}},
        // api_key = "app_key:::user_id:::client_code"
        {"fivepaisa",
         {[packed](const BrokerCredentials& c) {
              const QString client_code = packed(c.api_key).value(2);
              return QStringList{c.access_token, client_code.isEmpty() ? c.user_id : client_code};
          },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new FivePaisaWebSocket(l[0], l[1], p);
          }}},
        {"aliceblue",
         {[](const BrokerCredentials& c) { return QStringList{c.user_id, c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new AliceBlueWebSocket(l[0], l[1], p);
          }}},
        {"shoonya",
         {[](const BrokerCredentials& c) { return QStringList{c.user_id, c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new ShoonyaWebSocket(l[0], l[0], l[1], p);
          }}},
        {"flattrade",
         {[](const BrokerCredentials& c) { return QStringList{c.user_id, c.access_token}; },
          [](const QStringList& l, const BrokerCredentials&, QObject* p) {
              return new FlattradeWebSocket(l[0], l[1], p);
          }}},
        {"motilal",
         {[](const BrokerCredentials& c) { return QStringList{c.api_key, c.access_token}; },
          [](const QStringList&, const BrokerCredentials& c, QObject* p) { return new MotilalPoller(c, p); }}},
        // access_token = base64("user_id:session_key")
        {"icicidirect",
         {[](const BrokerCredentials& c) { return QStringList{c.access_token}; },
          [](const QStringList& l, const BrokerCredentials& c, QObject* p) {
              return new IciciDirectWebSocket(l[0], c.user_id, p);
          }}},
    };
    return table;
}

} // namespace

BrokerWebSocketBase* make_broker_feed(const QString& broker_id, const BrokerCredentials& creds, QObject* parent,
                                      bool* signed_out) {
    const auto entry = feed_table().constFind(broker_id);
    if (entry == feed_table().constEnd())
        return nullptr;
    const QStringList login = entry->login(creds);
    if (std::any_of(login.cbegin(), login.cend(), [](const QString& part) { return part.isEmpty(); })) {
        if (signed_out)
            *signed_out = true;
        return nullptr;
    }
    return entry->make(login, creds, parent);
}

} // namespace fincept::trading
