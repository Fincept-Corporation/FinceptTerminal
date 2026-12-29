#pragma once
// RequestPace — for brokers that answer only so many questions a second and refuse the rest:
// whoever comes too early waits for its turn. Header-only, Qt Core only.

#include <QDeadlineTimer>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QThread>

#include <algorithm>

namespace fincept::trading {

/// Sleeps until the next question may go out, `gap_ms` after the one before. `whose` names what
/// the broker counts together: a broker's price questions with one API key, say. Worker threads only.
inline void wait_for_turn(const QString& whose, int gap_ms) {
    static QMutex mutex;
    static QHash<QString, qint64> free_from;
    QMutexLocker lock(&mutex);
    const qint64 now = QDeadlineTimer::current().deadline(); // runs on when the clock is set
    qint64& next = free_from[whose];
    const qint64 turn = std::max(now, next);
    next = turn + gap_ms;
    lock.unlock();
    if (turn > now)
        QThread::msleep(static_cast<unsigned long>(turn - now));
}

} // namespace fincept::trading
