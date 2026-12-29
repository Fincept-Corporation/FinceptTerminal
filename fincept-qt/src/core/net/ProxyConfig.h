#pragma once
// ProxyConfig — the way to the internet for everything the terminal does: as this computer does it,
// directly, or through a proxy the user names.
//
// Qt's requests, its WebSockets and the web views ask Qt's application-wide proxy; nobody sets one of
// their own. The programs the terminal starts (Python scripts, uv, MCP servers, command-line agents)
// inherit HTTPS_PROXY, HTTP_PROXY and NO_PROXY. Most of them do not know what the computer itself is set
// to, so that is looked up and handed to them too.
//
// Only an HTTP proxy can be named: several data scripts cannot use SOCKS.
//
// GUI thread. Qt Core + Network only: tests/tst_proxy_config.cpp. The setting itself is kept by
// services/connectivity/ProxyService.

#include <QCoreApplication>
#include <QHash>
#include <QNetworkProxy>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace fincept::net {

struct ProxySettings {
    Q_DECLARE_TR_FUNCTIONS(fincept::net::ProxySettings)
  public:
    enum class Mode { System, None, Manual };
    Mode mode = Mode::System;
    QString host;
    quint16 port = 0;
    QString user;
    QString password;
    /// Reached without the proxy: "intranet.example", ".example.com", "10.0.0.0/8". This computer always is.
    QStringList direct;

    /// "proxy.example.com:8080" as people type it, with or without "http://" and "user:password@". Returns
    /// what is wrong with it; empty when it was taken over.
    QString set_address(const QString& text);
    /// "proxy.example.com:8080"
    QString address() const;

    friend bool operator==(const ProxySettings& a, const ProxySettings& b) {
        return a.mode == b.mode && a.host == b.host && a.port == b.port && a.user == b.user &&
               a.password == b.password && a.direct == b.direct;
    }
};

/// True for this computer and for what `direct` names.
bool goes_direct(const QString& host, const QStringList& direct);
/// Windows' list of exceptions ("10.*;*.corp.example;<local>") in the form above. What has no such form is
/// left out.
QStringList direct_from_windows(const QString& list);
/// Applies `settings` to one QNetworkAccessManager, e.g. to try them. QNetworkAccessManager takes it over.
std::unique_ptr<QNetworkProxyFactory> proxy_factory(const ProxySettings& settings);

class ProxyConfig : public QObject {
    Q_OBJECT
  public:
    static ProxyConfig& instance();
    explicit ProxyConfig(QObject* parent = nullptr);

    /// From now on: every new connection, every program started.
    void apply(const ProxySettings& settings);
    const ProxySettings& settings() const { return settings_; }

    /// Mode::System: "proxy.example.com:8080", what this computer uses for the internet. Empty when it uses
    /// none, or while !known().
    QString system_proxy() const { return system_; }
    bool known() const { return known_; }
    /// Runs `fn` once it is known what programs are to be started with: at once, or when the system has
    /// answered; after kWaitMs at the latest.
    void when_known(QObject* context, std::function<void()> fn);
    static constexpr int kWaitMs = 8'000;
    /// Another network may have another proxy.
    void look_again();

    /// Tests answer for the system. Runs on a worker thread.
    void set_system_query(std::function<QList<QNetworkProxy>()> query) { query_ = std::move(query); }

  signals:
    /// Programs started from now on get another proxy than those that run already.
    void environment_changed();
    void known_changed();

  private:
    void ask_system();
    void settled();
    /// `values` for the variables this class looks after; one that is missing is removed.
    void set_environment(const QHash<QByteArray, QByteArray>& values);

    ProxySettings settings_;
    QHash<QByteArray, QByteArray> inherited_; ///< the variables as the terminal was started with
    bool environment_decides_ = false;        ///< Mode::System, and these variables name a proxy
    std::function<QList<QNetworkProxy>()> query_;
    QString system_;
    bool known_ = true;
    int question_ = 0; ///< answers to older ones do not count
    std::vector<std::pair<QPointer<QObject>, std::function<void()>>> waiting_;
};

} // namespace fincept::net
