// src/app/DockScreenRouter.cpp
//
// Core: screen/factory registration, title_for_id, the panel in use, group
// badges, find_dock_widget, all_screen_ids, eventFilter, panel_uuid_for,
// screen-state save/restore, restoring a layout's panels, apply_ads_theme.
// Other concerns:
//   - DockScreenRouter_Navigation.cpp  — navigate / tab_into / add_alongside ...
//   - DockScreenRouter_PanelOps.cpp    — duplicate / tear-off / tile / move
//   - DockScreenRouter_Materialize.cpp — dock-widget construction + lazy materialise
#include "app/DockScreenRouter.h"

#include "app/DockInstanceGuard.h"
#include "app/WindowFrame.h"
#include "auth/InactivityGuard.h"
#include "core/components/PopularityTracker.h"
#include "core/config/ProfileManager.h"
#include "core/keys/WindowCycler.h"
#include "core/logging/Logger.h"
#include "core/panel/PanelHandle.h"
#include "core/panel/PanelRegistry.h"
#include "core/session/ScreenStateManager.h"
#include "core/session/ScreenStatePolicy.h"
#include "core/session/SessionManager.h"
#include "core/symbol/IGroupLinked.h"
#include "core/symbol/SymbolContext.h"
#include "core/symbol/SymbolGroupRegistry.h"
#include "core/symbol/SymbolRef.h"
#include "core/window/WindowRegistry.h"
#include "screens/common/IStatefulScreen.h"
#include "storage/cache/TabSessionStore.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/GroupBadge.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QSet>
#include <QSettings>
#include <QVBoxLayout>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <DockWidgetTab.h>

