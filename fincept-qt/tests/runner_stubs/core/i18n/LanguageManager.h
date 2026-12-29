#pragma once
// For tst_python_runner: the language a script is told about, without the translations.
#include <QString>

namespace fincept::i18n {
class LanguageManager {
  public:
    static LanguageManager& instance() {
        static LanguageManager manager;
        return manager;
    }
    QString current_language() const { return QStringLiteral("en"); }
};
} // namespace fincept::i18n
