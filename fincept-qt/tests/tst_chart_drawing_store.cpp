// src/ui/charts/ChartDrawingStore: the drawings of an instrument over a restart, shared by every chart
// that shows it, and never replaced when they could not be read. tests/stubs/markets_store shadows the
// settings table.
#include "storage/repositories/SettingsRepository.h"
#include "ui/charts/ChartDrawingStore.h"

#include <QSignalSpy>
#include <QtTest>

using namespace fincept;
using fincept::ui::ChartDrawingStore;
using fincept::ui::chart_drawings::Drawing;

namespace {

Drawing level(const QString& id, double price) {
    return {id, QStringLiteral("horizontalStraightLine"), {}, {}, {{0, 0, 0, price}}};
}

QString row(const QString& key) {
    return QStringLiteral("chart.drawings.") + key;
}

} // namespace

class TstChartDrawingStore : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        auto& s = SettingsRepository::instance();
        s.values.clear();
        s.fail_read.clear();
        s.fail_write.clear();
    }

    // One store lives as long as the program: every test takes an instrument of its own.

    void one_listing_has_one_name() {
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral("RELIANCE"), QStringLiteral("NSE")), QStringLiteral("RELIANCE.NS"));
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral("RELIANCE.NS"), {}), QStringLiteral("RELIANCE.NS"));
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral("NSE:RELIANCE-EQ"), {}), QStringLiteral("RELIANCE.NS"));
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral(" aapl "), {}), QStringLiteral("AAPL"));
        // The other exchange's listing is another instrument.
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral("RELIANCE"), QStringLiteral("BSE")), QStringLiteral("RELIANCE.BO"));
        QCOMPARE(ChartDrawingStore::key_for({}, QStringLiteral("NSE")), QString());
        QCOMPARE(ChartDrawingStore::key_for(QStringLiteral("   "), {}), QString());
    }

    void drawings_are_there_again() {
        auto& store = ChartDrawingStore::instance();
        const QVector<Drawing> mine{level(QStringLiteral("a"), 101.5), level(QStringLiteral("b"), 99)};
        QVERIFY(store.save(QStringLiteral("KEEP"), mine, this));
        QVERIFY(SettingsRepository::instance().values.contains(row(QStringLiteral("KEEP"))));
        QCOMPARE(store.drawings(QStringLiteral("KEEP")), mine);

        // What a next start reads.
        SettingsRepository::instance().values.insert(row(QStringLiteral("NEXT_START")),
                                                     SettingsRepository::instance().values.value(row(QStringLiteral("KEEP"))));
        QCOMPARE(store.drawings(QStringLiteral("NEXT_START")), mine);
        QVERIFY(store.drawings(QStringLiteral("SOMETHING_ELSE")).isEmpty());
    }

    void every_chart_hears_of_a_change_once() {
        auto& store = ChartDrawingStore::instance();
        QSignalSpy heard(&store, &ChartDrawingStore::changed);
        const QVector<Drawing> mine{level(QStringLiteral("a"), 1)};
        QVERIFY(store.save(QStringLiteral("HEARD"), mine, this));
        QCOMPARE(heard.size(), 1);
        QCOMPARE(heard.first().at(0).toString(), QStringLiteral("HEARD"));
        QVERIFY(store.save(QStringLiteral("HEARD"), mine, this)); // the same again
        QCOMPARE(heard.size(), 1);
    }

    void no_drawings_leave_no_row() {
        auto& store = ChartDrawingStore::instance();
        QVERIFY(store.save(QStringLiteral("GONE"), {level(QStringLiteral("a"), 1)}, this));
        QVERIFY(store.save(QStringLiteral("GONE"), {}, this));
        QVERIFY(!SettingsRepository::instance().values.contains(row(QStringLiteral("GONE"))));
        QVERIFY(store.drawings(QStringLiteral("GONE")).isEmpty());
    }

    void unreadable_drawings_are_not_replaced() {
        auto& settings = SettingsRepository::instance();
        auto& store = ChartDrawingStore::instance();
        const QString text = QStringLiteral(R"([{"id":"old","name":"horizontalStraightLine","points":[{"v":7}]}])");
        settings.values.insert(row(QStringLiteral("LOCKED")), text);
        settings.fail_read = row(QStringLiteral("LOCKED"));

        bool failed = false;
        QVERIFY(store.drawings(QStringLiteral("LOCKED"), &failed).isEmpty());
        QVERIFY(failed);
        QVERIFY(!store.save(QStringLiteral("LOCKED"), {level(QStringLiteral("new"), 1)}, this));
        QVERIFY(!store.save(QStringLiteral("LOCKED"), {}, this));
        QCOMPARE(settings.values.value(row(QStringLiteral("LOCKED"))), text);

        settings.fail_read.clear(); // readable again
        const auto back = store.drawings(QStringLiteral("LOCKED"), &failed);
        QVERIFY(!failed);
        QCOMPARE(back.size(), 1);
        QCOMPARE(back.first().id, QStringLiteral("old"));
    }

    void a_failed_write_says_so_and_keeps_them_for_the_session() {
        auto& settings = SettingsRepository::instance();
        auto& store = ChartDrawingStore::instance();
        settings.fail_write = row(QStringLiteral("FULL"));
        const QVector<Drawing> mine{level(QStringLiteral("a"), 1)};
        QVERIFY(!store.save(QStringLiteral("FULL"), mine, this));
        QCOMPARE(store.drawings(QStringLiteral("FULL")), mine);

        // The same set again is not taken for stored: it is tried again.
        QVERIFY(!store.save(QStringLiteral("FULL"), mine, this));
        settings.fail_write.clear();
        QVERIFY(store.save(QStringLiteral("FULL"), mine, this));
        QVERIFY(settings.values.contains(row(QStringLiteral("FULL"))));
    }

    void damaged_text_is_set_aside() {
        auto& settings = SettingsRepository::instance();
        auto& store = ChartDrawingStore::instance();
        settings.values.insert(row(QStringLiteral("BROKEN")), QStringLiteral("[{\"id\":\"a\""));
        bool failed = true;
        QVERIFY(store.drawings(QStringLiteral("BROKEN"), &failed).isEmpty());
        QVERIFY(!failed);
        QCOMPARE(settings.values.value(row(QStringLiteral("BROKEN")) + QStringLiteral(".damaged")),
                 QStringLiteral("[{\"id\":\"a\""));
        QVERIFY(store.save(QStringLiteral("BROKEN"), {level(QStringLiteral("b"), 2)}, this));
        QVERIFY(settings.values.contains(row(QStringLiteral("BROKEN")) + QStringLiteral(".damaged")));
    }

    void without_an_instrument_there_is_nothing_to_keep() {
        auto& store = ChartDrawingStore::instance();
        QVERIFY(store.drawings({}).isEmpty());
        QVERIFY(!store.save({}, {level(QStringLiteral("a"), 1)}, this));
        QVERIFY(SettingsRepository::instance().values.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstChartDrawingStore)
#include "tst_chart_drawing_store.moc"
