#pragma once
// TEST STUB for tst_python_runner: the runner only asks for temporary files.

#include <QDir>
#include <QString>

namespace fincept {

class AppPaths {
  public:
    static QString temp_file(const QString& name) {
        return QDir::temp().filePath(QStringLiteral("fincept_tst_python_runner_") + name);
    }
};

} // namespace fincept
