#pragma once
// ProxyService — keeps the user's proxy setting (core/net/ProxyConfig applies it) and tries one before it
// is used. Settings network/proxy_*; the password is in SecureStorage. They stay on this computer: another
// one is in another network.
//
// GUI thread.

#include "core/net/ProxyConfig.h"
#include "core/result/Result.h"

#include <QObject>

#include <functional>

class QNetworkAccessManager;

namespace fincept::services {

class ProxyService : public QObject {
    Q_OBJECT
  public:
    static ProxyService& instance();

    /// Reads the setting and applies it. Once, with the database open and before the first request.
    void start();

    /// Stores and applies.
    Result<void> save(const net::ProxySettings& settings);

    /// The password is stored but cannot be read (another Windows user, a restored copy).
    bool password_lost() const { return password_lost_; }

    /// Asks a server on the internet by way of `settings`, which stay as they are. `done` gets a sentence for
    /// the user; it is not called once `context` is gone.
    void test(const net::ProxySettings& settings, QObject* context,
              std::function<void(bool works, const QString& text)> done);

  private:
    ProxyService() = default;

    bool started_ = false;
    bool password_lost_ = false;
};

} // namespace fincept::services
