#pragma once
// For tst_python_runner: the user's market adds nothing to a script's environment. The real one is tested
// by tst_market_profile.
#include <QPair>
#include <QString>
#include <QVector>

namespace fincept::core::market {
inline QVector<QPair<QString, QString>> home_market_environment() {
    return {};
}
} // namespace fincept::core::market
