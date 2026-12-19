#pragma once

#include "core/logging/Logger.h"

#include <QCoreApplication>
#include <QString>
#include <QThread>

namespace fincept::debug {

/// Asserts in debug builds that a blocking waitFor*() call is not executed on the
/// Qt main/GUI thread. In release builds it logs a rate-limited warning instead
/// of aborting.
inline void assert_not_main_thread(const char* call_site) {
    auto* app = QCoreApplication::instance();
    if (!app)
        return;
    if (QThread::currentThread() != app->thread())
        return;

    const QString site = QString::fromUtf8(call_site ? call_site : "waitFor*");
    LOG_WARN_RL("BlockingGuard", QStringLiteral("main_thread|") + site, 5000,
                QStringLiteral("Blocking call on main thread at %1").arg(site));
#if !defined(QT_NO_DEBUG)
    Q_ASSERT_X(false, "BlockingGuard", qPrintable(QStringLiteral("Blocking call on main thread: %1").arg(site)));
#endif
}

} // namespace fincept::debug
