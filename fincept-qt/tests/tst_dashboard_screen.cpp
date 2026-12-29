// tst_dashboard_screen — src/screens/dashboard/DashboardScreen: which tiles a dashboard starts with,
// what it stores and when it must not, and the named layouts. Two windows never write over each
// other's dashboard, and nothing the user arranged is replaced because a read failed.
//
// Qt Widgets on the offscreen platform; tests/stubs/dashboard replaces the parts around the grid
// (and the tiles), the hub, the settings table and the store of the panels' state.

#include "core/session/ScreenStateManager.h"
#include "screens/dashboard/DashboardScreen.h"
#include "screens/dashboard/canvas/GridLayoutCodec.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/notifications/NotificationService.h"

#include <QApplication>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <QtTest/QtTest>

using namespace fincept;
using namespace fincept::screens;

namespace {

const QString kLast = QStringLiteral("dashboard_canvas_layout");
const QString kNamed = QStringLiteral("dashboard.named_layouts");

GridLayout layout_of(const QStringList& ids) {
    GridLayout l;
    for (const QString& id : ids) {
        GridItem i;
        i.id = id;
        i.instance_id = QStringLiteral("inst-") + id;
        l.items.append(i);
    }
    return l;
}

/// A panel's state as the router gets it back: it has been JSON text in the database.
QVariantMap state_with(const QStringList& ids) {
    const QByteArray text =
        QJsonDocument(QJsonObject::fromVariantMap(grid_codec::to_state(layout_of(ids)))).toJson(QJsonDocument::Compact);
    return QJsonDocument::fromJson(text).object().toVariantMap();
}

DashboardCanvas* canvas(const DashboardScreen& s) {
    return s.findChild<DashboardCanvas*>();
}

QStringList ids_of(const GridLayout& l) {
    QStringList ids;
    for (const GridItem& i : l.items)
        ids << i.id;
    return ids;
}

QStringList tiles(const DashboardScreen& s) {
    return ids_of(canvas(s)->current_layout());
}

QStringList stored_tiles(const DashboardScreen& s) {
    const auto l = grid_codec::from_state(s.save_state());
    return l ? ids_of(*l) : QStringList{QStringLiteral("(nothing)")};
}

QStringList last_edited() {
    const auto l = grid_codec::from_blob(SettingsRepository::instance().values.value(kLast));
    return l ? ids_of(*l) : QStringList{QStringLiteral("(nothing)")};
}

/// What the router does with a new screen: show it, then hand it its state, in one call.
void open(DashboardScreen& s, const QVariantMap& state = {}) {
    s.resize(1200, 800);
    s.show();
    if (!state.isEmpty())
        s.restore_state(state);
    QCoreApplication::processEvents();
}

QAction* menu_action(DashboardScreen& s, const QString& text) {
    auto* bar = s.findChild<DashboardToolBar*>();
    emit bar->layouts_menu_requested(bar);
    const auto menus = s.findChildren<QMenu*>();
    for (QMenu* m : menus) {
        for (QAction* a : m->actions())
            if (a->text() == text)
                return a;
    }
    return nullptr;
}

void choose(DashboardScreen& s, const QString& text) {
    QAction* a = menu_action(s, text);
    QVERIFY2(a, qPrintable(text));
    a->trigger();
    const auto menus = s.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    for (QMenu* m : menus)
        m->close();
}

/// Presses the button with this text in the message box that is up.
bool answer(DashboardScreen& s, const QString& button) {
    const auto boxes = s.findChildren<QMessageBox*>();
    for (QMessageBox* box : boxes) {
        if (!box->isVisible())
            continue;
        for (QAbstractButton* b : box->buttons()) {
            if (b->text().remove(QLatin1Char('&')) == button) {
                b->click();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                return true;
            }
        }
    }
    return false;
}

void save_as(DashboardScreen& s, const QString& name) {
    choose(s, QStringLiteral("Save current layout as…"));
    auto* dlg = s.findChild<QInputDialog*>();
    QVERIFY(dlg);
    dlg->setTextValue(name);
    dlg->accept();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

QStringList named_tiles(const QString& name) {
    const auto n = grid_codec::parse_named(SettingsRepository::instance().values.value(kNamed));
    const auto l = grid_codec::from_json(n.all.value(name).toObject(), grid_codec::TileIds::Keep);
    return l ? ids_of(*l) : QStringList{QStringLiteral("(nothing)")};
}

/// The text of the message that comes up while `act` runs; the message is closed.
template <typename Fn>
QString message_during(Fn act) {
    QString text;
    QTimer t;
    QObject::connect(&t, &QTimer::timeout, [&text]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            text = box->text();
            box->reject();
        }
    });
    t.start(5);
    act();
    return text;
}

