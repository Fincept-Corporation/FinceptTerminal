// tst_recovery_store — src/screens/common/RecoveryStore.{h,cpp}: copies of documents with unsaved
// changes. A copy is complete or not offered at all, an older state never replaces a newer one, and
// nothing outside the store's folder can be reached through an id.
//
// Pure Qt Core.

#include "screens/common/RecoveryStore.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace fincept::screens;

class TstRecoveryStore : public QObject {
    Q_OBJECT

  private slots:
    void copies_come_back_newest_first() {
        QTemporaryDir dir;
        const RecoveryStore store(dir.filePath(QStringLiteral("recovery")));
        QVERIFY(store.copies().isEmpty());
        const QDateTime t(QDate(2026, 3, 1), QTime(12, 0), QTimeZone::UTC);
        QVERIFY(store.write({QStringLiteral("a"), QStringLiteral("Untitled"), {}, t}, {{QStringLiteral("edits"), "1"}}));
        QVERIFY(store.write({QStringLiteral("b"), QStringLiteral("plan.xlsx"), QStringLiteral("C:/x/plan.xlsx"), t.addSecs(5)},
                            {{QStringLiteral("edits"), "2"}, {QStringLiteral("original"), QByteArray(3, '\0')}}));
        const auto copies = store.copies();
        QCOMPARE(copies.size(), 2);
        QCOMPARE(copies[0].id, QStringLiteral("b"));
        QCOMPARE(copies[0].path, QStringLiteral("C:/x/plan.xlsx"));
        QCOMPARE(copies[0].saved_at, t.addSecs(5));
        QCOMPARE(store.read(QStringLiteral("b"), QStringLiteral("original")), QByteArray(3, '\0'));
        QVERIFY(store.remove(QStringLiteral("b")));
        QCOMPARE(store.copies().size(), 1);
        QVERIFY(store.read(QStringLiteral("b"), QStringLiteral("edits")).isEmpty());
    }

    void half_a_copy_is_not_offered() {
        QTemporaryDir dir;
        const RecoveryStore store(dir.path());
        QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("x"))));
        QFile f(dir.filePath(QStringLiteral("x/edits")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("1");
        f.close();
        QVERIFY(store.copies().isEmpty());
        RecoveryStore::Copy copy;
        QVERIFY(!store.find(QStringLiteral("x"), &copy));
    }

    void ids_do_not_lead_elsewhere() {
        QTemporaryDir dir;
        QFile outside(dir.filePath(QStringLiteral("info.json")));
        QVERIFY(outside.open(QIODevice::WriteOnly));
        outside.write("{\"saved_at\":\"2026-01-01T00:00:00.000Z\"}");
        outside.close();
        const RecoveryStore store(dir.filePath(QStringLiteral("recovery")));
        RecoveryStore::Copy copy;
        for (const char* id : {"..", ".", "", "../recovery", "a/b", "a\\b", "C:"}) {
            const QString bad = QString::fromLatin1(id);
            QVERIFY2(!store.find(bad, &copy), id);
            QVERIFY2(!store.remove(bad), id);
            QVERIFY2(!store.write({bad, {}, {}, QDateTime::currentDateTimeUtc()}, {}), id);
            QVERIFY2(!store.hold(bad), id);
            QVERIFY(store.read(bad, QStringLiteral("info.json")).isEmpty());
        }
        QVERIFY(outside.exists());
        QVERIFY(store.hold(RecoveryStore::new_id()));
    }

    void one_panel_holds_a_copy() {
        QTemporaryDir dir;
        const RecoveryStore store(dir.path());
        const RecoveryStore other(dir.filePath(QStringLiteral("other")));
        QVERIFY(store.hold(QStringLiteral("a")));
        QVERIFY(!RecoveryStore(dir.path()).hold(QStringLiteral("a")));
        QVERIFY(store.is_held(QStringLiteral("a")));
        QVERIFY(other.hold(QStringLiteral("a")));
        store.let_go(QStringLiteral("a"));
        QVERIFY(store.hold(QStringLiteral("a")));
        store.let_go(QStringLiteral("a"));
        other.let_go(QStringLiteral("a"));
    }

    void an_older_state_never_replaces_a_newer_one() {
        QTemporaryDir dir;
        const RecoveryStore store(dir.path());
        const QString id = RecoveryStore::new_id();
        const QString name = QStringLiteral("edits");
        RecoveryWriter writer(store, id);
        QVERIFY(writer.write(7, QStringLiteral("t"), {}, {{name, "seven"}}));
        QVERIFY(writer.write(5, QStringLiteral("t"), {}, {{name, "five"}}));
        QCOMPARE(store.read(id, name), QByteArray("seven"));
        QVERIFY(writer.write(7, QStringLiteral("renamed"), {}, {{name, "seven again"}}));
        QCOMPARE(store.copies().first().title, QStringLiteral("renamed"));
        writer.remove();
        QVERIFY(!writer.write(9, QStringLiteral("t"), {}, {{name, "nine"}})); // saved meanwhile
        QVERIFY(store.copies().isEmpty());
        QVERIFY(!QDir(dir.filePath(id)).exists());
    }
};

QTEST_APPLESS_MAIN(TstRecoveryStore)
#include "tst_recovery_store.moc"
