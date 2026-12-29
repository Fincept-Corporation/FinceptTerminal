#pragma once
// TEST STUB — shadows src/services/file_manager/FileManagerService.h for tst_spreadsheet_screen:
// remembers which files the screen reported.

#include <QJsonArray>
#include <QString>
#include <QStringList>

namespace fincept::services {

class FileManagerService {
  public:
    static FileManagerService& instance() {
        static FileManagerService s;
        return s;
    }
    QJsonArray all_files() const { return files; }
    QString storage_dir() const { return folder; }
    QString import_file(const QString& path, const QString&) {
        imported << path;
        return path;
    }
    QJsonArray files;
    QString folder;
    QStringList imported;
};

} // namespace fincept::services
