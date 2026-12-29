// v072_algo_deployment_state - what a running algo deployment needs to go on after a
// restart exactly as it was, one row per deployment:
//
//   strategy_json  the strategy it was started with (algo_engine/StrategySnapshot.h): a
//                  later edit of the strategy does not change a deployment that runs
//   paused         1 = paused by the user; it starts paused again
//   state_json     position with its fees and best price, risk state, orders in flight and
//                  the last daily bar evaluated (DeploymentRunner::save_state)
//   updated_at     epoch ms of the last write of state_json
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: one CREATE TABLE IF NOT EXISTS, nothing
// existing is altered. A deployment without a row gets one the next time it starts.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp, listed in
// LegacyRootAdoption.cpp register_known_migrations() (kKnownHighestMigration).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v072();

namespace {

Result<void> apply_v072(QSqlDatabase& db) {
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS algo_deployment_state ("
                               "  deployment_id TEXT PRIMARY KEY,"
                               "  strategy_json TEXT NOT NULL DEFAULT '',"
                               "  paused        INTEGER NOT NULL DEFAULT 0,"
                               "  state_json    TEXT NOT NULL DEFAULT '',"
                               "  updated_at    INTEGER NOT NULL DEFAULT 0"
                               ")")))
        return Result<void>::err(
            QStringLiteral("v072: algo_deployment_state - %1").arg(q.lastError().text()).toStdString());
    return Result<void>::ok();
}

} // anonymous namespace

void register_migration_v072() {
    static bool done = false;
    if (done)
        return;
    done = true;
    MigrationRunner::register_migration({72, "algo_deployment_state", apply_v072});
}

} // namespace fincept
