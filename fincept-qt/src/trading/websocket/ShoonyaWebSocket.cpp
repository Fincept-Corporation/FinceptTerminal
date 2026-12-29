#include "trading/websocket/ShoonyaWebSocket.h"

namespace fincept::trading {

ShoonyaWebSocket::ShoonyaWebSocket(const QString& user_id, const QString& account_id, const QString& access_token,
                                   QObject* parent, const QString& ws_url)
    // Shoonya uses the NorenWS protocol verbatim — no token transform and no
    // "_API" suffix on uid/actid, so the NorenWebSocket defaults apply.
    : NorenWebSocket(ws_url, user_id, account_id, access_token, parent) {}

FlattradeWebSocket::FlattradeWebSocket(const QString& user_id, const QString& access_token, QObject* parent)
    : ShoonyaWebSocket(user_id, user_id, access_token, parent,
                       QStringLiteral("wss://piconnect.flattrade.in/PiConnectWSAPI/")) {}

} // namespace fincept::trading
