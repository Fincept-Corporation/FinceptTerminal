// src/algo_engine/DeploymentStateStore.cpp
#include "algo_engine/DeploymentStateStore.h"

#include "algo_engine/StrategySnapshot.h"
#include "core/logging/Logger.h"
#include "storage/sqlite/Database.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

namespace fincept::algo::deployment_state {

namespace {

constexpr const char* kDeploymentStateTag = "AlgoEngine";

// One UPSERT per column group, so writing one never resets the others.
bool ds_write(const QString& deployment_id, const char* sql, const QVariantList& values, const char* what) {
    QSqlQuery q(fincept::Database::instance().connection());
    q.prepare(QString::fromLatin1(sql));
    q.addBindValue(deployment_id);
    for (const QVariant& v : values)
        q.addBindValue(v);
    if (q.exec())
        return true;
    // Repeats with every save while the cause lasts: one line per deployment every 5 minutes.
    LOG_ERROR_RL(kDeploymentStateTag, QStringLiteral("deployment_state:") + deployment_id, 300000,
                 logf("Deployment state could not be saved",
                      {{"deployment", deployment_id}, {"part", what}, {"error", q.lastError().text()}}));
    return false;
}

QString ds_text(const QJsonObject& o) {
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

} // namespace

DeploymentStateRow load(const QString& deployment_id) {
    DeploymentStateRow row;
    QSqlQuery q(fincept::Database::instance().connection());
    q.prepare(QStringLiteral("SELECT strategy_json, paused, state_json, updated_at FROM algo_deployment_state "
                             "WHERE deployment_id = ?"));
    q.addBindValue(deployment_id);
    if (!q.exec()) {
        LOG_ERROR(kDeploymentStateTag, logf("Deployment state could not be read",
                                            {{"deployment", deployment_id}, {"error", q.lastError().text()}}));
        return row;
    }
    if (!q.next())
        return row;
    row.found = true;
    row.strategy_json = q.value(0).toString();
    row.paused = q.value(1).toInt() != 0;
    const QString text = q.value(2).toString();
    QJsonParseError err{};
    row.state = QJsonDocument::fromJson(text.toUtf8(), &err).object();
    if (!text.isEmpty() && err.error != QJsonParseError::NoError)
        LOG_ERROR(kDeploymentStateTag,
                  logf("Saved deployment state is not valid JSON",
                       {{"deployment", deployment_id}, {"bytes", text.size()}, {"error", err.errorString()}}));
    row.state_ms = q.value(3).toLongLong();
    return row;
}

bool save_strategy(const QString& deployment_id, const fincept::services::algo::AlgoStrategy& strategy) {
    return ds_write(deployment_id,
                    "INSERT INTO algo_deployment_state (deployment_id, strategy_json) VALUES (?, ?) "
                    "ON CONFLICT(deployment_id) DO UPDATE SET strategy_json = excluded.strategy_json",
                    {ds_text(strategy_to_json(strategy))}, "strategy");
}

bool save_paused(const QString& deployment_id, bool paused) {
    return ds_write(deployment_id,
                    "INSERT INTO algo_deployment_state (deployment_id, paused) VALUES (?, ?) "
                    "ON CONFLICT(deployment_id) DO UPDATE SET paused = excluded.paused",
                    {paused ? 1 : 0}, "paused");
}

bool save_state(const QString& deployment_id, const QJsonObject& state) {
    return ds_write(deployment_id,
                    "INSERT INTO algo_deployment_state (deployment_id, state_json, updated_at) VALUES (?, ?, ?) "
                    "ON CONFLICT(deployment_id) DO UPDATE SET state_json = excluded.state_json, "
                    "updated_at = excluded.updated_at",
                    {ds_text(state), QDateTime::currentMSecsSinceEpoch()}, "state");
}

bool remove(const QString& deployment_id) {
    return ds_write(deployment_id, "DELETE FROM algo_deployment_state WHERE deployment_id = ?", {}, "remove");
}

} // namespace fincept::algo::deployment_state
