#pragma once
// Stand-in: remembers whose orders were to be looked at.
#include <QString>

namespace fincept::trading {

class OrderWatch {
  public:
    static OrderWatch& instance() {
        static OrderWatch watch;
        return watch;
    }
    void watch(const QString& account_id) { watched = account_id; }
    QString watched;
};

} // namespace fincept::trading
