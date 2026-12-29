// The trade journal's tables (migration v077) on a temp-file database: nothing is recorded twice, what
// is not known stays unknown, and notes are kept apart from the fills.
#include "storage/repositories/TradeJournalRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace fincept;
using namespace fincept::services::journal;

namespace {

Fill fill(const char* key, const char* account = "a1") {
    Fill f;
    f.account_id = QString::fromLatin1(account);
    f.account_name = QStringLiteral("Zerodha – मेरा");
    f.broker_id = QStringLiteral("zerodha");
    f.key = QString::fromLatin1(key);
    f.fill_id = QStringLiteral("17");
    f.symbol = QStringLiteral("NIFTY29DEC2625000CE");
    f.exchange = QStringLiteral("NFO");
    f.product = QStringLiteral("NRML");
    f.quantity = 75;
    f.price = 101.35;
    f.multiplier = 1;
    f.currency = QStringLiteral("INR");
    f.time_ms = 1'796'000'000'123;
    f.utc_offset_s = 19800;
    f.source = kFromBroker;
    return f;
}

} // namespace

class TstTradeJournalRepo : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        // Opened by a build that does not know the tables: nothing to read, and writing says so.
        QVERIFY(Database::instance().open(path()).is_ok());
        auto& repo = TradeJournalRepository::instance();
        QVERIFY(!repo.available());
        QVERIFY(repo.fills().is_ok() && repo.fills().value().isEmpty());
        QVERIFY(repo.notes().is_ok() && repo.notes().value().isEmpty());
        QVERIFY(repo.add_fills({fill("k")}).is_err());
        QVERIFY(repo.save_note(QStringLiteral("a1"), QStringLiteral("k"), {.setup = QStringLiteral("x")}).is_err());
        Database::instance().close();
        register_migration_v077();
        QVERIFY(Database::instance().open(path()).is_ok());
        QVERIFY(repo.available());
    }
    void cleanupTestCase() { Database::instance().close(); }

    void fills_come_back_as_they_were() {
        auto& repo = TradeJournalRepository::instance();
        Fill sold = fill("k2");
        sold.buy = false;
        sold.paper = true;
        sold.multiplier = 0;
        sold.charges = 41.23;
        sold.time_known = false;
        sold.time_ms -= 86400'000;
        QVERIFY(repo.add_fills({fill("k1"), sold}).is_ok());
        const auto all = repo.fills().value();
        QCOMPARE(all.size(), 2);
        const Fill& s = all[0]; // the older one
        QVERIFY(!s.buy && s.paper && !s.time_known);
        QCOMPARE(s.multiplier, 0.0);
        QCOMPARE(s.charges.value(), 41.23);
        const Fill& b = all[1];
        const Fill expected = fill("k1");
        QVERIFY(b.buy && !b.paper && b.time_known && b.id > 0 && !b.charges);
        QCOMPARE(b.account_name, expected.account_name);
        QCOMPARE(b.broker_id, expected.broker_id);
        QCOMPARE(b.key, expected.key);
        QCOMPARE(b.fill_id, expected.fill_id);
        QVERIFY(b.order_id.isEmpty());
        QCOMPARE(b.symbol, expected.symbol);
        QCOMPARE(b.exchange, expected.exchange);
        QCOMPARE(b.product, expected.product);
        QCOMPARE(b.quantity, expected.quantity);
        QCOMPARE(b.price, expected.price);
        QCOMPARE(b.multiplier, expected.multiplier);
        QCOMPARE(b.currency, expected.currency);
        QCOMPARE(b.time_ms, expected.time_ms);
        QCOMPARE(b.utc_offset_s, expected.utc_offset_s);
        QCOMPARE(b.source, expected.source);
        // Only what came later.
        const qint64 newest = std::max(all[0].id, all[1].id);
        QVERIFY(repo.fills(newest).value().isEmpty());
        QCOMPARE(repo.fills(newest - 1).value().size(), 1);
    }

    void the_same_fill_is_recorded_once() {
        auto& repo = TradeJournalRepository::instance();
        Fill again = fill("k1");
        again.price = 5;
        QVERIFY(repo.add_fills({again, fill("k3"), fill("k1", "a2")}).is_ok());
        const auto all = repo.fills().value();
        QCOMPARE(all.size(), 4); // the other account's has the same key
        for (const Fill& f : all)
            QCOMPARE(f.price, 101.35);
    }

    void contract_sizes_and_removal() {
        auto& repo = TradeJournalRepository::instance();
        QVector<qint64> ids;
        const auto all = repo.fills().value();
        for (const Fill& f : all)
            ids.append(f.id);
        QVERIFY(repo.set_multiplier({ids[0]}, 0.1).is_ok());
        QCOMPARE(repo.fills().value()[0].multiplier, 0.1);
        QVERIFY(repo.set_multiplier({ids[0]}, 0).is_ok());
        QCOMPARE(repo.fills().value()[0].multiplier, 0.0);
        QVERIFY(repo.remove_fills({ids[0], ids[1]}).is_ok());
        QCOMPARE(repo.fills().value().size(), 2);
        QVERIFY(repo.remove_fills({}).is_ok());
        QCOMPARE(repo.fills().value().size(), 2);
    }

    // One bad row: none of the batch is kept.
    void all_or_nothing() {
        auto& repo = TradeJournalRepository::instance();
        const qsizetype before = repo.fills().value().size();
        Fill bad = fill("k11");
        bad.symbol = QString(); // NOT NULL
        QVERIFY(repo.add_fills({fill("k10"), bad}).is_err());
        QCOMPARE(repo.fills().value().size(), before);
        QVERIFY(repo.add_fills({fill("k12")}).is_ok()); // no transaction was left open
    }

    void notes() {
        auto& repo = TradeJournalRepository::instance();
        const QString account = QStringLiteral("a1");
        const QString key = QStringLiteral("20261201B|NFO|17");
        Note n;
        n.setup = QStringLiteral("Opening range");
        n.tags = QStringList{QStringLiteral("news"), QStringLiteral("late-entry")};
        n.stop = 95.5;
        n.rating = 4;
        n.text = QStringLiteral("Waited for the retest.\nSold half too early – 'again'");
        QVERIFY(repo.save_note(account, key, n).is_ok());
        auto all = repo.notes().value();
        QCOMPARE(all.size(), 1);
        QVERIFY(all.value({account, key}) == n);
        n.stop.reset();
        n.target = 120;
        QVERIFY(repo.save_note(account, key, n).is_ok());
        QVERIFY(repo.notes().value().value({account, key}) == n);
        QVERIFY(repo.save_note(account, key, {}).is_ok()); // emptied
        QVERIFY(repo.notes().value().isEmpty());
    }

    void a_second_start_changes_nothing() {
        auto& repo = TradeJournalRepository::instance();
        const qsizetype before = repo.fills().value().size();
        QVERIFY(before > 0);
        Database::instance().close();
        QVERIFY(Database::instance().open(path()).is_ok());
        QCOMPARE(repo.fills().value().size(), before);
    }

  private:
    QString path() const { return dir_.filePath(QStringLiteral("fincept.db")); }
    QTemporaryDir dir_;
};

QTEST_GUILESS_MAIN(TstTradeJournalRepo)
#include "tst_trade_journal_repo.moc"
