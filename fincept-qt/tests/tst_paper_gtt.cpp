// Migration & schema tests for v068_paper_gtt (paper GTT orders table).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

using fincept::Migration;
using fincept::MigrationRunner;

namespace {

const Migration* find_migration(int version) {
    for (const Migration& m : MigrationRunner::all_migrations()) {
        if (m.version == version)
            return &m;
    }
    return nullptr;
}

} // namespace

class TestPaperGttMigration : public QObject {
    Q_OBJECT

  private slots:
    void test_migration_v068_idempotent_and_schema() {
        const Migration* m68 = find_migration(68);
        QVERIFY(m68 != nullptr);
        QCOMPARE(m68->name, QStringLiteral("paper_gtt"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString db_path = dir.filePath(QStringLiteral("gtt_mig.db"));
        const QString conn_name = QStringLiteral("tst_paper_gtt_mig");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn_name);
            db.setDatabaseName(db_path);
            QVERIFY(db.open());
            QVERIFY(m68->apply(db).is_ok());
            QVERIFY(m68->apply(db).is_ok()); // idempotent

            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("PRAGMA table_info(pt_gtt_orders)")));
            QStringList cols;
            while (q.next())
                cols << q.value(1).toString();
            QVERIFY(cols.contains(QStringLiteral("portfolio_id")));
            QVERIFY(cols.contains(QStringLiteral("gtt_type")));
            QVERIFY(cols.contains(QStringLiteral("last_price")));
            QVERIFY(cols.contains(QStringLiteral("triggers_json")));
            QVERIFY(cols.contains(QStringLiteral("triggered_leg_index")));
            QVERIFY(cols.contains(QStringLiteral("triggered_order_id")));

            QVERIFY(q.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'index' "
                                          "AND tbl_name = 'pt_gtt_orders'")));
            QStringList idxs;
            while (q.next())
                idxs << q.value(0).toString();
            QVERIFY(idxs.contains(QStringLiteral("idx_pt_gtt_portfolio_status")));
            QVERIFY(idxs.contains(QStringLiteral("idx_pt_gtt_symbol_active")));
            db.close();
        }
        QSqlDatabase::removeDatabase(conn_name);
    }
};

QTEST_GUILESS_MAIN(TestPaperGttMigration)
#include "tst_paper_gtt.moc"
