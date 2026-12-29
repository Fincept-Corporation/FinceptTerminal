// tst_safe_file_write — src/screens/excel/SafeFileWrite.{h,cpp}: replacing a document must either
// succeed completely or leave the old one untouched, and never leave anything else behind.
//
// Pure Qt Core.

#include "screens/excel/SafeFileWrite.h"

#include <QtTest/QtTest>

using namespace fincept::screens;

class TstSafeFileWrite : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;

    QString path(const char* name) const { return dir_.filePath(QString::fromLatin1(name)); }

    static bool put(const QString& path, const QByteArray& bytes) {
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
    }
    static QByteArray get(const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("missing");
    }
    int files() const { return static_cast<int>(QDir(dir_.path()).entryList(QDir::Files | QDir::Hidden).size()); }

  private slots:
    void init() {
        QDir d(dir_.path());
        for (const QString& f : d.entryList(QDir::Files | QDir::Hidden)) {
            QFile::setPermissions(d.filePath(f), QFile::ReadOwner | QFile::WriteOwner);
            QVERIFY(d.remove(f));
        }
    }

    void creates_and_replaces() {
        const QByteArray big(3'000'000, 'x');
        QCOMPARE(write_file_safely(path("new.bin"), big), SafeWriteResult::Ok);
        QCOMPARE(get(path("new.bin")), big);
        QCOMPARE(write_file_safely(path("new.bin"), "short"), SafeWriteResult::Ok);
        QCOMPARE(get(path("new.bin")), QByteArray("short"));
        QCOMPARE(write_file_safely(path("new.bin"), QByteArray()), SafeWriteResult::Ok);
        QCOMPARE(get(path("new.bin")), QByteArray());
        QCOMPARE(files(), 1);
    }

    void a_missing_folder_is_reported() {
        QCOMPARE(write_file_safely(path("gone/x.csv"), "1"), SafeWriteResult::NoFolder);
        QCOMPARE(write_file_safely(dir_.path(), "1"), SafeWriteResult::Failed);
        QCOMPARE(files(), 0);
    }

    void a_read_only_document_is_not_replaced() {
        QVERIFY(put(path("locked.csv"), "old"));
        QVERIFY(QFile::setPermissions(path("locked.csv"), QFile::ReadOwner | QFile::ReadUser));
        if (QFileInfo(path("locked.csv")).isWritable())
            QSKIP("running as a user who may write anything");
        QCOMPARE(write_file_safely(path("locked.csv"), "new"), SafeWriteResult::ReadOnly);
        QCOMPARE(get(path("locked.csv")), QByteArray("old"));
        QCOMPARE(files(), 1);
    }

    void permissions_stay() {
        QVERIFY(put(path("mine.csv"), "old"));
        QVERIFY(QFile::setPermissions(path("mine.csv"), QFile::ReadOwner | QFile::WriteOwner));
        const QFile::Permissions before = QFile::permissions(path("mine.csv"));
        QCOMPARE(write_file_safely(path("mine.csv"), "new"), SafeWriteResult::Ok);
        QCOMPARE(QFile::permissions(path("mine.csv")), before);
    }

#ifdef Q_OS_WIN
    void a_document_another_program_holds_is_left_alone() {
        QVERIFY(put(path("open.xlsx"), "old"));
        QFile other(path("open.xlsx"));
        QVERIFY(other.open(QIODevice::ReadOnly)); // Qt does not allow others to replace an open file
        QString detail;
        QCOMPARE(write_file_safely(path("open.xlsx"), "new", {}, &detail), SafeWriteResult::InUse);
        QVERIFY(!detail.isEmpty());
        other.close();
        QCOMPARE(get(path("open.xlsx")), QByteArray("old"));
        QCOMPARE(files(), 1);
        QCOMPARE(write_file_safely(path("open.xlsx"), "new"), SafeWriteResult::Ok);
    }

    void the_mark_of_a_download_stays() {
        const QByteArray mark = "[ZoneTransfer]\r\nZoneId=3\r\n";
        QVERIFY(put(path("web.xlsm"), "old"));
        if (!put(path("web.xlsm:Zone.Identifier"), mark))
            QSKIP("this disk has no extra file streams");
        QCOMPARE(write_file_safely(path("web.xlsm"), "new"), SafeWriteResult::Ok);
        QCOMPARE(get(path("web.xlsm")), QByteArray("new"));
        QCOMPARE(get(path("web.xlsm:Zone.Identifier")), mark);
        QCOMPARE(write_file_safely(path("copy.xlsm"), "new", path("web.xlsm")), SafeWriteResult::Ok);
        QCOMPARE(get(path("copy.xlsm:Zone.Identifier")), mark);
        // A copy of something that was not downloaded has no such mark.
        QCOMPARE(write_file_safely(path("plain.xlsx"), "1"), SafeWriteResult::Ok);
        QCOMPARE(write_file_safely(path("copy2.xlsx"), "1", path("plain.xlsx")), SafeWriteResult::Ok);
        QCOMPARE(get(path("copy2.xlsx:Zone.Identifier")), QByteArray("missing"));
    }
#else
    void a_link_stays_a_link() {
        QVERIFY(put(path("real.csv"), "old"));
        QVERIFY(QFile::link(path("real.csv"), path("link.csv")));
        QCOMPARE(write_file_safely(path("link.csv"), "new"), SafeWriteResult::Ok);
        QVERIFY(QFileInfo(path("link.csv")).isSymLink());
        QCOMPARE(get(path("real.csv")), QByteArray("new"));
    }
#endif
};

QTEST_APPLESS_MAIN(TstSafeFileWrite)
#include "tst_safe_file_write.moc"
