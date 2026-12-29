#pragma once
// TEST STUB for tst_watchlist_alert_service: records the toasts.

#include "storage/repositories/WatchlistRepository.h" // test_log()

namespace fincept::ui {

class ToastService {
  public:
    enum class Severity { Info, Success, Warning, Error };
    static ToastService& instance() {
        static ToastService s;
        return s;
    }
    void post(Severity, const QString&, const QString& = {}) { test_log() << QStringLiteral("toast"); }
};

} // namespace fincept::ui