int notices() {
    return static_cast<int>(ui::ToastService::instance().history().size());
}

} // namespace

class TstDashboardScreen : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        auto& settings = SettingsRepository::instance();
        settings.values.clear();
        settings.fail_read.clear();
        settings.fail_write.clear();
        ScreenStateManager::instance().changes = 0;
    }

    void starts_with_its_own_tiles() {
        SettingsRepository::instance().values.insert(kLast, grid_codec::to_blob(layout_of({"other_window"})));
        DashboardScreen s;
        open(s, state_with({"mine_a", "mine_b"}));
        QCOMPARE(tiles(s), QStringList({"mine_a", "mine_b"}));
        QCOMPARE(canvas(s)->loads, 1); // the tiles of the other window were never built
        QCOMPARE(last_edited(), QStringList{"other_window"}); // looking at a dashboard is no edit
        QCOMPARE(ScreenStateManager::instance().changes, 0);
    }

    void without_its_own_it_starts_from_the_one_edited_last() {
        SettingsRepository::instance().values.insert(kLast, grid_codec::to_blob(layout_of({"last"})));
        DashboardScreen s;
        open(s);
        QCOMPARE(tiles(s), QStringList{"last"});
    }

    void without_any_it_shows_the_default() {
        DashboardScreen s;
        open(s);
        QCOMPARE(tiles(s), QStringList{"template_tile"});
        QCOMPARE(canvas(s)->template_id(), QStringLiteral("market_overview"));
        QVERIFY(s.state_is_current());
    }

    void a_state_without_a_grid_counts_as_none() {
        SettingsRepository::instance().values.insert(kLast, grid_codec::to_blob(layout_of({"last"})));
        DashboardScreen s;
        open(s, {{QStringLiteral("grid"), QStringLiteral("damaged")}});
        QCOMPARE(tiles(s), QStringList{"last"});
    }

    void two_windows_keep_their_own() {
        DashboardScreen a;
        DashboardScreen b;
        open(a, state_with({"a"}));
        open(b, state_with({"b"}));
        canvas(a)->add_widget("a2");
        canvas(b)->add_widget("b2");
        a.flush_pending_state();
        b.flush_pending_state();
        QCOMPARE(ScreenStateManager::instance().changes, 2);
        QCOMPARE(stored_tiles(a), QStringList({"a", "a2"}));
        QCOMPARE(stored_tiles(b), QStringList({"b", "b2"}));
        QCOMPARE(last_edited(), QStringList({"b", "b2"}));

        DashboardScreen a_again;
        open(a_again, a.save_state());
        QCOMPARE(tiles(a_again), QStringList({"a", "a2"}));
    }

    void an_edit_is_stored_by_itself() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        canvas(s)->add_widget("b");
        QCOMPARE(ScreenStateManager::instance().changes, 0);
        QTRY_COMPARE_WITH_TIMEOUT(ScreenStateManager::instance().changes, 1, 3000);
        QCOMPARE(last_edited(), QStringList({"a", "b"}));
        s.flush_pending_state(); // nothing is waiting any more
        QCOMPARE(ScreenStateManager::instance().changes, 1);
    }

    void every_tile_closed_stays_that_way() {
        DashboardScreen s;
        open(s, state_with({}));
        QVERIFY(tiles(s).isEmpty());
        QCOMPARE(stored_tiles(s), QStringList{});
        QVERIFY(s.findChild<ui::EmptyState*>() && s.findChild<ui::EmptyState*>()->isVisible());
    }

    /// Asked before it is filled (a window closed at once), it must not answer "no tiles".
    void nothing_is_stored_before_it_is_filled() {
        DashboardScreen s;
        QVERIFY(!s.state_is_current());
        s.restore_state(state_with({"mine"}));
        QVERIFY(s.state_is_current());
        QCOMPARE(stored_tiles(s), QStringList{"mine"});
        QCOMPARE(canvas(s)->loads, 0);
    }

    void the_pulse_panel_is_remembered() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        QVERIFY(s.findChild<MarketPulsePanel*>()->isVisible());
        emit s.findChild<DashboardToolBar*>()->toggle_pulse_clicked();
        const QVariantMap state = s.save_state();
        s.flush_pending_state();
        QCOMPARE(ScreenStateManager::instance().changes, 1);

        DashboardScreen again;
        open(again, state);
        QVERIFY(!again.findChild<MarketPulsePanel*>()->isVisible());
    }

    void a_dashboard_that_cannot_be_read_is_never_written_over() {
        auto& settings = SettingsRepository::instance();
        const QString real = grid_codec::to_blob(layout_of({"real"}));
        settings.values.insert(kLast, real);
        settings.fail_read = kLast;
        const int before = notices();
        DashboardScreen s;
        open(s);
        QCOMPARE(tiles(s), QStringList{"template_tile"});
        QCOMPARE(notices(), before + 1);
        QVERIFY(!s.state_is_current());

        canvas(s)->add_widget("x");
        QTest::qWait(900); // longer than the delay before an edit is stored
        s.flush_pending_state();
        QCOMPARE(settings.values.value(kLast), real);
        QCOMPARE(ScreenStateManager::instance().changes, 0);
        QCOMPARE(notices(), before + 1); // told once, not on every edit

        emit s.findChild<DashboardToolBar*>()->save_layout_clicked();
        QCOMPARE(notices(), before + 2); // but a click on SAVE gets an answer
        QCOMPARE(settings.values.value(kLast), real);
    }

    /// Its own state is there: whether the other copy can be read does not matter.
    void its_own_state_needs_no_other_copy() {
        SettingsRepository::instance().fail_read = kLast;
        const int before = notices();
        DashboardScreen s;
        open(s, state_with({"mine"}));
        QCOMPARE(tiles(s), QStringList{"mine"});
        QVERIFY(s.state_is_current());
        QCOMPARE(notices(), before);
    }

    void a_workspace_layout_brings_its_tiles_back() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        s.restore_state(state_with({"b", "c"}));
        QCOMPARE(tiles(s), QStringList({"b", "c"}));
        s.flush_pending_state();
        QCOMPARE(ScreenStateManager::instance().changes, 1);
        QCOMPARE(last_edited(), QStringList({"b", "c"}));

        const int loads = canvas(s)->loads;
        s.restore_state(state_with({"b", "c"}));
        QCOMPARE(canvas(s)->loads, loads); // the same tiles are not built again
    }

    void a_workspace_layout_ends_the_stand_in() {
        SettingsRepository::instance().fail_read = kLast;
        DashboardScreen s;
        open(s);
        QVERIFY(!s.state_is_current());
        s.restore_state(state_with({"b"}));
        QVERIFY(s.state_is_current());
        QCOMPARE(stored_tiles(s), QStringList{"b"});
    }

    void saving_under_a_name_keeps_the_others() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Day"));
        canvas(s)->add_widget("b");
        QVERIFY(!canvas(s)->is_pristine());
        save_as(s, QStringLiteral("  Swing & more "));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});
        QCOMPARE(named_tiles(QStringLiteral("Swing & more")), QStringList({"a", "b"}));
        QVERIFY(canvas(s)->is_pristine());
    }

    void a_name_in_use_is_replaced_only_after_a_question() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Day"));
        canvas(s)->add_widget("b");
        save_as(s, QStringLiteral("Day"));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});
        QVERIFY(answer(s, QStringLiteral("Cancel")));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});
        save_as(s, QStringLiteral("Day"));
        QVERIFY(answer(s, QStringLiteral("Replace")));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList({"a", "b"}));
    }

    void a_failed_read_of_the_names_erases_none() {
        auto& settings = SettingsRepository::instance();
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Day"));
        const QString stored = settings.values.value(kNamed);
        canvas(s)->add_widget("b");

        settings.fail_read = kNamed;
        QVERIFY(menu_action(s, QStringLiteral("Your saved layouts could not be read")));
        const QString told = message_during([&]() { save_as(s, QStringLiteral("Swing")); });
        QVERIFY2(told.contains(QStringLiteral("the database is locked")), qPrintable(told));
        QCOMPARE(settings.values.value(kNamed), stored);
        QVERIFY(!canvas(s)->is_pristine()); // not saved, so it still holds changes of its own
    }

    void a_damaged_list_is_kept_aside() {
        auto& settings = SettingsRepository::instance();
        settings.values.insert(kNamed, QStringLiteral("{\"Day\": {\"cols\""));
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Swing"));
        QCOMPARE(named_tiles(QStringLiteral("Swing")), QStringList{"a"});
        QStringList aside;
        for (auto it = settings.values.constBegin(); it != settings.values.constEnd(); ++it)
            if (it.key().startsWith(kNamed + QStringLiteral(".damaged.")))
                aside << it.value();
        QCOMPARE(aside, QStringList{QStringLiteral("{\"Day\": {\"cols\"")});
    }

    void deleting_a_layout_asks_and_reports_a_failure() {
        auto& settings = SettingsRepository::instance();
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Day"));
        save_as(s, QStringLiteral("Swing"));

        const auto remove_day = [&]() {
            menu_action(s, QStringLiteral("Save current layout as…")); // brings the menu up
            for (QMenu* m : s.findChildren<QMenu*>())
                if (m->title() == QStringLiteral("Delete saved layout")) {
                    m->actions().constFirst()->trigger();
                    break;
                }
            for (QMenu* m : s.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly))
                m->close();
        };
        remove_day();
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});
        QVERIFY(answer(s, QStringLiteral("Cancel")));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});

        settings.fail_write = kNamed;
        remove_day();
        const QString told = message_during([&]() { QVERIFY(answer(s, QStringLiteral("Delete"))); });
        QVERIFY2(told.contains(QStringLiteral("the disk is full")), qPrintable(told));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"a"});

        settings.fail_write.clear();
        remove_day();
        QVERIFY(answer(s, QStringLiteral("Delete")));
        QCOMPARE(named_tiles(QStringLiteral("Day")), QStringList{"(nothing)"});
        QCOMPARE(named_tiles(QStringLiteral("Swing")), QStringList{"a"});
    }

    void switching_to_a_name_asks_when_changes_would_be_lost() {
        DashboardScreen s;
        open(s, state_with({"a"}));
        save_as(s, QStringLiteral("Day"));
        canvas(s)->add_widget("b");
        choose(s, QStringLiteral("Day"));
        QCOMPARE(tiles(s), QStringList({"a", "b"}));
        QVERIFY(answer(s, QStringLiteral("Cancel")));
        QCOMPARE(tiles(s), QStringList({"a", "b"}));
        choose(s, QStringLiteral("Day"));
        QVERIFY(answer(s, QStringLiteral("Replace without saving")));
        QCOMPARE(tiles(s), QStringList{"a"});
        QVERIFY(canvas(s)->is_pristine());
    }

    /// Ctrl+S in a panel beside the dashboard is that panel's.
    void its_keys_leave_the_panel_beside_it_alone() {
        QWidget window;
        auto* box = new QHBoxLayout(&window);
        auto* s = new DashboardScreen(&window);
        auto* beside = new QPushButton(&window);
        int saved_beside = 0;
        auto* sc = new QShortcut(QKeySequence::Save, beside);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, [&]() { ++saved_beside; });
        box->addWidget(s);
        box->addWidget(beside);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QCoreApplication::processEvents();

        beside->setFocus();
        QTest::keySequence(beside, QKeySequence::Save);
        QCOMPARE(saved_beside, 1);
        QCOMPARE(ScreenStateManager::instance().changes, 0);

        auto* area = s->findChild<QScrollArea*>();
        area->setFocus();
        QTest::keySequence(area, QKeySequence::Save);
        QCOMPARE(saved_beside, 1);
        QCOMPARE(ScreenStateManager::instance().changes, 1);
    }
};

int main(int argc, char** argv) {
    // Real windows would come up on somebody's desktop.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstDashboardScreen test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "tst_dashboard_screen.moc"
