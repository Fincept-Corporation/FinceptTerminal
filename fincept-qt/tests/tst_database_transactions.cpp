// Database transactions on a temp-file database. A COMMIT can fail (here: a foreign key that is
// checked at commit time; in the field: a full disk). Nothing may stay open behind it, or every
// later write of the thread joins the dead transaction and is lost at exit.
#include "storage/sqlite/Database.h"

#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace fincept {
void register_migration_v013(); // any one: a file without a recorded version is not opened again
}

using namespace fincept;

class TstDatabaseTransactions : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();

    void a_write_after_a_failed_commit_is_kept();
    void the_next_transaction_can_begin();
    void rolling_back_after_a_failed_commit_is_fine();
    void a_rollback_still_undoes_the_next_transaction();
    void a_rollback_without_a_transaction_is_still_an_error();
    void a_worker_thread_has_its_own_transaction();

  private:
    static Database& db() { return Database::instance(); }
    static int count(const QString& table) {
        auto r = db().execute(QStringLiteral("SELECT COUNT(*) FROM ") + table);
        return r.is_ok() && r.value().next() ? r.value().value(0).toInt() : -1;
    }
    /// A transaction whose COMMIT is refused: its child has no parent.
    static bool commit_refused() {
        return db().begin_transaction().is_ok() &&
               db().execute(QStringLiteral("INSERT INTO child (id, parent) VALUES (1, 99)")).is_ok() &&
               db().commit().is_err();
    }

    QTemporaryDir dir_;
};

void TstDatabaseTransactions::initTestCase() {
    QVERIFY(dir_.isValid());
    register_migration_v013();
    const auto opened = db().open(dir_.filePath(QStringLiteral("fincept.db")));
    QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());
    QVERIFY(db().exec(QStringLiteral("CREATE TABLE parent (id INTEGER PRIMARY KEY)")).is_ok());
    QVERIFY(db().exec(QStringLiteral("CREATE TABLE child (id INTEGER PRIMARY KEY, parent INTEGER REFERENCES parent(id) "
                                     "DEFERRABLE INITIALLY DEFERRED)"))
                .is_ok());
    QVERIFY(db().exec(QStringLiteral("CREATE TABLE note (text TEXT)")).is_ok());
}

void TstDatabaseTransactions::init() {
    for (const char* table : {"child", "parent", "note"})
        QVERIFY(db().exec(QStringLiteral("DELETE FROM ") + QLatin1String(table)).is_ok());
}

void TstDatabaseTransactions::cleanupTestCase() {
    db().close();
}

void TstDatabaseTransactions::a_write_after_a_failed_commit_is_kept() {
    QVERIFY(commit_refused());
    QCOMPARE(count(QStringLiteral("child")), 0);
    QVERIFY(db().execute(QStringLiteral("INSERT INTO note (text) VALUES ('kept')")).is_ok());
    // Closed as the application closes it, and read again: only what was committed is there.
    const QString path = db().path();
    db().close();
    const auto opened = db().open(path);
    QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());
    QCOMPARE(count(QStringLiteral("note")), 1);
    QCOMPARE(count(QStringLiteral("child")), 0);
}

void TstDatabaseTransactions::the_next_transaction_can_begin() {
    QVERIFY(commit_refused());
    QVERIFY(db().begin_transaction().is_ok());
    QVERIFY(db().execute(QStringLiteral("INSERT INTO parent (id) VALUES (1)")).is_ok());
    QVERIFY(db().commit().is_ok());
    QCOMPARE(count(QStringLiteral("parent")), 1);
}

void TstDatabaseTransactions::rolling_back_after_a_failed_commit_is_fine() {
    QVERIFY(commit_refused());
    QVERIFY(db().rollback().is_ok()); // what careful callers do
    QVERIFY(db().begin_transaction().is_ok());
    QVERIFY(db().commit().is_ok());
}

void TstDatabaseTransactions::a_rollback_still_undoes_the_next_transaction() {
    QVERIFY(commit_refused()); // and the caller does not roll back
    QVERIFY(db().begin_transaction().is_ok());
    QVERIFY(db().execute(QStringLiteral("INSERT INTO note (text) VALUES ('undone')")).is_ok());
    QVERIFY(db().rollback().is_ok());
    QCOMPARE(count(QStringLiteral("note")), 0);
    QVERIFY(db().begin_transaction().is_ok()); // it is really over
    QVERIFY(db().commit().is_ok());
}

void TstDatabaseTransactions::a_rollback_without_a_transaction_is_still_an_error() {
    QVERIFY(db().rollback().is_err());
    QVERIFY(commit_refused());
    QVERIFY(db().rollback().is_ok());
    QVERIFY(db().rollback().is_err());
}

void TstDatabaseTransactions::a_worker_thread_has_its_own_transaction() {
    bool refused = false;
    bool written = false;
    bool begun = false;
    const std::unique_ptr<QThread> worker(QThread::create([&]() {
        refused = commit_refused();
        written = db().execute(QStringLiteral("INSERT INTO note (text) VALUES ('from a worker')")).is_ok();
        begun = db().begin_transaction().is_ok() && db().commit().is_ok();
    }));
    worker->start();
    QVERIFY(worker->wait(30000));
    QVERIFY(refused);
    QVERIFY(written);
    QVERIFY(begun);
    QCOMPARE(count(QStringLiteral("note")), 1); // seen from this thread: it was committed
    QVERIFY(db().rollback().is_err());          // the worker's failure is not this thread's
}

QTEST_GUILESS_MAIN(TstDatabaseTransactions)
#include "tst_database_transactions.moc"
