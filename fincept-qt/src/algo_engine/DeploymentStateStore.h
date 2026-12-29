// src/algo_engine/DeploymentStateStore.h
#pragma once
// The algo_deployment_state table (migration v072): what a deployment needs to go on after a
// restart exactly as it was. Every call uses the calling thread's own database connection.

#include "services/algo_trading/AlgoTradingTypes.h"

#include <QJsonObject>
#include <QString>

namespace fincept::algo {

struct DeploymentStateRow {
    bool found = false;
    QString strategy_json; ///< StrategySnapshot.h; empty = none stored
    bool paused = false;
    QJsonObject state;   ///< DeploymentRunner's saved state; empty = none stored
    qint64 state_ms = 0; ///< when `state` was written
};

namespace deployment_state {

/// `s` for a NOT NULL text column: a null QString is bound as NULL, and the row is refused.
inline QString not_null(const QString& s) {
    return s.isNull() ? QStringLiteral("") : s;
}

DeploymentStateRow load(const QString& deployment_id);

/// The strategy a deployment trades. Leaves its state and the paused flag alone.
bool save_strategy(const QString& deployment_id, const fincept::services::algo::AlgoStrategy& strategy);
bool save_paused(const QString& deployment_id, bool paused);
bool save_state(const QString& deployment_id, const QJsonObject& state);
bool remove(const QString& deployment_id);

} // namespace deployment_state
} // namespace fincept::algo
