#include "core/diagnostics/DiagnosticsFacts.h"

#include "auth/AuthManager.h"
#include "core/HealthMonitor.h"
#include "core/config/AppPaths.h"
#include "core/config/EditionIdentity.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "python/PythonSetupManager.h"
#include "services/markets/MarketDataService.h"
#include "services/markets/MarketFallback.h"
#include "storage/LocalBackups.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"
#include "trading/AccountManager.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QMap>
#include <QScreen>
#include <QStorageInfo>
#include <QSysInfo>
#include <QTimeZone>

namespace fincept::diagnostics {

namespace {

struct FactText {
    Q_DECLARE_TR_FUNCTIONS(fincept::diagnostics::Facts)
};

QByteArray fact_lines(const QStringList& lines) {
    return scrubbed((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8(), 4LL * 1024 * 1024, known_names());
}

QString fact_mb(qint64 bytes) {
    return QString::number(double(bytes) / (1024 * 1024), 'f', 1) + QStringLiteral(" MB");
}

File fact_about() {
    auto& db = Database::instance();
    auto& log = Logger::instance();
    QStringList out;
#ifdef NDEBUG
    const char* build = "release";
#else
    const char* build = "debug";
#endif
    out << logf(QStringLiteral("app"),
                {{"version", QCoreApplication::applicationVersion()}, {"build", build}, {"edition", edition::kId}});
    out << logf(QStringLiteral("system"), {{"os", QSysInfo::prettyProductName()},
                                           {"kernel", QSysInfo::kernelVersion()},
                                           {"arch", QSysInfo::currentCpuArchitecture()},
                                           {"qt", qVersion()},
                                           {"platform", QGuiApplication::platformName()}});
    out << logf(QStringLiteral("region"), {{"locale", QLocale::system().name()},
                                           {"time_zone", QString::fromLatin1(QTimeZone::systemTimeZoneId())},
                                           {"now", QDateTime::currentDateTime()
                                                       .toOffsetFromUtc(QDateTime::currentDateTime().offsetFromUtc())
                                                       .toString(Qt::ISODate)}});
    const auto screens = QGuiApplication::screens();
    for (const QScreen* s : screens)
        out << logf(QStringLiteral("screen"),
                    {{"size", QStringLiteral("%1x%2").arg(s->size().width()).arg(s->size().height())},
                     {"scale", s->devicePixelRatio()}});
    // The kind of data folder, never its path.
    const QStorageInfo drive(AppPaths::root());
    out << logf(QStringLiteral("data"), {{"folder", AppPaths::root_override().isEmpty() ? "default" : "custom"},
                                         {"file_system", QString::fromLatin1(drive.fileSystemType())},
                                         {"free", fact_mb(drive.bytesAvailable())}});
    out << logf(QStringLiteral("database"),
                {{"size", fact_mb(QFileInfo(db.path()).size())},
                 {"log_size", fact_mb(QFileInfo(db.path() + QStringLiteral("-wal")).size())},
                 {"version", MigrationRunner::highest_registered_version()},
                 {"version_at_start", db.found_schema_version()},
                 {"sqlite", db.sqlite_version()},
                 {"journal", db.journal_mode()}});
    const auto copies = LocalBackups::list(db.path());
    out << logf(QStringLiteral("backups"),
                {{"count", copies.size()},
                 {"newest", copies.isEmpty() ? QString() : copies.first().made.toString(Qt::ISODate)}});
    const LogStats st = log.stats();
    out << logf(QStringLiteral("logging"), {{"level", Logger::level_name(log.global_level())},
                                            {"override", log.level_overrides()},
                                            {"dropped", st.dropped_lines},
                                            {"lost", st.lost_lines}});
    return {QStringLiteral("about.txt"), FactText::tr("Versions, screens, sizes of the databases"), fact_lines(out)};
}

File fact_health() {
    QStringList out{QStringLiteral("Data health")};
    for (const HealthIssue& i : HealthMonitor::instance().issues())
        out << QStringLiteral("- %1 / %2: %3. %4").arg(i.what, i.state, i.title, i.detail.simplified());
    if (out.size() == 1)
        out << QStringLiteral("- no issues");
    const HealthFacts& f = HealthMonitor::instance().facts();
    out << logf(QStringLiteral("prices"),
                {{"in_use", f.prices}, {"old", f.old_prices}, {"from_other_sources", f.elsewhere_prices}});

    out << QString() << QStringLiteral("Sources that stand in for Yahoo Finance");
    for (const auto& s : services::MarketDataService::instance().fallback().states())
        out << logf(QStringLiteral("- ") + QLatin1String(services::market_source_info(s.id).key),
                    {{"on", s.on}, {"ready", s.ready}, {"asked", s.asked_at.isValid()}, {"said", s.problem}});

    out << QString() << QStringLiteral("Broker accounts");
    for (const auto& a : trading::AccountManager::instance().list_accounts())
        out << logf(QStringLiteral("- ") + a.broker_id, {{"mode", a.trading_mode},
                                                         {"active", a.is_active},
                                                         {"state", trading::connection_state_str(a.state)},
                                                         {"said", a.error_message}});

    // By family: the rest of a topic's name can be a holding or an account.
    struct Family {
        int topics = 0;
        int failing = 0;
        QString reason;
    };
    QMap<QString, Family> families;
    const auto topics = datahub::DataHub::instance().stats();
    for (const auto& t : topics) {
        if (t.subscriber_count == 0)
            continue;
        Family& family = families[t.topic.section(QLatin1Char(':'), 0, 1)];
        ++family.topics;
        if (t.last_error.isEmpty())
            continue;
        ++family.failing;
        family.reason = t.last_error;
    }
    out << QString() << QStringLiteral("Data in use, by kind");
    for (auto it = families.cbegin(); it != families.cend(); ++it)
        out << logf(QStringLiteral("- ") + it.key(),
                    {{"topics", it->topics}, {"failing", it->failing}, {"last_reason", it->reason}});
    return {QStringLiteral("health.txt"), FactText::tr("What works and what does not, right now"), fact_lines(out)};
}

File fact_settings() {
    QStringList out;
    auto r = Database::instance().execute(
        QStringLiteral("SELECT category, key, value FROM settings ORDER BY category, key"));
    if (r.is_err())
        out << QStringLiteral("settings could not be read: ") + QString::fromStdString(r.error());
    else
        while (r.value().next())
            out << QStringLiteral("[%1] %2 = %3")
                       .arg(r.value().value(0).toString(), r.value().value(1).toString(),
                            setting_text(r.value().value(1).toString(), r.value().value(2).toString()));
    return {QStringLiteral("settings.txt"),
            FactText::tr("Your settings. Switches and numbers are shown, anything personal is only counted"),
            fact_lines(out)};
}

File fact_python() {
    auto& setup = python::PythonSetupManager::instance();
    const auto health = setup.health();
    using State = python::EnvironmentHealth::State;
    QStringList out;
    out << logf(QStringLiteral("python"), {{"essentials", setup.is_core_ready()},
                                           {"full_set", setup.is_full_installed()},
                                           {"checked", health.state == State::Works     ? "works"
                                                       : health.state == State::Damaged ? "damaged"
                                                                                        : "not checked"},
                                           {"problem", health.problem.simplified()}});
    const auto environments = QDir(AppPaths::root()).entryInfoList({QStringLiteral("venv-*")}, QDir::Dirs);
    for (const QFileInfo& e : environments) {
        out << QString() << e.fileName();
        QStringList folders{e.absoluteFilePath() + QStringLiteral("/Lib/site-packages")}; // Windows
        const QDir lib(e.absoluteFilePath() + QStringLiteral("/lib"));
        for (const QString& p : lib.entryList({QStringLiteral("python*")}, QDir::Dirs))
            folders << lib.filePath(p + QStringLiteral("/site-packages"));
        for (const QString& folder : std::as_const(folders)) {
            for (QString name : QDir(folder).entryList({QStringLiteral("*.dist-info")}, QDir::Dirs, QDir::Name)) {
                name.chop(10); // ".dist-info"
                out << QStringLiteral("  ") + name.section(QLatin1Char('-'), 0, -2) + QLatin1Char(' ') +
                           name.section(QLatin1Char('-'), -1);
            }
        }
    }
    return {QStringLiteral("python.txt"), FactText::tr("The Python environment and its packages"), fact_lines(out)};
}

} // namespace

QHash<QString, QString> known_names() {
    QHash<QString, QString> out;
    const auto add = [&out](const QString& name, const char* stands_for) {
        if (name.trimmed().size() >= 3)
            out.insert(name.trimmed(), QString::fromLatin1(stands_for));
    };
    add(QSysInfo::machineHostName(), "<computer>");
    add(qEnvironmentVariable("USERNAME"), "<user>");
    add(qEnvironmentVariable("USER"), "<user>");
    const auto& user = auth::AuthManager::instance().session().user_info;
    add(user.username, "<user>");
    add(user.email, "<email>");
    add(user.phone, "<phone>");
    for (const auto& a : trading::AccountManager::instance().list_accounts()) {
        add(a.account_id, "<account>");
        // A name the user has not changed says no more than the broker's.
        if (a.display_name.compare(a.broker_id, Qt::CaseInsensitive) != 0)
            add(a.display_name, "<account>");
    }
    return out;
}

QVector<File> facts() {
    return {fact_about(), fact_health(), fact_settings(), fact_python()};
}

} // namespace fincept::diagnostics
