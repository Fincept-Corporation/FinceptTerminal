#pragma once
#include "trading/websocket/NorenWebSocket.h"

#include <QObject>
#include <QString>

namespace fincept::trading {

/// ShoonyaWebSocket — Noren streaming adapter for Shoonya (Finvasia).
///
/// Shoonya runs the standard NorenWS protocol (see NorenWebSocket): it takes the
/// access token of the login (used verbatim), and uid / actid are the login user
/// id and account id as-is.
///
/// Usage:
///   auto* ws = new ShoonyaWebSocket(user_id, account_id, susertoken, this);
///   connect(ws, &ShoonyaWebSocket::tick_received, this, &MyWidget::on_tick);
///   ws->set_instruments(listings);
///   ws->open();
class ShoonyaWebSocket : public NorenWebSocket {
    Q_OBJECT
  public:
    /// @param user_id     Shoonya login user id (uid)
    /// @param account_id  Shoonya account id (actid)
    /// @param access_token  of the login (sent verbatim)
    ShoonyaWebSocket(const QString& user_id, const QString& account_id, const QString& access_token,
                     QObject* parent = nullptr, const QString& ws_url = QString::fromLatin1(kWsUrl));

  protected:
    bool signs_in_with_access_token() const override { return true; }

  private:
    static constexpr const char* kWsUrl = "wss://api.shoonya.com/NorenWSAPI/";
};

/// The same at Flattrade, where order updates have to be asked for.
class FlattradeWebSocket : public ShoonyaWebSocket {
    Q_OBJECT
  public:
    FlattradeWebSocket(const QString& user_id, const QString& access_token, QObject* parent = nullptr);

  protected:
    bool asks_for_order_updates() const override { return true; }
};

} // namespace fincept::trading
