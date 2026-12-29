#pragma once
// StrategyTicket — a strategy that is to be traded in one go, and what the confirmation says about it. Filled by
// the tab that has the legs, used by StrategyOrderFlow and OrderConfirmDialog.

#include "services/options/StrategyOrders.h"

#include <QDateTime>
#include <QString>
#include <QVector>

#include <functional>
#include <limits>

namespace fincept::screens::fno {

struct StrategyTicket {
    QString name;      ///< "Bull Call Spread"
    QString subtitle;  ///< underlying, expiry, spot
    QString broker_id; ///< whose chain the legs are from: one of this broker's accounts trades them
    QString currency;
    QVector<fincept::services::options::StrategyOrderLeg> legs;
    int switched_off = 0;                                         ///< legs of the strategy that are not traded
    double max_profit = std::numeric_limits<double>::quiet_NaN(); ///< NaN = not known, infinite = unlimited
    double max_loss = std::numeric_limits<double>::quiet_NaN();
    QDateTime prices_at;

    /// Brings the legs' prices up to date, for the moment after the confirmation. Returns why the legs can no
    /// longer be traded, or nothing.
    std::function<QString(QVector<fincept::services::options::StrategyOrderLeg>& legs)> reprice;
};

} // namespace fincept::screens::fno
