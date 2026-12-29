#pragma once
// NetworkMonitor — gives net::NetworkWatch its evidence (what the operating system says, and whether
// anybody on the internet answers us) and tells the DataHub what follows: one reason for whatever
// fails while there is no connection, and a fresh start when it returns. Sockets listen to
// NetworkWatch themselves.

#include "core/net/NetworkWatch.h"

#include <QObject>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;

namespace fincept::services {

class NetworkMonitor : public QObject {
    Q_OBJECT
  public:
    static NetworkMonitor& instance();

    /// Once, on the GUI thread, when the application object exists.
    void start();

    /// "No internet connection since 10:42", for the user; empty while online.
    static QString offline_text();

  private:
    NetworkMonitor();
    void on_tick();
    /// Where the system does not report on its connection: is there a network to be on at all?
    void look_at_interfaces();
    /// Ask servers this terminal lives on anyway. Any answer at all will do.
    void ask_around();

    QNetworkAccessManager* nam_ = nullptr;
    QTimer ticks_;
    bool started_ = false;
    bool system_reports_ = false;
    net::NetworkWatch::Reach interfaces_ = net::NetworkWatch::Reach::Unknown;
    int waiting_for_ = 0; ///< requests of ask_around() still out
    bool answered_ = false;
    int ticks_since_asked_ = 0;
};

} // namespace fincept::services
