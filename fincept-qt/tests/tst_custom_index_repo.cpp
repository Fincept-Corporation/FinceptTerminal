// CustomIndexRepository::get_values — the most recent N levels, oldest first —
// on a temp-file database through the real storage layer (Database + migration
// v011). The defect this guards: "ORDER BY date ASC LIMIT 365" returned the
// OLDEST 365 levels, so an index older than a year showed its first year forever.
// And src/services/portfolio/PortfolioIndexLevel.h: the level of an index by its
// method, in several currencies and over splits.
#include "services/portfolio/PortfolioIndexLevel.h"
#include "storage/repositories/CustomIndexRepository.h"
#include "storage/sqlite/Database.h"

#include <QDate>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>

namespace fincept {
void register_migration_v011();
}

using namespace fincept;

class TestCustomIndexRepo : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        register_migration_v011();
        const auto opened = Database::instance().open(dir_.filePath(QStringLiteral("fincept.db")));
        QVERIFY2(opened.is_ok(), opened.is_ok() ? "" : opened.error().c_str());

        CustomIndex idx;
        idx.name = QStringLiteral("Test index");
        idx.method = QStringLiteral("equal_weight");
        const auto created = CustomIndexRepository::instance().create(idx);
        QVERIFY2(created.is_ok(), created.is_ok() ? "" : created.error().c_str());
        id_ = created.value();

        // 400 daily levels, written out of order: value = day number.
        QVector<int> days(kDays);
        std::iota(days.begin(), days.end(), 0);
        std::shuffle(days.begin(), days.end(), std::mt19937(42));
        for (int d : days) {
            const auto w = CustomIndexRepository::instance().save_value(id_, date_of(d), 1000.0 + d);
            QVERIFY(w.is_ok());
        }
    }

    void cleanupTestCase() { Database::instance().close(); }

    void latest_n_oldest_first() {
        const auto r = CustomIndexRepository::instance().get_values(id_, 365);
        QVERIFY(r.is_ok());
        const auto& v = r.value();
        QCOMPARE(v.size(), 365);
        QCOMPARE(v.first().date, date_of(kDays - 365)); // day 35: the oldest of the latest 365
        QCOMPARE(v.last().date, date_of(kDays - 1));     // the newest level is included
        QCOMPARE(v.last().value, 1000.0 + (kDays - 1));
        for (int i = 1; i < v.size(); ++i)
            QVERIFY(v[i - 1].date < v[i].date); // ascending, as the chart expects
        QCOMPARE(v.last().value, CustomIndexRepository::instance().latest_value(id_));
    }

    void small_limit() {
        const auto r = CustomIndexRepository::instance().get_values(id_, 10);
        QVERIFY(r.is_ok());
        QCOMPARE(r.value().size(), 10);
        QCOMPARE(r.value().first().date, date_of(kDays - 10));
        QCOMPARE(r.value().last().date, date_of(kDays - 1));
    }

    void limit_larger_than_history_and_no_limit() {
        auto r = CustomIndexRepository::instance().get_values(id_, 10000);
        QVERIFY(r.is_ok());
        QCOMPARE(r.value().size(), kDays);
        QCOMPARE(r.value().first().date, date_of(0));
        r = CustomIndexRepository::instance().get_values(id_, 0); // 0 = everything
        QVERIFY(r.is_ok());
        QCOMPARE(r.value().size(), kDays);
        QCOMPARE(r.value().last().date, date_of(kDays - 1));
    }

    void constituents_and_levels_can_be_corrected() {
        auto& repo = CustomIndexRepository::instance();
        CustomIndex idx = index_of("Price Weighted", {part("AAA", 100, 0.9), part("BBB", 50)});
        idx.name = QStringLiteral("Corrected");
        const auto created = repo.create(idx);
        QVERIFY(created.is_ok());
        for (int d = 0; d < 5; ++d)
            QVERIFY(repo.save_value(created.value(), date_of(d), 100.0 + d).is_ok());
        idx.constituents[1].splits = QStringList{"2026-05-04|10"};
        QVERIFY(repo.update_constituents(created.value(), idx.constituents).is_ok());
        QVERIFY(repo.remove_values(created.value(), date_of(3)).is_ok());
        const auto back = repo.get(created.value());
        QVERIFY(back.is_ok());
        QCOMPARE(back.value().constituents.size(), 2);
        QCOMPARE(back.value().constituents[0].fx_at_create, 0.9);
        QCOMPARE(back.value().constituents[1].fx_at_create, 0.0);
        QCOMPARE(back.value().constituents[1].splits, QStringList{"2026-05-04|10"});
        QCOMPARE(repo.get_values(created.value(), 0).value().size(), 3);
        QCOMPARE(repo.latest_value(created.value()), 102.0);
        QCOMPARE(repo.get_values(id_, 0).value().size(), kDays); // those of other indices stay
    }

    void levels_by_method() {
        // A from 100 to 110, B from 50 to 40.
        const QHash<QString, double> now{{"AAA", 110}, {"BBB", 40}};
        const QVector<CustomIndexConstituent> parts{part("AAA", 100, 1, 75), part("BBB", 50, 1, 25)};
        QCOMPARE(portfolio::custom_index_level(index_of("Price Weighted", parts), now), 1000.0);
        QCOMPARE(portfolio::custom_index_level(index_of("Equal Weighted", parts), now), 950.0);
        QVERIFY(std::abs(portfolio::custom_index_level(index_of("Geometric Mean", parts), now) -
                         1000 * std::sqrt(1.1 * 0.8)) < 1e-9);
        QCOMPARE(portfolio::custom_index_level(index_of("Portfolio Weighted", parts), now), 1025.0);
        QCOMPARE(portfolio::custom_index_level(index_of("Risk Parity", parts), now), 1025.0); // a retired name
        // The level is not known without all prices, now or on the first day.
        QVERIFY(std::isnan(portfolio::custom_index_level(index_of("Equal Weighted", parts), {{"AAA", 110}})));
        QVERIFY(std::isnan(portfolio::custom_index_level(
            index_of("Equal Weighted", {part("AAA", 100), part("BBB", std::numeric_limits<double>::quiet_NaN())}),
            now)));
        QVERIFY(std::isnan(portfolio::custom_index_level(index_of("Equal Weighted", {part("AAA", 0)}), now)));
    }

    void prices_in_several_currencies() {
        // A share of 100 USD (0.90 EUR a dollar) and one of 3,000 JPY (0.006 EUR a yen = 18 EUR): the
        // first one weighs 90 / 108. Ten percent more for it are 8.33 %, whatever the yen's numbers are.
        const QVector<CustomIndexConstituent> parts{part("AAA", 100, 0.9), part("7203.T", 3000, 0.006)};
        const QHash<QString, double> now{{"AAA", 110}, {"7203.T", 3000}};
        QCOMPARE(portfolio::custom_index_level(index_of("Price Weighted", parts), now), 1000.0 * 117 / 108);
        // One from before the rates were kept stays what its recorded levels are.
        const QVector<CustomIndexConstituent> old{part("AAA", 100, 0), part("7203.T", 3000, 0)};
        QCOMPARE(portfolio::custom_index_level(index_of("Price Weighted", old), now), 1000.0 * 3110 / 3100);
    }

    void splits_do_not_move_the_level() {
        const QHash<QString, double> now{{"AAA", 11}, {"BBB", 50}}; // A: 10-for-1, and 10 % more
        for (const char* method : {"Price Weighted", "Equal Weighted", "Geometric Mean", "Portfolio Weighted"}) {
            auto idx = index_of(method, {part("AAA", 100, 1, 50), part("BBB", 50, 1, 50)});
            const double crash = portfolio::custom_index_level(idx, now);
            idx.constituents[0].splits = QStringList{"2026-05-04|10"};
            const double level = portfolio::custom_index_level(idx, now);
            QVERIFY2(crash < 750 && level > 1040 && level < 1070, method);
            idx.constituents[0].splits = QStringList{"2026-05-04|5", "2026-06-01|2"};
            QCOMPARE(portfolio::custom_index_level(idx, now), level);
        }
    }

    void which_splits_an_index_accounts_for() {
        using portfolio::SplitFinding;
        auto day = [](const char* iso) { return QDate::fromString(QString::fromLatin1(iso), Qt::ISODate); };
        auto recorded = [](const char* symbol, const char* date, double factor) {
            portfolio::Transaction t;
            t.symbol = QString::fromLatin1(symbol);
            t.transaction_type = QStringLiteral("SPLIT");
            t.transaction_date = QString::fromLatin1(date);
            t.quantity = factor;
            return t;
        };
        const QVector<SplitFinding> market{{"AAA", day("2026-05-04"), 10, {}, 0}, {"AAA", day("2025-01-02"), 2, {}, 0}};
        // Recorded a day off the ex-date: one split. One the market data lacks counts, too.
        const auto all =
            portfolio::all_splits(market, {recorded("AAA", "2026-05-05", 10), recorded("BBB", "2026-06-01", 3),
                                           recorded("AAA", "2026-08-03", 4)});
        QCOMPARE(portfolio::splits_since(all, "AAA", day("2026-01-01")),
                 QStringList({"2026-05-04|10", "2026-08-03|4"}));
        QCOMPARE(portfolio::splits_since(all, "BBB", day("2026-01-01")), QStringList{"2026-06-01|3"});
        QCOMPARE(portfolio::splits_since(all, "AAA", day("2026-08-03")), QStringList()); // its price was a new one
        QCOMPARE(portfolio::splits_since(all, "AAA", QDate()), QStringList());

        const QStringList first{"2026-05-04|10"}, both{"2026-05-04|10", "2026-08-03|4"};
        QVERIFY(!portfolio::levels_wrong_from(both, both).isValid());
        QCOMPARE(portfolio::levels_wrong_from({}, both), day("2026-05-04"));
        QCOMPARE(portfolio::levels_wrong_from(first, both), day("2026-08-03"));
        QCOMPARE(portfolio::levels_wrong_from(both, first), day("2026-08-03")); // it was taken back
        QCOMPARE(portfolio::levels_wrong_from(first, {"2026-05-04|5"}), day("2026-05-04"));
        // The ledger's date first, the market's a day later: the levels were right.
        QVERIFY(!portfolio::levels_wrong_from({"2026-05-05|10"}, first).isValid());
    }

    void other_index_and_unknown_index() {
        CustomIndex other;
        other.name = QStringLiteral("Other");
        other.method = QStringLiteral("equal_weight");
        const auto created = CustomIndexRepository::instance().create(other);
        QVERIFY(created.is_ok());
        QVERIFY(CustomIndexRepository::instance().save_value(created.value(), date_of(500), 7.0).is_ok());
        const auto mine = CustomIndexRepository::instance().get_values(id_, 365);
        QVERIFY(mine.is_ok());
        QCOMPARE(mine.value().last().date, date_of(kDays - 1)); // the other index's row is not mixed in
        const auto none = CustomIndexRepository::instance().get_values(QStringLiteral("no-such-index"), 365);
        QVERIFY(none.is_ok());
        QVERIFY(none.value().isEmpty());
    }

  private:
    static CustomIndexConstituent part(const char* symbol, double price, double fx = 0, double weight = 50) {
        CustomIndexConstituent c;
        c.symbol = QString::fromLatin1(symbol);
        c.weight = weight;
        c.price_at_create = price;
        c.fx_at_create = fx;
        return c;
    }
    static CustomIndex index_of(const char* method, const QVector<CustomIndexConstituent>& parts) {
        CustomIndex idx;
        idx.method = QString::fromLatin1(method);
        idx.constituents = parts;
        return idx;
    }

    static constexpr int kDays = 400;
    static QString date_of(int day) { return QDate(2025, 1, 1).addDays(day).toString(Qt::ISODate); }

    QTemporaryDir dir_;
    QString id_;
};

QTEST_GUILESS_MAIN(TestCustomIndexRepo)
#include "tst_custom_index_repo.moc"
