#pragma once
// TEST STUB — shadows src/core/i18n/LanguageManager.h for tst_notifications_ui: the signal only.

#include <QObject>

namespace fincept::i18n {

class LanguageManager : public QObject {
    Q_OBJECT
  public:
    static LanguageManager& instance() {
        static LanguageManager m;
        return m;
    }

  signals:
    void language_changed(const QString& code);
};

} // namespace fincept::i18n
