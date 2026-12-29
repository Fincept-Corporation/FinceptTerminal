// src/screens/markets/MarketPanelStore: the set of market panels as JSON and as the settings row a
// new Markets screen starts from. tests/stubs/markets_store shadows the settings table and the
// built-in symbol lists.
#include "core/market/MarketProfile.h"
#include "screens/markets/MarketPanelStore.h"
#include "screens/markets/MarketsLogic.h"
#include "storage/repositories/SettingsRepository.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace fincept;
using namespace fincept::screens;

namespace {
const QString kKey = QStringLiteral("markets_panel_configs");

MarketPanelConfig panel(const QString& title, const QStringList& symbols, int column = 0) {
    MarketPanelConfig c = MarketPanelConfig::make(title, symbols);
    c.column_index = column;
    return c;
}

QString text(const QVector<MarketPanelConfig>& panels) {
    return QString::fromUtf8(QJsonDocument(MarketPanelStore::to_json(panels)).toJson(QJsonDocument::Compact));
}

QStringList titles(const QVector<MarketPanelConfig>& panels) {
    QStringList out;
    for (const auto& p : panels)
        out << p.title;
    return out;
}
} // namespace

class TstMarketPanelStore : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        auto& s = SettingsRepository::instance();
        s.values.clear();
        s.fail_read.clear();
        s.fail_write.clear();
    }

    void an_untouched_set_follows_the_region() {
        namespace mk = fincept::core::market;
        QVector<MarketPanelConfig> jakarta = MarketPanelStore::build_defaults(&mk::market_profile(QStringLiteral("ID")));
        QCOMPARE(jakarta.first().symbols.first(), QStringLiteral("^JKSE"));
        QVector<MarketPanelConfig> mine = jakarta;
        QVERIFY(MarketPanelStore::follow_region(jakarta)); // the region here is not Indonesia
        QCOMPARE(jakarta.first().symbols.first(), QStringLiteral("^GSPC"));
        QVERIFY(!MarketPanelStore::follow_region(jakarta)); // it is the region's own now

        mine.first().symbols.append(QStringLiteral("BBCA.JK"));
        QVERIFY(!MarketPanelStore::follow_region(mine)); // a set the user changed is left alone
        QVERIFY(SettingsRepository::instance().values.isEmpty());
    }

    void a_set_reads_back_as_it_was_written() {
        MarketPanelConfig a = panel(QStringLiteral("Mine & yours"), {QStringLiteral("AAPL"), QStringLiteral("BRK-B")}, 2);
        a.splitter_index = 1;
        a.columns = {QStringLiteral("name"), QStringLiteral("last")};
        a.sort_id = QStringLiteral("last");
        a.sort_desc = true;
        a.widths = {{QStringLiteral("name"), 180}};
        const MarketPanelConfig empty = panel(QStringLiteral("Nothing in it"), {});

        const auto back = MarketPanelStore::from_json(MarketPanelStore::to_json({a, empty}));
        QCOMPARE(back.size(), 2);
        QCOMPARE(back.at(0).id, a.id);
        QCOMPARE(back.at(0).title, a.title);
        QCOMPARE(back.at(0).symbols, a.symbols);
        QCOMPARE(back.at(0).columns, a.columns);
        QCOMPARE(back.at(0).sort_id, a.sort_id);
        QCOMPARE(back.at(0).sort_desc, true);
        QCOMPARE(back.at(0).widths, a.widths);
        QCOMPARE(back.at(0).column_index, 2);
        QCOMPARE(back.at(0).splitter_index, 1);
        QVERIFY(back.at(1).symbols.isEmpty());
        // Read once more, nothing moves: two screens can compare their sets.
        QVERIFY(MarketPanelStore::from_json(MarketPanelStore::to_json(back)) == back);
    }

    void no_panels_stay_no_panels() {
        QVERIFY(MarketPanelStore::to_json({}).isEmpty());
        QVERIFY(MarketPanelStore::from_json({}).isEmpty());
    }

    void entries_that_are_no_panel_are_left_out() {
        const QJsonArray stored{QJsonObject{{"title", "No id"}},
                                QJsonObject{{"id", "x"}},
                                QJsonValue(12),
                                QJsonObject{{"id", "y"},
                                            {"title", "Kept"},
                                            {"symbols", QJsonArray{"MSFT", "MSFT"}},
                                            {"sort_id", "no such column"},
                                            {"widths", QJsonObject{{"last", 5}, {"name", 5000}, {"change", 90}}}}};
        const auto panels = MarketPanelStore::from_json(stored);
        QCOMPARE(titles(panels), QStringList{QStringLiteral("Kept")});
        QCOMPARE(panels.at(0).symbols, QStringList{QStringLiteral("MSFT")});
        QVERIFY(panels.at(0).sort_id.isEmpty());
        QCOMPARE(panels.at(0).widths, (QHash<QString, int>{{QStringLiteral("change"), 90}}));
        QVERIFY(!panels.at(0).columns.isEmpty());
    }

    // Everything in the first column is a layout someone can make: only the row an old build
    // wrote (it knew no columns) is spread out.
    void a_panels_own_set_keeps_its_one_column() {
        const QVector<MarketPanelConfig> one_column{panel(QStringLiteral("A"), {}), panel(QStringLiteral("B"), {})};
        for (const auto& p : MarketPanelStore::from_json(MarketPanelStore::to_json(one_column)))
            QCOMPARE(p.column_index, 0);

        SettingsRepository::instance().values.insert(kKey, text(one_column));
        const auto loaded = MarketPanelStore::instance().load();
        QCOMPARE(loaded.at(0).column_index, 0);
        QCOMPARE(loaded.at(1).column_index, 1);
    }

    void first_run_gives_the_built_in_panels() {
        bool failed = true;
        const auto panels = MarketPanelStore::instance().load(&failed);
        QVERIFY(!failed);
        QCOMPARE(titles(panels), (QStringList{QStringLiteral("Stock Indices"), QStringLiteral("Forex"),
                                              QStringLiteral("India"), QStringLiteral("United States")}));
        QCOMPARE(panels.at(3).column_index, 0); // three columns, filled in turn
        QCOMPARE(panels.at(1).symbols.at(1), QStringLiteral("JPY=X"));
        QVERIFY(SettingsRepository::instance().values.isEmpty()); // looking at them stores nothing
        // Each screen has its own panels, with their own ids.
        QVERIFY(MarketPanelStore::build_defaults().at(0).id != panels.at(0).id);
    }

    void the_set_edited_last_is_what_a_new_screen_starts_from() {
        MarketPanelStore::instance().save({panel(QStringLiteral("Mine"), {QStringLiteral("TSLA")}, 1)});
        bool failed = true;
        const auto panels = MarketPanelStore::instance().load(&failed);
        QVERIFY(!failed);
        QCOMPARE(titles(panels), QStringList{QStringLiteral("Mine")});
        QCOMPARE(panels.at(0).column_index, 1);
    }

    void a_failed_read_says_so_and_writes_nothing() {
        auto& s = SettingsRepository::instance();
        const QString stored = text({panel(QStringLiteral("Mine"), {})});
        s.values.insert(kKey, stored);
        s.fail_read = kKey;
        bool failed = false;
        const auto panels = MarketPanelStore::instance().load(&failed);
        QVERIFY(failed);
        QCOMPARE(panels.size(), 4); // the built-in ones, to look at
        QCOMPARE(s.values.size(), 1);
        QCOMPARE(s.values.value(kKey), stored);
    }

    void text_that_is_no_set_of_panels_is_kept_aside() {
        auto& s = SettingsRepository::instance();
        const QString broken = QStringLiteral("[{\"id\":\"1\",\"title\":\"cut of");
        s.values.insert(kKey, broken);
        QCOMPARE(MarketPanelStore::instance().load().size(), 4);
        QCOMPARE(s.values.value(kKey + QStringLiteral(".damaged")), broken);
        QCOMPARE(s.values.value(kKey), broken); // until the next edit
    }

    void old_symbols_are_renewed_once() {
        auto& s = SettingsRepository::instance();
        s.values.insert(kKey, QStringLiteral(R"([{"id":"1","title":"Old","symbols":["LBS=F","USDJPY=X"],"column_index":1}])"));
        QCOMPARE(MarketPanelStore::instance().load().at(0).symbols,
                 (QStringList{QStringLiteral("LBR=F"), QStringLiteral("JPY=X")}));
        const QString stored = s.values.value(kKey);
        QVERIFY(!stored.contains(QStringLiteral("LBS=F")));
        QVERIFY(stored.contains(QStringLiteral("JPY=X")));
    }
};

QTEST_APPLESS_MAIN(TstMarketPanelStore)
#include "tst_market_panel_store.moc"
