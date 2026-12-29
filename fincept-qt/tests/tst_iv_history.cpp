// Migration v073: the ATM IV history per expiry, and the wrong values of the old one removed. The daily option
// figures: how the replies of option_history.py are read, stored and read back.

#include "services/options/OptionDays.h"
#include "storage/repositories/IvHistoryRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

using namespace fincept;

namespace {

const Migration* migration(int version) {
    for (const Migration& m : MigrationRunner::all_migrations())
        if (m.version == version)
            return &m;
    return nullptr;
}

QStringList values(QSqlDatabase& db, const QString& sql) {
    QStringList out;
    QSqlQuery q(db);
    q.exec(sql);
    while (q.next())
        out << q.value(0).toString();
    return out;
}

bool run(QSqlDatabase& db, const QString& sql) {
    QSqlQuery q(db);
    return q.exec(sql);
}

} // namespace

class TestIvHistory : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        register_migration_v028();
        register_migration_v073();
        QVERIFY(migration(28) && migration(73));
    }

    void a_populated_database_keeps_only_the_right_rows() {
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "iv_mem");
            db.setDatabaseName(":memory:");
            QVERIFY(db.open());
            QVERIFY(migration(28)->apply(db).is_ok());
            for (const char* name : {"NIFTY", "BANKNIFTY", "RELIANCE", "SPY", "AAPL"})
                QVERIFY(run(db, QStringLiteral("INSERT INTO iv_history_daily (underlying, date_iso, atm_iv) "
                                               "VALUES ('%1', '2026-12-01', 0.79)")
                                    .arg(QLatin1String(name))));
            for (int i = 0; i < 2; ++i) { // the second run changes nothing
                QVERIFY(migration(73)->apply(db).is_ok());
                QCOMPARE(values(db, "SELECT underlying FROM iv_history_daily ORDER BY underlying"),
                         QStringList({"AAPL", "SPY"}));
            }
            // One row per underlying, expiry and day; the last value of the day stays.
            const QString put =
                "INSERT OR REPLACE INTO iv_history_expiry "
                "(underlying, expiry_iso, date_iso, days_left, atm_iv) VALUES ('NIFTY', '%1', '%2', 7, %3)";
            QVERIFY(run(db, put.arg("2026-12-29", "2026-12-22", "0.12")));
            QVERIFY(run(db, put.arg("2026-12-29", "2026-12-22", "0.13")));
            QVERIFY(run(db, put.arg("2027-01-28", "2026-12-22", "0.15")));
            QCOMPARE(values(db, "SELECT atm_iv FROM iv_history_expiry ORDER BY expiry_iso"),
                     QStringList({"0.13", "0.15"}));
            db.close();
        }
        QSqlDatabase::removeDatabase("iv_mem");
    }

    void a_new_file_is_up_to_date_afterwards() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "iv_file");
            db.setDatabaseName(dir.filePath("iv.db"));
            QVERIFY(db.open());
            MigrationRunner runner(db);
            const auto ran = runner.run();
            QVERIFY2(ran.is_ok(), ran.is_ok() ? "" : ran.error().c_str());
            QCOMPARE(runner.current_version(), 73);
            MigrationRunner again(db);
            const auto seen = again.inspect();
            QVERIFY(seen.is_ok());
            QCOMPARE(int(seen.value().state), int(SchemaState::UpToDate));
            QVERIFY(seen.value().missing.isEmpty());
            db.close();
        }
        QSqlDatabase::removeDatabase("iv_file");
    }

    void whole_sessions_of_an_exchange() {
        using namespace fincept::services::options;
        // 20 and 48 days of 12 % and 15 %, one expiry whose put price fits no volatility, one name without a pair.
        const double rate = 0.067, spot = 25000;
        const auto leg = [&](const char* expiry, double days, double iv, bool broken = false) {
            return QJsonArray{QLatin1String(expiry), 25000.0, pricing::bs_call(spot, 25000, days / 365, rate, iv),
                              broken ? 0.0 : pricing::bs_put(spot, 25000, days / 365, rate, iv)};
        };
        const QJsonObject reply{
            {"ok", true},
            {"exchange", "NSE"},
            {"days",
             QJsonArray{
                 QJsonObject{{"date", "2026-12-25"}, {"names", QJsonArray{}}},
                 QJsonObject{{"date", "2026-12-08"},
                             {"names",
                              QJsonArray{QJsonArray{"NIFTY", spot, 900.0, 800.0, 70.0, 60.0,
                                                    QJsonArray{leg("2026-12-28", 20, 0.12), leg("2027-01-25", 48, 0.15),
                                                               leg("2027-02-23", 77, 0.15, true)}},
                                         QJsonArray{"IDLE", 100.0, 0.0, 0.0, 5.0, 0.0, QJsonArray{}}}}}}}};
        const history::Sessions read = history::read_sessions(reply, rate);
        QCOMPARE(read.sessions, 1); // the 25th was a holiday
        QCOMPARE(read.days.size(), 2);
        const double expected =
            std::sqrt((0.0144 * 20 + (0.0225 * 48 - 0.0144 * 20) * 10 / 28) / 30); // the variance until day 30
        QVERIFY(std::abs(read.days[0].iv - expected) < 1e-6);
        QCOMPARE(read.days[0].put_volume, 800.0);
        QVERIFY(std::isnan(read.days[1].iv) && read.days[1].call_oi == 5.0);
        QCOMPARE(read.by_expiry.size(), 1); // 48 days is no neighbour of what the percentile compares
        QCOMPARE(read.by_expiry[0].expiry_iso, QStringLiteral("2026-12-28"));
        QVERIFY(std::abs(read.by_expiry[0].atm_iv - 0.12) < 1e-6 && read.by_expiry[0].days_left == 20.0);
        QVERIFY(history::read_sessions({}, rate).days.isEmpty());
    }

    void the_year_of_a_us_name() {
        using namespace fincept::services::options;
        const auto reply = QJsonDocument::fromJson(R"({"symbol": "AAPL", "rows": [["2026-12-24", 0.2005, 0.1978],
            ["2026-12-25", 0.2005, 0.1978], ["2026-12-28", 0.21, null], ["2026-12-29", 0, 0.2], ["x", 0.2, 0.2]]})");
        const auto open = [](QDate d) { return d != QDate(2026, 12, 25); };
        const auto days = history::read_us(reply.object(), open);
        QCOMPARE(days.size(), 2);
        QVERIFY(days[0].underlying == QLatin1String("AAPL") && days[0].exchange == QLatin1String("US"));
        QCOMPARE(days[0].hv, 0.1978);
        QVERIFY(days[1].iv == 0.21 && std::isnan(days[1].hv) && std::isnan(days[1].spot));
    }

    void a_published_volatility_index() {
        using namespace fincept::services::options;
        const auto at = [](int day, int hour) {
            return QDateTime(QDate(2026, 12, day), QTime(hour, 0), QTimeZone::UTC).toSecsSinceEpoch();
        };
        // The two series are stamped at different hours; one day has no level of the index, one no volatility.
        const auto days = history::read_gauge({{at(21, 14), 13.5}, {at(22, 14), 14.0}, {at(23, 14), 0.0}},
                                              {{at(21, 4), 25000.0}, {at(23, 4), 25100.0}});
        QCOMPARE(days.size(), 2);
        QVERIFY(days[0].date_iso == QLatin1String("2026-12-21") && days[0].iv == 0.135 && days[0].spot == 25000.0);
        QVERIFY(days[1].iv == 0.14 && std::isnan(days[1].spot));
        QVERIFY(!history::published_volatility("NIFTY").gauge.isEmpty());
        QVERIFY(history::published_volatility("RELIANCE").name.isEmpty());
    }

    void days_still_to_load() {
        using services::options::history::missing_days;
        const auto weekday = [](QDate d) { return d.dayOfWeek() <= 5; };
        const QDate from(2026, 12, 21), to(2026, 12, 28);
        QCOMPARE(missing_days(from, to, {"2026-12-23", "2026-12-24"}, weekday),
                 QVector<QDate>({{2026, 12, 28}, {2026, 12, 25}, {2026, 12, 22}, {2026, 12, 21}}));
        QVERIFY(missing_days(to, from, {}, weekday).isEmpty());
        QVERIFY(missing_days({}, to, {}, weekday).isEmpty());
    }

    void stored_and_read_back() {
        QTemporaryDir dir;
        register_migration_v013(); // Database::open() repairs its search index
        QVERIFY(Database::instance().open(dir.filePath("days.db")).is_ok());
        auto& repo = IvHistoryRepository::instance();
        OptionDay a{"NSE", "NIFTY", "2026-12-23", 25100, 900, 800, 70, 60, 0.11, OptionDay::kUnknown};
        OptionDay b = a, other = a;
        b.date_iso = "2026-12-24";
        other.underlying = "RELIANCE";
        QVERIFY(repo.save_days({b, a, other}, {{"NIFTY", "2026-12-29", "2026-12-24", 5, 0.12}}).is_ok());
        // The same day again, with one figure that was missing and without the rest.
        OptionDay again{"NSE", "NIFTY", "2026-12-24"};
        again.hv = 0.09;
        QVERIFY(repo.save_days({again}).is_ok());
        const auto days = repo.get_days("NSE", "NIFTY", "2026-12-01");
        QVERIFY(days.is_ok());
        QCOMPARE(days.value().size(), 2);
        QCOMPARE(days.value()[0].date_iso, QStringLiteral("2026-12-23"));
        QVERIFY(std::isnan(days.value()[0].hv));
        QVERIFY(days.value()[1].hv == 0.09 && days.value()[1].iv == 0.11 && days.value()[1].put_oi == 60);
        QCOMPARE(repo.get_days("NSE", "NIFTY", "2026-12-24").value().size(), 1);
        QVERIFY(repo.get_days("BSE", "NIFTY", "2026-12-01").value().isEmpty());
        QStringList stored = repo.stored_days("NSE", "2026-12-01").value();
        stored.sort();
        QCOMPARE(stored, QStringList({"2026-12-23", "2026-12-24"}));
        QCOMPARE(repo.get_window("NIFTY", "2026-12-01").value().size(), 1);
        Database::instance().close();
    }
};

QTEST_GUILESS_MAIN(TestIvHistory)
#include "tst_iv_history.moc"
