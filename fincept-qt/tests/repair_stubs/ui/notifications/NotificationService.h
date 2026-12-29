#pragma once
// TEST STUB for tst_python_env_repair: keeps the toasts.

#include <QString>
#include <QStringList>

namespace fincept::ui {

class ToastService {
  public:
    enum class Severity { Info, Success, Warning, Error };
    static ToastService& instance() {
        static ToastService s;
        return s;
    }
    void post(Severity, const QString& message, const QString& = {}) { posted << message; }

    QStringList posted;
};

} // namespace fincept::ui
