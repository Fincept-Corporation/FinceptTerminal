#pragma once
// NetworkWatch — is this computer online, and has it just come back?
//
// Two kinds of evidence make "offline": the operating system says there is no internet, and our own
// requests get no answer. Either alone is not enough. Windows reports "no internet" in company
// networks where everything works, and a silent server says nothing about the connection.
//
// back() is the moment to try again: after an outage, and after the computer slept, when every
// connection from before may be dead without knowing it.
//
// Holds the state and decides; services/connectivity/NetworkMonitor feeds it. Lives on the GUI
// thread, as do the setters; offline(), offline_since_ms(), returns() and heard() are for any. Qt
// Core only: tests/tst_network_watch.cpp.

#include <QObject>

#include <atomic>
#include <functional>

namespace fincept::net {

class NetworkWatch : public QObject {
    Q_OBJECT
  public:
    static NetworkWatch& instance();
    explicit NetworkWatch(QObject* parent = nullptr);

    bool offline() const { return offline_since_ms_.load() > 0; }
    /// When the connection was lost, epoch ms; 0 while online.
    qint64 offline_since_ms() const { return offline_since_ms_.load(); }
    /// How often back() was told so far, for threads without an event loop: when it has changed since
    /// a connection was made, that connection may be dead.
    int returns() const { return returns_.load(); }

    // ── Evidence ──
    /// What the operating system says.
    enum class Reach {
        Unknown, ///< nothing
        None,
        Limited, ///< a network, but no internet as far as it can tell
        Full,
    };
    void set_reach(Reach reach);
    /// The system reports no full connection. Requests of our own have to show, again and again,
    /// whether that is so.
    bool in_doubt() const { return in_doubt_; }
    /// The outcome of such a request.
    void set_answered(bool answered);
    /// An open connection to a server elsewhere is alive. Any thread; cheap.
    void heard();

    /// The way to the internet is another one now, e.g. a proxy was chosen: what waits tries again.
    void route_changed();

    /// To be called every kTickMs. A much longer pause means that the computer slept.
    void tick();
    static constexpr int kTickMs = 10'000;

    /// Tests set the clock (epoch ms).
    void set_clock(std::function<qint64()> now) { now_ = std::move(now); }

  signals:
    void offline_changed(bool offline);
    /// Ask somebody on the internet, and report with set_answered().
    void check_needed();
    void back(bool after_sleep);

  private:
    void online_again();
    void tell_back(bool after_sleep);

    std::function<qint64()> now_;
    std::atomic<qint64> offline_since_ms_{0};
    std::atomic<qint64> last_heard_ms_{0};
    std::atomic<int> returns_{0};
    bool in_doubt_ = false;
    qint64 lost_since_ms_ = 0; ///< no sign of a connection since then; 0 = there is one
    qint64 last_tick_ms_ = 0;
};

} // namespace fincept::net
