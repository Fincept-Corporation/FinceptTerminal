#pragma once
// TEST STUB — shadows src/core/config/AppPaths.h for tst_spreadsheet_screen: a folder the test chooses.

#include <QString>

namespace fincept {

struct AppPaths {
    static QString& folder() {
        static QString f;
        return f;
    }
    static QString data() { return folder(); }
};

} // namespace fincept
