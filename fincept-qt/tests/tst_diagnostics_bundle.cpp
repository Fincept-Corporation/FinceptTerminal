// src/core/diagnostics/DiagnosticsBundle — a support file must help and must not give anything away.

#include "core/diagnostics/DiagnosticsBundle.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

namespace diag = fincept::diagnostics;

namespace {

void write(const QString& path, const QByteArray& content) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(content);
}

} // namespace

class TstDiagnosticsBundle : public QObject {
    Q_OBJECT
  private slots:

    void harmless_settings_are_shown_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("value");
        QTest::addColumn<bool>("shown");
        QTest::newRow("switch") << "general.auto_start" << "true" << true;
        QTest::newRow("number") << "general.font_size" << "14" << true;
        QTest::newRow("decimal") << "chart.opacity" << "0.85" << true;
        QTest::newRow("version") << "updates.skipped" << "4.5.2" << true;
        QTest::newRow("network address") << "server.bind" << "192.168.1.10" << false;
        QTest::newRow("word") << "appearance.theme" << "Obsidian Dark" << true;
        QTest::newRow("list") << "market/fallback_sources" << "broker,finnhub,-tiingo" << true;
        QTest::newRow("secret by its key") << "telegram.bot_token" << "plain" << false;
        QTest::newRow("switch about a secret") << "llm.has_api_key" << "1" << true;
        QTest::newRow("secret by its looks") << "legacy.thing" << "sk-live-4242abcd" << false;
        QTest::newRow("long number") << "alerts.target" << "919876543210" << false;
        QTest::newRow("a person") << "profile.display_name" << "Asha Rao" << false;
        QTest::newRow("a place") << "general.city" << "Pune" << false;
        QTest::newRow("an address") << "smtp.from" << "asha@example.com" << false;
        QTest::newRow("a path") << "files.last" << "C:/Users/asha/Desktop" << false;
        QTest::newRow("json") << "dash.layout" << "{\"a\":1}" << false;
        QTest::newRow("proxy") << "net.proxy" << "corp" << false;
        QTest::newRow("a code") << "security.pin_backup" << "4711" << false;
        QTest::newRow("holdings") << "watchlist.default" << "TCS" << false;
    }
    void harmless_settings_are_shown() {
        QFETCH(QString, key);
        QFETCH(QString, value);
        QFETCH(bool, shown);
        const QString text = diag::setting_text(key, value);
        QCOMPARE(text == value, shown);
        QVERIFY(shown || !text.contains(value));
        QVERIFY(!text.isEmpty());
        QCOMPARE(diag::setting_text(key, {}), QStringLiteral("(empty)"));
    }

    void nothing_secret_is_in_the_archive() {
        QTemporaryDir dir;
        const QString logs = dir.filePath(QStringLiteral("logs"));
        const QString crashes = dir.filePath(QStringLiteral("crashdumps"));
        QVERIFY(QDir().mkpath(logs) && QDir().mkpath(crashes));
        const QByteArray secrets = "[INFO] [Net] GET https://api.broker.com/orders?api_key=KITESECRET99&x=1 failed\n"
                                   "[INFO] [Net] Authorization: Bearer abcdef123456789\n"
                                   "[WARN] [Mail] bounced for asha.rao@example.com\n"
                                   "[INFO] [DB] opened C:\\Users\\asha\\AppData\\Local\\x.db\n"
                                   "[INFO] [Broker] session for Asha's Zerodha (AB1234) password=hunter2\n"
                                   "[INFO] [Auth] token eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0In0.c2lnbmF0dXJl\n"
                                   "[INFO] [MarketData] quotes OK in 812ms: 40/40\n";
        write(logs + QStringLiteral("/fincept.log"), secrets);
        write(logs + QStringLiteral("/fincept.log.prev"), secrets);
        write(logs + QStringLiteral("/audit.log"), "ORDER sold everything");
        write(crashes + QStringLiteral("/crash_20261228_162932.txt"),
              "what=Access violation\nwhere=Qt6Core.dll+0x16AE\n");
        write(crashes + QStringLiteral("/crash_20261228_162932_1.dmp"), "memory with hunter2");

        const auto files = diag::read_files(logs, crashes,
                                            {{QStringLiteral("Asha's Zerodha"), QStringLiteral("<account>")},
                                             {QStringLiteral("AB1234"), QStringLiteral("<account>")}});
        QStringList names;
        QByteArray all;
        for (const auto& f : files) {
            names << f.name;
            all += f.content;
            QVERIFY(!f.about.isEmpty());
        }
        names.sort();
        QCOMPARE(names, (QStringList{QStringLiteral("crashes/crash_20261228_162932.txt"),
                                     QStringLiteral("logs/fincept.log"), QStringLiteral("logs/fincept.log.prev")}));
        for (const char* gone :
             {"KITESECRET99", "abcdef123456789", "asha", "Asha", "hunter2", "eyJ", "AB1234", "sold everything"})
            QVERIFY2(!all.contains(gone), gone);
        // And it still helps.
        for (const char* kept : {"quotes OK in 812ms: 40/40", "Qt6Core.dll+0x16AE", "[Broker] session for <account>"})
            QVERIFY2(all.contains(kept), kept);

        const QString zip = dir.filePath(QStringLiteral("report.zip"));
        QVERIFY(diag::save(zip, files).is_ok());
        QFile f(zip);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray bytes = f.readAll();
        QVERIFY(bytes.startsWith("PK"));
        QVERIFY(bytes.contains("logs/fincept.log") && bytes.contains("crashes/crash_20261228_162932.txt"));
        QVERIFY(diag::save(dir.filePath(QStringLiteral("no/such/folder/report.zip")), files).is_err());
    }

    void only_the_end_of_a_long_log_is_taken() {
        QByteArray text;
        for (int i = 0; i < 5000; ++i)
            text += "line " + QByteArray::number(i) + "\n";
        const QByteArray end = diag::scrubbed(text, 1000);
        QVERIFY(end.size() < 1100);
        QVERIFY(end.startsWith("(the beginning is left out)\nline "));
        QVERIFY(end.endsWith("line 4999\n"));
        QCOMPARE(diag::scrubbed("short\n", 1000), QByteArray("short\n"));
        QVERIFY(diag::read_files(QStringLiteral("/no/such/folder"), QStringLiteral("/none")).isEmpty());
    }
};

QTEST_APPLESS_MAIN(TstDiagnosticsBundle)
#include "tst_diagnostics_bundle.moc"