namespace fincept {

QString DockScreenRouter::title_for_id(const QString& id) {
    // Map stays in English source so it remains the canonical lookup key.
    // The returned value is wrapped in tr() at call time so the live
    // QTranslator picks up the user's language without us having to
    // rebuild the static map on every language switch.
    static const QHash<QString, const char*> titles = {
        {"dashboard", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Dashboard")},
        {"markets", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Markets")},
        {"crypto_trading", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Crypto Trading")},
        {"equity_trading", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Equity Trading")},
        {"trade_journal", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Trade Journal")},
        {"algo_trading", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Algo Trading")},
        {"backtesting", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Backtesting")},
        {"portfolio", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Portfolio")},
        {"watchlist", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Watchlist")},
        {"news", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "News")},
        {"ai_chat", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "AI Chat")},
        {"equity_research", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Equity Research")},
        {"economics", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Economics")},
        {"dbnomics", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "DBnomics")},
        {"akshare", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "AkShare Data")},
        {"asia_markets", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Asia Markets")},
        {"geopolitics", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Geopolitics")},
        {"gov_data", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Gov Data")},
        {"maritime", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Maritime")},
        {"polymarket", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Prediction Markets")},
        {"relationship_map", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Relationship Map")},
        {"derivatives", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Derivatives")},
        {"fno", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "F&O")},
        {"screener", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Screener")},
        {"calendars", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Calendars")},
        {"crypto_center", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Crypto Center")},
        {"alt_investments", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Alt Investments")},
        {"ma_analytics", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "M&A Analytics")},
        {"surface_analytics", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Surface Analytics")},
        {"quantlib", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "QuantLib")},
        {"ai_quant_lab", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "AI Quant Lab")},
        {"alpha_arena", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Alpha Arena")},
        {"agent_config", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Agent Config")},
        // An alias of agent_config now (ScreenAliases.h); the title keeps the old name findable.
        {"agent_workbench", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Agent Workbench")},
        {"mcp_servers", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "MCP Servers")},
        {"node_editor", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Node Editor")},
        {"code_editor", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Code Editor")},
        {"excel", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Excel")},
        {"report_builder", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Report Builder")},
        {"trade_viz", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Trade Viz")},
        {"data_sources", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Data Sources")},
        {"data_mapping", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Data Mapping")},
        {"file_manager", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "File Manager")},
        {"notes", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Notes")},
        {"docs", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Docs")},
        {"support", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Support")},
        {"about", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "About")},
        {"profile", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Profile")},
        {"settings", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Settings")},
        {"contact", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Contact")},
        {"terms", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Terms")},
        {"privacy", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Privacy")},
        {"trademarks", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Trademarks")},
        {"help", QT_TRANSLATE_NOOP("fincept::DockScreenRouter", "Help")},
    };
    auto it = titles.find(id);
    if (it == titles.end())
        return id;
    return QCoreApplication::translate("fincept::DockScreenRouter", it.value());
}

DockScreenRouter::DockScreenRouter(ads::CDockManager* manager, QObject* parent) : QObject(parent), manager_(manager) {
    // Route SymbolContext broadcasts to the matching IGroupLinked screens.
    // One central listener per router — cheaper and easier to reason about
    // than per-screen connections, and it gives us a single filter point
    // for source-suppression (skip re-delivery to the publisher).
    connect(&SymbolContext::instance(), &SymbolContext::group_symbol_changed, this,
            &DockScreenRouter::on_group_symbol_changed_external);

    // The panel the keyboard goes to is the one in use. Not while panels are being placed
    // or built: focus then passes through panels nobody chose.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (now && !suppress_visibility_materialize_ && building_.isEmpty() && navigating_.isEmpty())
            set_current_panel(panel_holding(now));
    });
}

// ── The panel in use ─────────────────────────────────────────────────────────

QString DockScreenRouter::panel_holding(const QWidget* w) const {
    for (; w; w = w->parentWidget()) {
        const auto* dw = qobject_cast<const ads::CDockWidget*>(w);
        if (dw && dock_widgets_.value(dw->objectName()) == dw)
            return dw->objectName();
    }
    return {};
}

QString DockScreenRouter::panel_in_use() const {
    // The panel on screen in the place of `id`: another tab may cover it.
    const auto shown_at = [this](const QString& id) -> QString {
        const auto* dw = dock_widgets_.value(id, nullptr);
        if (!dw || dw->isClosed() || !dw->dockAreaWidget())
            return {};
        const auto* front = dw->dockAreaWidget()->currentDockWidget();
        return front && dock_widgets_.value(front->objectName()) == front ? front->objectName() : id;
    };
    if (const QString used = shown_at(current_id_); !used.isEmpty())
        return used;
    if (const QString focused = shown_at(panel_holding(QApplication::focusWidget())); !focused.isEmpty())
        return focused;
    for (const auto* dw : open_panels()) {
        if (const QString first = shown_at(dw->objectName()); !first.isEmpty())
            return first;
    }
    return {};
}

void DockScreenRouter::set_current_panel(const QString& id) {
    if (id.isEmpty() || id == current_id_ || !dock_widgets_.contains(id))
        return;
    current_id_ = id;
    if (auto* frame = qobject_cast<WindowFrame*>(parent()))
        SessionManager::instance().set_last_screen(frame->window_id(), id);
    emit screen_changed(id);
}

QList<ads::CDockWidget*> DockScreenRouter::open_panels() const {
    QList<ads::CDockWidget*> out;
    if (!manager_)
        return out;
    for (auto* area : manager_->openedDockAreas())
        out += area->openedDockWidgets();
    // Panels an older layout left floating are in none of those areas.
    QStringList others;
    for (auto it = dock_widgets_.cbegin(); it != dock_widgets_.cend(); ++it) {
        auto* dw = it.value();
        if (dw && !dw->isClosed() && dw->dockAreaWidget() && !out.contains(dw))
            others << it.key();
    }
    others.sort();
    for (const QString& id : std::as_const(others))
        out << dock_widgets_.value(id);
    return out;
}

void DockScreenRouter::on_group_symbol_changed_external(SymbolGroup g, const SymbolRef& ref, QObject* source) {
    // Iterate a copy: a screen's handler may navigate/materialise another screen,
    // which inserts into group_linked_ and would invalidate a live iterator.
    const auto linked_snapshot = group_linked_;
    for (auto it = linked_snapshot.cbegin(); it != linked_snapshot.cend(); ++it) {
        IGroupLinked* linked = it.value();
        // screens_ is the source of truth for live screens: an entry here whose
        // screen has been torn down (moved to another frame) is stale and its
        // raw pointer must not be touched.
        if (!linked || !screens_.contains(it.key()) || linked->group() != g)
            continue;
        auto* as_obj = dynamic_cast<QObject*>(linked);
        if (as_obj && as_obj == source)
            continue; // skip feedback to the publisher
        linked->on_group_symbol_changed(ref);
    }
}

// ── First-run default link group ─────────────────────────────────────────────
// Symbol linking was invisible until the user discovered the tab badge: every panel started
// unlinked. Until the user assigns a group themselves, the core symbol screens join group A so
// picking a ticker in one (Watchlist, Markets, Research, Trading) moves the others. A per-profile
// settings flag, set by the first manual badge change, ends the auto-assignment for good.
namespace dock_router_link_defaults {

bool joins_default_group(const QString& dock_id) {
    QString type_id = dock_id;
    const int dup = type_id.indexOf(QLatin1String("#dup"));
    if (dup > 0)
        type_id = type_id.left(dup);
    static const QSet<QString> kTypes = {QStringLiteral("watchlist"), QStringLiteral("equity_research"),
                                         QStringLiteral("equity_trading"), QStringLiteral("news"),
                                         QStringLiteral("markets")};
    return kTypes.contains(type_id);
}

QString user_configured_key() {
    const QString profile_group = ProfileManager::instance().settings_group();
    const QString tail = QStringLiteral("symbol_groups/user_configured_links");
    return profile_group.isEmpty() ? tail : profile_group + QLatin1Char('/') + tail;
}

bool user_configured_links() {
    return QSettings().value(user_configured_key(), false).toBool();
}

void mark_user_configured_links() {
    QSettings s;
    if (!s.value(user_configured_key(), false).toBool())
        s.setValue(user_configured_key(), true);
}

} // namespace dock_router_link_defaults

SymbolGroup DockScreenRouter::link_group(const QString& id) const {
    if (auto* linked = dynamic_cast<IGroupLinked*>(screens_.value(id, nullptr)))
        return linked->group();
    return pending_link_groups_.value(id, SymbolGroup::None);
}

void DockScreenRouter::set_panel_group(const QString& id, SymbolGroup group) {
    auto* linked = dynamic_cast<IGroupLinked*>(screens_.value(id, nullptr));
    if (!linked)
        return;
    linked->set_group(group);
    if (auto badge = group_badges_.value(id))
        badge->set_group_silent(group);
}

bool DockScreenRouter::link_panel(const QString& id, SymbolGroup group) {
    auto* linked = dynamic_cast<IGroupLinked*>(screens_.value(id, nullptr));
    if (!linked)
        return false;
    // The user has chosen groups themselves: stop the first-run default assignment.
    dock_router_link_defaults::mark_user_configured_links();
    set_panel_group(id, group);
    if (group == SymbolGroup::None)
        return true;
    // If the new group already has an active symbol, push it
    // into the newly-linked screen immediately. Otherwise seed
    // the group from the screen's current symbol.
    const SymbolRef group_sym = SymbolContext::instance().group_symbol(group);
    if (group_sym.is_valid()) {
        linked->on_group_symbol_changed(group_sym);
    } else if (const SymbolRef own = linked->current_symbol(); own.is_valid()) {
        SymbolContext::instance().set_group_symbol(group, own, dynamic_cast<QObject*>(linked));
    }
    return true;
}

QWidget* DockScreenRouter::wrap_with_group_badge(const QString& id, QWidget* screen) {
    // The badge now lives inside the ADS tab title (next to close/float),
    // not inside the screen content area. Wrapping happens in
    // attach_group_badge_to_tab() after the CDockWidget is constructed —
    // this function is now a pass-through that just records the linked
    // pointer if the screen opts in. Existing call sites are unchanged.
    if (!screen)
        return screen;
    if (auto* linked = dynamic_cast<IGroupLinked*>(screen)) {
        group_linked_[id] = linked;
        // A group saved with the restored layout wins over the default rule.
        const auto pending = pending_link_groups_.constFind(id);
        if (pending != pending_link_groups_.constEnd()) {
            const SymbolGroup saved = pending.value();
            pending_link_groups_.erase(pending);
            if (linked->group() == SymbolGroup::None && SymbolGroupRegistry::instance().enabled(saved))
                linked->set_group(saved);
        }
        // Before the badge is built, so it shows the group. Only a screen with no group of its own.
        if (linked->group() == SymbolGroup::None && dock_router_link_defaults::joins_default_group(id) &&
            SymbolGroupRegistry::instance().enabled(SymbolGroup::A) &&
            !dock_router_link_defaults::user_configured_links()) {
            linked->set_group(SymbolGroup::A);
            LOG_DEBUG("DockRouter", QString("Default link group A for '%1'").arg(id));
        }
    }
    attach_group_badge_to_tab(id, screen);
    return screen;
}

void DockScreenRouter::attach_group_badge_to_tab(const QString& id, QWidget* screen) {
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return;
    auto* tab = dw->tabWidget();
    if (!tab)
        return;
    auto* layout = qobject_cast<QBoxLayout*>(tab->layout());
    if (!layout)
        return; // ADS layout not built yet — caller will retry on materialise

    // If a badge already exists (placeholder phase, or duplicate call), tear
    // it down so we can re-wire with the real screen's linked pointer. The
    // re-create is cheaper than juggling state in the existing widget.
    if (auto* existing = tab->findChild<ui::GroupBadge*>("dockTabBadge")) {
        layout->removeWidget(existing);
        existing->deleteLater();
    }

    auto* linked = dynamic_cast<IGroupLinked*>(screen);

    auto* badge = new ui::GroupBadge(tab);
    badge->setObjectName("dockTabBadge");
    badge->set_group_silent(linked ? linked->group() : SymbolGroup::None);
    if (!linked) {
        // Non-linked panel: still show the badge so the control is uniform,
        // but disable interaction — there is no IGroupLinked target.
        badge->setEnabled(false);
        badge->setToolTip(tr("This panel doesn't support symbol groups"));
    }
    // Insert at index 0 — before the icon/title label.
    layout->insertWidget(0, badge);
    layout->insertSpacing(1, 6);

    if (!linked) {
        // No further wiring; the tab badge is decorative for this panel.
        group_badges_[id] = badge;
        return;
    }

    connect(badge, &ui::GroupBadge::group_change_requested, this, [this, id](SymbolGroup g) { link_panel(id, g); });

    group_badges_[id] = badge;
}

void DockScreenRouter::register_screen(const QString& id, QWidget* screen) {
    // Store the screen widget — the CDockWidget is only created on first navigate().
    // This prevents all eagerly registered screens from appearing at startup.
    if (screen)
        screen->setProperty(kScreenIdProperty, id); // see instance_count()
    screens_[id] = screen;
    factories_.remove(id);
}

void DockScreenRouter::register_factory(const QString& id, ScreenFactory factory) {
    factories_[id] = std::move(factory);
}

ads::CDockWidget* DockScreenRouter::find_dock_widget(const QString& id) const {
    return dock_widgets_.value(screen_alias::canonical(id), nullptr);
}

QStringList DockScreenRouter::all_screen_ids() const {
    QStringList ids;
    ids.reserve(dock_widgets_.size() + factories_.size());
    for (auto it = dock_widgets_.cbegin(); it != dock_widgets_.cend(); ++it)
        ids.append(it.key());
    for (auto it = factories_.cbegin(); it != factories_.cend(); ++it) {
        if (!ids.contains(it.key()))
            ids.append(it.key());
    }
    // Old ids that live on as aliases stay findable (MCP ui_open, the palettes):
    // opening one opens its screen on the alias's section.
    for (const QString& alias : screen_alias::alias_ids()) {
        if (factories_.contains(screen_alias::canonical(alias)) && !ids.contains(alias))
            ids.append(alias);
    }
    return ids;
}

bool DockScreenRouter::eventFilter(QObject* obj, QEvent* event) {
    // Phase 12 — right-click context menu on any installed tab/label. Handled
    // first so we don't gate on QLabel-only below (the tab widget itself is
    // also a watched object now).
    if (event->type() == QEvent::ContextMenu) {
        const QString id = obj->property("dock_id").toString();
        if (!id.isEmpty() && dock_widgets_.contains(id)) {
            auto* cm = static_cast<QContextMenuEvent*>(event);
            show_tab_context_menu(id, cm->globalPos());
            return true;
        }
    }

    // A click on a panel's tab, or on a spot of the panel nothing in it reacts to:
    // that panel is the one in use, though the keyboard may be elsewhere.
    if (event->type() == QEvent::MouseButtonPress) {
        if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            const QString tab_of = obj->property("dock_id").toString();
            set_current_panel(tab_of.isEmpty() ? panel_holding(qobject_cast<QWidget*>(obj)) : tab_of);
        }
        return QObject::eventFilter(obj, event);
    }

    if (event->type() != QEvent::MouseButtonDblClick)
        return QObject::eventFilter(obj, event);

    auto* lbl = qobject_cast<QLabel*>(obj);
    if (!lbl)
        return QObject::eventFilter(obj, event);

    const QString id = lbl->property("dock_id").toString();
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return QObject::eventFilter(obj, event);

    // Show a QLineEdit overlaid on the label for inline rename.
    // Parent it to the label's parent (the tab frame) so geometry is correct.
    QWidget* tab_frame = lbl->parentWidget();
    auto* editor = new QLineEdit(tab_frame);
    editor->setText(dw->windowTitle());
    editor->selectAll();
    editor->setFrame(false);
    editor->setStyleSheet(QString("QLineEdit{"
                                  "  background:%1;"
                                  "  color:%2;"
                                  "  border:1px solid %3;"
                                  "  padding:0 4px;"
                                  "  font-size:" +
                                  ui::fonts::px(-3) +
                                  "px;"
                                  "  selection-background-color:%3;"
                                  "  selection-color:%4;"
                                  "}")
                              .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER(),
                                   ui::colors::TEXT_ON_ACCENT()));
    // Map label rect into the tab frame's coordinate space
    editor->setGeometry(tab_frame->mapFromGlobal(lbl->mapToGlobal(QPoint(0, 0))).x(), 2, lbl->width(),
                        tab_frame->height() - 4);
    editor->show();
    editor->raise();
    editor->setFocus();

    auto commit = [dw, editor]() {
        const QString name = editor->text().trimmed();
        if (!name.isEmpty()) {
            // setWindowTitle on CDockWidget propagates to the tab label via
            // Qt's QEvent::WindowTitleChange handling inside CDockWidget.
            dw->setWindowTitle(name);
        }
        editor->deleteLater();
    };

    connect(editor, &QLineEdit::returnPressed, editor, commit);
    connect(editor, &QLineEdit::editingFinished, editor, commit);

    // Cancel on Escape via a local event filter
    struct EscFilter : QObject {
        QLineEdit* ed;
        explicit EscFilter(QLineEdit* e) : QObject(e), ed(e) {}
        bool eventFilter(QObject*, QEvent* e) override {
            if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
                ed->deleteLater();
                return true;
            }
            return false;
        }
    };
    editor->installEventFilter(new EscFilter(editor));

    return true; // consume double-click so ADS doesn't float the widget
}

DockScreenRouter::~DockScreenRouter() {
    // Phase 4b cleanup: unregister every panel this router owns so the
    // PanelRegistry doesn't keep stale entries pointing at this frame
    // after WindowFrame destruction.
    for (auto it = instance_ids_.constBegin(); it != instance_ids_.constEnd(); ++it)
        PanelRegistry::instance().unregister_panel(it.value());
    instance_ids_.clear();
}

PanelInstanceId DockScreenRouter::panel_uuid_for(const QString& id) const {
    return instance_ids_.value(id);
}

void DockScreenRouter::save_tab_title(const QString& id, const QString& title) {
    SessionManager::instance().save_tab_state("title/" + id, {{"title", title}});
}

QString DockScreenRouter::load_tab_title(const QString& id) const {
    const auto state = SessionManager::instance().load_tab_state("title/" + id);
    return state.value("title").toString();
}

// ── Screen state persistence (IStatefulScreen opt-in) ────────────────────────

void DockScreenRouter::save_screen_state(const QString& id) {
    auto* screen = screens_.value(id, nullptr);
    if (!screen)
        return;
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
    if (!stateful || !stateful->state_is_current())
        return;

    // Phase 4c: prefer the UUID-keyed save path so two open panels of the
    // same screen type (e.g. two watchlists) get distinct rows in
    // screen_state. Fall back to the legacy screen-key path only if no
    // PanelInstanceId has been minted for this id — that would indicate
    // a screen registered before create_dock_widget() ran (shouldn't
    // happen in practice; defensive).
    const PanelInstanceId uuid = panel_uuid_for(id);
    if (!uuid.is_null()) {
        ScreenStateManager::instance().save_now_by_uuid(stateful, uuid.to_string());
    } else {
        LOG_DEBUG("DockRouter",
                  QString("save_screen_state('%1'): no PanelInstanceId, falling back to screen-key path").arg(id));
        ScreenStateManager::instance().save_now(stateful);
    }
}

void DockScreenRouter::restore_screen_state(const QString& id) {
    auto* screen = screens_.value(id, nullptr);
    if (!screen)
        return;
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
    if (!stateful)
        return;

    // Phase 4c: load via the UUID-keyed path; restore_by_uuid falls back to
    // the legacy screen_key path internally on first run for users
    // upgrading, so no state is lost across the migration.
    const PanelInstanceId uuid = panel_uuid_for(id);
    if (!uuid.is_null()) {
        ScreenStateManager::instance().restore_by_uuid(stateful, uuid.to_string(), /*fallback_to_screen_key=*/true);
    } else {
        LOG_DEBUG("DockRouter",
                  QString("restore_screen_state('%1'): no PanelInstanceId, falling back to screen-key path").arg(id));
        ScreenStateManager::instance().restore(stateful);
    }
    // What a layout holds for this panel comes on top: its own row was read first because
    // only that has the user's unfinished work (PanelContents.h).
    if (const layout::PanelContents waiting = waiting_contents_.take(id); waiting.from_layout)
        show_contents(id, waiting);
}

// ── Restoring a layout ───────────────────────────────────────────────────────

void DockScreenRouter::begin_layout() {
    pending_link_groups_.clear();
    waiting_contents_.clear();
}

void DockScreenRouter::restore_panel(const QString& id, const layout::PanelState& saved, layout::Contents wanted,
                                     const QDateTime& saved_at) {
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return; // a screen this version does not have
    auto* screen = screens_.value(id, nullptr);
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
    const bool keep_as_is = screen && !layout::panel_contents::can_replace_in_use(dock_instance::base_type(id));

    QJsonObject own; // what the panel stored itself, under the id it was saved with
    QDateTime own_time;
    if (!saved.instance_id.is_null() && saved.state_version > 0) {
        const auto row = TabSessionStore::instance().load_screen_state_row_by_uuid(saved.instance_id.to_string(),
                                                                                   saved.state_version);
        if (row.is_err()) {
            LOG_WARN("DockRouter", QString("Stored panel contents could not be read screen=%1 error=\"%2\"")
                                       .arg(id, QString::fromStdString(row.error())));
        } else if (row.value().found) {
            own = row.value().state;
            own_time = session::parse_state_timestamp(row.value().updated_at);
        }
    }
    layout::PanelContents contents = layout::panel_contents::choose(wanted, saved, own, own_time, saved_at);

    // Two panels under one instance id would overwrite each other's stored contents: an id
    // that is taken (the layout is open in another window too) stays where it is.
    bool is_saved_panel = panel_uuid_for(id) == saved.instance_id;
    bool renamed = false;
    if (!is_saved_panel && !saved.instance_id.is_null() && !keep_as_is &&
        !PanelRegistry::instance().find(saved.instance_id)) {
        set_panel_instance(id, saved.instance_id, dw);
        is_saved_panel = renamed = true;
    }
    if (!is_saved_panel && !contents.state.isEmpty())
        contents.from_layout = true; // this panel does not find that row on its own

    if (!screen) {
        if (!contents.state.isEmpty())
            waiting_contents_.insert(id, contents);
    } else if (!keep_as_is) {
        const bool shown = contents.from_layout && show_contents(id, contents);
        // The screen stores into the row of its new id from now on, and goes on from it.
        if (!shown && renamed && stateful)
            ScreenStateManager::instance().restore_by_uuid(stateful, saved.instance_id.to_string());
    }

    // No letter means "not linked" only if the panel's screen was there when it was saved.
    const SymbolGroup group =
        saved.link_group.isEmpty() ? SymbolGroup::None : symbol_group_from_char(saved.link_group.at(0));
    if (group == SymbolGroup::None && saved.state_blob.isEmpty())
        return;
    if (screen)
        set_panel_group(id, group);
    else if (group != SymbolGroup::None)
        pending_link_groups_.insert(id, group);
}

bool DockScreenRouter::show_contents(const QString& id, const layout::PanelContents& contents) {
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screens_.value(id, nullptr));
    if (!stateful || contents.state.isEmpty())
        return false;
    if (contents.version != stateful->state_version()) {
        LOG_INFO("DockRouter", QString("Saved panel contents not used, another version screen=%1 saved=%2 now=%3")
                                   .arg(id)
                                   .arg(contents.version)
                                   .arg(stateful->state_version()));
        return false;
    }
    const QString type = dock_instance::base_type(id);
    const QJsonObject now = layout::panel_contents::to_json(stateful->save_state());
    const QJsonObject next = layout::panel_contents::for_built_screen(type, contents.state, now);
    // Nothing is loaded again for a panel that shows this already.
    const bool shows_it =
        stateful->state_is_current() && next == layout::panel_contents::for_built_screen(type, now, now);
    if (!shows_it)
        stateful->restore_state(next.toVariantMap());
    if (const PanelInstanceId uuid = panel_uuid_for(id); !uuid.is_null() && stateful->state_is_current())
        ScreenStateManager::instance().notify_changed_by_uuid(stateful, uuid.to_string());
    return true;
}

void DockScreenRouter::show_only(const QStringList& ids) {
    if (!manager_)
        return;
    const bool prev_suppress = suppress_visibility_materialize_;
    suppress_visibility_materialize_ = true; // the caller builds the screens, once they are in place
    for (auto* dw : manager_->dockWidgetsMap()) {
        if (dw && !dw->isClosed() && !ids.contains(dw->objectName()))
            dw->toggleView(false);
    }
    for (const QString& id : ids) {
        auto* dw = dock_widgets_.value(id, nullptr);
        if (!dw || !dw->dockManager())
            continue;
        dw->toggleView(true);
        if (auto* tab = dw->tabWidget(); tab && tab->isHidden())
            tab->setVisible(true);
        retile_grid(dw);
    }
    suppress_visibility_materialize_ = prev_suppress;
    apply_ads_theme();
}

int DockScreenRouter::flush_all_screen_states() {
    int flushed = 0;
    // screens_ holds every MATERIALIZED screen widget (closed-but-not-yet-
    // dematerialised included). Synchronously persist each stateful one so a
    // tab that's still on screen at quit doesn't lose its config. Closed tabs
    // were already saved through the visibilityChanged(false) hide path.
    for (auto it = screens_.cbegin(); it != screens_.cend(); ++it) {
        auto* stateful = dynamic_cast<screens::IStatefulScreen*>(it.value());
        if (!stateful || !stateful->state_is_current())
            continue;
        const PanelInstanceId uuid = panel_uuid_for(it.key());
        if (!uuid.is_null())
            ScreenStateManager::instance().save_now_by_uuid_sync(stateful, uuid.to_string());
        else
            ScreenStateManager::instance().save_now_sync(stateful);
        ++flushed;
    }
    // Anything still inside the debounce window that is not an open panel of
    // this router (another window's screen, a non-panel IStatefulScreen) is
    // written now too — the async flush would race process exit.
    ScreenStateManager::instance().flush_pending_sync();
    LOG_DEBUG("DockRouter", QString("Screen states persisted count=%1").arg(flushed));
    return flushed;
}

bool DockScreenRouter::confirm_close() {
    // A question runs an event loop in which panels can come and go: look every
    // screen up again, and stop when the window itself is gone.
    const QPointer<DockScreenRouter> self = this;
    const QStringList ids = screens_.keys();
    for (const QString& id : ids) {
        auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screens_.value(id, nullptr));
        if (!stateful)
            continue;
        const bool ok = stateful->confirm_close();
        if (!self)
            return true;
        if (!ok) {
            LOG_DEBUG("DockRouter", QString("Window close refused by screen=%1").arg(id));
            return false;
        }
    }
    return true;
}

void DockScreenRouter::apply_ads_theme() {
    // ADS's CSS (build_ads_qss on CDockManager) handles all ADS widget styling.
    // This function ensures tab widgets and labels don't have stale widget-level
    // QSS that could interfere with ADS's CSS cascade, and forces hidden tabs
    // visible (they can get stuck hidden after ensure_all_registered()).
    for (auto* dw : manager_->dockWidgetsMap()) {
        if (auto* tab = dw->tabWidget()) {
            if (!tab->styleSheet().isEmpty())
                tab->setStyleSheet(QString());
            if (tab->isHidden() && !dw->isClosed())
                tab->setVisible(true);
            for (auto* lbl : tab->findChildren<QLabel*>()) {
                if (!lbl->styleSheet().isEmpty())
                    lbl->setStyleSheet(QString());
            }
        }
    }
}

} // namespace fincept
