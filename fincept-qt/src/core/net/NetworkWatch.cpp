#include "core/net/NetworkWatch.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>

#include <utility>

namespace fincept::net {

namespace {

/// A shorter interruption leaves connections alive.
constexpr qint64 netw_kHiccupMs = 2'000;
/// How long the last sign of life from an open connection counts. They are looked at every 15 s.
constexpr qint64 netw_kHeardMs = 20'000;
/// A tick this late: the computer slept. Taking a blocked GUI thread for that does no harm.
constexpr qint64 netw_kSleptMs = 60'000;

} // namespace

NetworkWatch& NetworkWatch::instance() {
    // Never destroyed: sockets on other threads may still ask while statics go away.
    static NetworkWatch* const watch = []() {
        auto* w = new NetworkWatch;
        if (auto* app = QCoreApplication::instance())
            w->moveToThread(app->thread()); // whoever asks first may be on another
        return w;
    }();
    return *watch;
}

NetworkWatch::NetworkWatch(QObject* parent)
    : QObject(parent), now_([]() { return QDateTime::currentMSecsSinceEpoch(); }) {}

void NetworkWatch::set_reach(Reach reach) {
    in_doubt_ = reach == Reach::None || reach == Reach::Limited;
    if (!in_doubt_) {
        online_again();
        return;
    }
    if (lost_since_ms_ == 0)
        lost_since_ms_ = now_();
    if (!offline())
        emit check_needed();
}

void NetworkWatch::set_answered(bool answered) {
    if (answered) {
        if (offline())
            online_again();
        lost_since_ms_ = 0;
        return;
    }
    if (!in_doubt_ || offline())
        return; // the system sees a connection: then it is the server
    const qint64 now = now_();
    const qint64 heard = last_heard_ms_.load();
    if (heard > lost_since_ms_ && now - heard < netw_kHeardMs) {
        lost_since_ms_ = 0;
        return;
    }
    if (lost_since_ms_ == 0)
        lost_since_ms_ = now;
    offline_since_ms_.store(lost_since_ms_);
    emit offline_changed(true);
}

void NetworkWatch::heard() {
    last_heard_ms_.store(now_());
    if (offline())
        QMetaObject::invokeMethod(this, [this]() { set_answered(true); }, Qt::QueuedConnection);
}

void NetworkWatch::online_again() {
    const bool was_offline = offline();
    const bool interrupted = lost_since_ms_ > 0 && now_() - lost_since_ms_ >= netw_kHiccupMs;
    lost_since_ms_ = 0;
    offline_since_ms_.store(0);
    if (was_offline)
        emit offline_changed(false);
    if (was_offline || interrupted)
        tell_back(false);
}

void NetworkWatch::tell_back(bool after_sleep) {
    returns_.fetch_add(1);
    emit back(after_sleep);
}

void NetworkWatch::route_changed() {
    if (offline())
        emit check_needed(); // back() follows when the new way works
    else
        tell_back(false);
}

void NetworkWatch::tick() {
    const qint64 now = now_();
    const qint64 last = std::exchange(last_tick_ms_, now);
    if (last > 0 && now - last > kTickMs + netw_kSleptMs)
        tell_back(true);
}

} // namespace fincept::net
