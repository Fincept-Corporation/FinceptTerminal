#pragma once
// TEST STUB — shadows src/storage/repositories/SettingsRepository.h for tst_dashboard_screen: a map
// in memory whose reads or writes of one key can be made to fail.

#include "core/result/Result.h"

#include <QHash>
#include <QString>

namespace fincept {

class SettingsRepository {
  public:
    static SettingsRepository& instance() {
        static SettingsRepository s;
        return s;
    }
    Result<void> set(const QString& key, const QString& value, const QString& = QStringLiteral("general")) {
        if (key == fail_write)
            return Result<void>::err("the disk is full");
        values.insert(key, value);
        return Result<void>::ok();
    }
    Result<QString> get(const QString& key, const QString& default_val = {}) {
        if (key == fail_read)
            return Result<QString>::err("the database is locked");
        return Result<QString>::ok(values.value(key, default_val));
    }
    Result<void> remove(const QString& key) {
        values.remove(key);
        return Result<void>::ok();
    }

    QHash<QString, QString> values;
    QString fail_read;
    QString fail_write;

  private:
    SettingsRepository() = default;
};

} // namespace fincept
