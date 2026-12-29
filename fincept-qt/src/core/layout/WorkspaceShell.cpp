#include "core/layout/WorkspaceShell.h"

#include "app/TerminalShell.h"
#include "app/WindowFrame.h"
#include "core/identity/Uuid.h"
#include "core/layout/LayoutCatalog.h"
#include "core/layout/WorkspaceMatcher.h"
#include "core/logging/Logger.h"
#include "core/profile/ProfilePaths.h"
#include "core/screen/MonitorTopology.h"
#include "core/session/SessionManager.h"
#include "core/symbol/SymbolContext.h"
#include "core/window/WindowRegistry.h"
#include "storage/workspace/WorkspaceSnapshotRing.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPixmap>
#include <QScreen>
#include <QWindow>

#include <DockManager.h>
#include <algorithm>
#include <utility>

namespace fincept::layout {

namespace {
constexpr const char* kShellTag = "WorkspaceShell";

// Process-wide state — there is exactly one shell, so a file-scope cache
// is fine. Updated only on the UI thread.
QString g_current_name;
LayoutId g_current_id;
bool g_ws_arranged = false;       // see is_arranged()
bool g_ws_starting_fresh = false; // see start_fresh()

/// How many of the last automatic snapshots a start tries before it gives up on them.
constexpr int kWsSnapshotsTried = 5;

/// The one entry of the list of layouts keep_arrangement() writes.
LayoutId ws_kept_arrangement_id() {
    return LayoutId::from_name(QStringLiteral("layout.kept_arrangement"));
}

void ws_refresh_window_titles() {
    for (auto* frame : fincept::WindowRegistry::instance().frames()) {
        if (frame)
            frame->update_window_title();
    }
}

// L7: ensure restored geometry lands somewhere visible. If the saved rect
// has no overlap with any connected screen (e.g. external monitor was
// disconnected since the layout was saved, or DPI/topology shifted the
// geometry off-screen), recenter the window on the primary screen with
// the saved size preserved. Conservative: we only intervene when the rect
// is *entirely* off-screen — partially-visible windows are left alone so
// users with intentional overflow placements aren't disrupted.
QRect ensure_on_screen(const QRect& saved) {
    if (!saved.isValid() || saved.isEmpty())
        return saved;
    const auto screens = QGuiApplication::screens();
    for (auto* s : screens) {
        if (s && s->availableGeometry().intersects(saved))
            return saved;
    }
    auto* primary = QGuiApplication::primaryScreen();
    if (!primary)
        return saved; // headless / boot race — let Qt handle it
    const QRect avail = primary->availableGeometry();
    QSize sz = saved.size();
    // Clamp to the primary screen if the saved size is larger than the
    // current display (downsizing monitor case).
    if (sz.width() > avail.width())
        sz.setWidth(avail.width());
    if (sz.height() > avail.height())
        sz.setHeight(avail.height());
    return QRect(avail.center() - QPoint(sz.width() / 2, sz.height() / 2), sz);
}
} // namespace

QString WorkspaceShell::current_name() {
    return g_current_name;
}
LayoutId WorkspaceShell::current_id() {
    return g_current_id;
}

void WorkspaceShell::set_current(const LayoutId& id, const QString& name) {
    if (id.is_null()) {
        clear_current();
        return;
    }
    g_current_name = name;
    g_current_id = id;
    // Kept in the catalogue, so a start without a snapshot can find it.
    const auto pinned = LayoutCatalog::instance().set_last_loaded_id(id);
    if (pinned.is_err())
        LOG_WARN(kShellTag, QString("Failed to pin last_loaded_id: %1").arg(QString::fromStdString(pinned.error())));
    ws_refresh_window_titles();
}

void WorkspaceShell::clear_current() {
    g_current_name.clear();
    g_current_id = LayoutId{};
    ws_refresh_window_titles();
}

bool WorkspaceShell::is_arranged() {
    return g_ws_arranged;
}

Result<void> WorkspaceShell::start_fresh() {
    auto kept = keep_arrangement({});
    g_ws_starting_fresh = kept.is_ok();
    return kept;
}

bool WorkspaceShell::starting_fresh() {
    return g_ws_starting_fresh;
}

Workspace WorkspaceShell::capture(const QString& name, const QString& kind, const Workspace* previous) {
    Workspace w;
    if (previous) {
        // Preserve identity + variant history. Caller's intent: "save the
        // current state as a new variant of this workspace."
        w.id = previous->id;
        w.created_at_unix = previous->created_at_unix;
        w.variants = previous->variants;
        w.author = previous->author;
        w.description = previous->description;
        w.thumbnail_path = previous->thumbnail_path;
    } else {
        w.id = LayoutId::generate();
        w.created_at_unix = QDateTime::currentSecsSinceEpoch();
    }
    w.name = name;
    w.kind = kind;
    w.updated_at_unix = QDateTime::currentSecsSinceEpoch();
    w.schema_version = kWorkspaceVersion;
    if (kind == QLatin1String("auto")) {
        w.based_on = g_current_id;
        if (!g_ws_arranged)
            return w; // the windows do not show the session yet (see the header)
    }

    // Capture each frame's layout.
    const auto frames = fincept::WindowRegistry::instance().frames();
    for (auto* frame : frames) {
        if (!frame)
            continue;
        FrameLayout fl = frame->capture_layout();
        w.frames.append(fl);
    }

    // Capture / update the topology variant for the current monitor set.
    const MonitorTopologyKey current = fincept::MonitorTopology::current_key();
    WorkspaceVariant variant;
    variant.topology = current;
    for (auto* frame : frames) {
        if (!frame)
            continue;
        const WindowId id = frame->frame_uuid();
        variant.frame_geometries.insert(id, frame->geometry());
        if (auto* scr = frame->screen())
            variant.frame_screens.insert(id, fincept::MonitorTopology::stable_id(scr));
    }

    // Replace any existing variant for this exact topology, else append.
    bool replaced = false;
    for (int i = 0; i < w.variants.size(); ++i) {
        if (w.variants[i].topology == current) {
            w.variants[i] = variant;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        w.variants.append(variant);

    // Snapshot per-link-group SymbolContext (red/green/yellow links) so the
    // user's pinned symbols per group survive a layout switch / restart.
    // Stored opaquely under "symbol_context" — SymbolContext owns the schema.
    const QJsonObject ctx_json = SymbolContext::instance().to_json();
    const QByteArray ctx_bytes = QJsonDocument(ctx_json).toJson(QJsonDocument::Compact);
    w.link_state.insert(QStringLiteral("symbol_context"), ctx_bytes);

    // Phase L5: thumbnail capture. Grab the first live frame's dock area as
    // a 320×180 PNG under <profile>/layouts/thumbs/<uuid>.png. Path is
    // stored relative so the layouts dir can be moved without breaking
    // refs. Skipped silently if there's no live frame yet (capture from
    // Launchpad-only state) or if grab() returns null. Also skipped for
    // kind="auto" — those snapshots are throwaways trimmed by the ring,
    // and the per-call grab+scale+PNG write is the dominant cost in the
    // autosave hot path.
    if (kind != QStringLiteral("auto") && !frames.isEmpty() && frames.first()) {
        if (auto* dm = frames.first()->dock_manager()) {
            const QPixmap shot = dm->grab().scaled(320, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            if (!shot.isNull()) {
                const QString thumb_dir = ProfilePaths::layouts_dir() + "/thumbs";
                QDir().mkpath(thumb_dir);
                const QString thumb_rel = QStringLiteral("thumbs/%1.png").arg(w.id.to_string());
                const QString thumb_abs = ProfilePaths::layouts_dir() + "/" + thumb_rel;
                if (shot.save(thumb_abs, "PNG"))
                    w.thumbnail_path = thumb_rel;
            }
        }
    }

    LOG_DEBUG(kShellTag, QString("capture: '%1' (uuid=%2) → %3 frames, %4 variants, topology=%5")
                             .arg(name, w.id.to_string())
                             .arg(w.frames.size())
                             .arg(w.variants.size())
                             .arg(current.value));
    return w;
}

namespace {

/// Put the windows of `workspace` on screen. Returns how many were; 0: nothing changed.
int ws_apply_frames(const Workspace& workspace, Contents contents) {
    if (workspace.frames.isEmpty()) {
        LOG_DEBUG(kShellTag, QString("apply: workspace '%1' has no frames — nothing to do").arg(workspace.name));
        return 0;
    }

    // Match the workspace's variants against the current topology to pick
    // the best frame geometry set. Falls back to nullptr if no variant
    // matches; we then apply layouts without geometry hints (frames keep
    // their current size/position).
    const MonitorTopologyKey current = fincept::MonitorTopology::current_key();
    const WorkspaceVariant* variant = WorkspaceMatcher::match(workspace, current);

    LOG_DEBUG(kShellTag, QString("apply: '%1' (uuid=%2) → %3 frames; matched variant: %4")
                             .arg(workspace.name, workspace.id.to_string())
                             .arg(workspace.frames.size())
                             .arg(variant ? variant->topology.value : QStringLiteral("(none)")));

    int applied = 0;
    QList<fincept::WindowFrame*> free_windows; // open now, and none of the saved ones' own
    QHash<WindowId, fincept::WindowFrame*> own_windows;
    for (auto* f : fincept::WindowRegistry::instance().frames()) {
        if (!f)
            continue;
        const bool is_saved = std::any_of(workspace.frames.cbegin(), workspace.frames.cend(),
                                          [f](const FrameLayout& fl) { return fl.window_id == f->frame_uuid(); });
        if (is_saved)
            own_windows.insert(f->frame_uuid(), f);
        else
            free_windows.append(f);
    }
    // More windows than needed: the one the user works in shows what they opened.
    if (workspace.frames.size() - own_windows.size() < free_windows.size()) {
        const auto in_use = free_windows.indexOf(fincept::WindowRegistry::instance().frame_in_use());
        if (in_use > 0)
            free_windows.move(in_use, 0);
    }

    for (const auto& fl : workspace.frames) {
        // Its own window when that is open. Else reuse one no saved window
        // belongs to. Common after PIN unlock: main.cpp created the window with
        // a fresh UUID that doesn't match the saved workspace's frame UUID.
        // Without this, apply() spawns a duplicate window.
        fincept::WindowFrame* target = own_windows.take(fl.window_id);
        if (!target && !free_windows.isEmpty())
            target = free_windows.takeFirst();
        const bool spawned = !target;
        if (spawned) {
            // No existing frame to reuse — genuinely need a new window.
            target = new fincept::WindowFrame(fincept::WindowFrame::next_window_id(),
                                              /*parent=*/nullptr,
                                              /*adopted_uuid=*/fl.window_id);
            target->setAttribute(Qt::WA_DeleteOnClose);
            target->show();
        }

        // Apply geometry from the matched variant — but ONLY when we just
        // spawned the frame. For an already-live frame the user is looking
        // at, its position was set by the WindowFrame constructor's
        // QSettings restore (and the user may have moved it). Re-applying
        // the workspace's saved screen here teleports the window mid-
        // session — e.g. on PIN unlock, load_last_or_default() runs and
        // would yank the window from monitor 1 (where the lock screen sat)
        // to monitor 2 (where the snapshot says it lived last). The user
        // experiences this as the app "jumping" to another monitor.
        //
        // Freshly-spawned frames need the geometry hint because their
        // constructor had no QSettings row for the adopted UUID.
        if (variant && spawned) {
            const auto scr_it = variant->frame_screens.constFind(fl.window_id);
            if (scr_it != variant->frame_screens.constEnd()) {
                if (QScreen* saved_screen = fincept::MonitorTopology::find_screen_by_stable_id(scr_it.value())) {
                    if (auto* win = target->windowHandle()) {
                        if (win->screen() != saved_screen)
                            win->setScreen(saved_screen);
                    } else {
                        // No QWindow yet (frame not shown). Move to the
                        // saved screen's available area as a best-effort
                        // hint; the geometry call below refines this.
                        target->move(saved_screen->availableGeometry().topLeft());
                    }
                }
            }
            const auto geo_it = variant->frame_geometries.constFind(fl.window_id);
            if (geo_it != variant->frame_geometries.constEnd())
                target->setGeometry(ensure_on_screen(geo_it.value()));
        }

        if (target->apply_layout(fl, contents, workspace.updated_at_unix)) {
            ++applied;
        } else if (spawned) {
            // An empty window nobody asked for.
            target->hide();
            target->deleteLater();
        }
    }

    LOG_INFO(kShellTag, logf("Workspace applied", {{"name", workspace.name},
                                                   {"kind", workspace.kind},
                                                   {"frames_restored", applied},
                                                   {"frames_total", workspace.frames.size()}}));
    if (applied == 0)
        return 0;
    g_ws_arranged = true;

    // Restore SymbolContext if the workspace carried one. Empty / missing
    // is fine (older workspaces saved before Phase 5 shipped).
    const auto ctx_it = workspace.link_state.constFind(QStringLiteral("symbol_context"));
    if (ctx_it != workspace.link_state.constEnd() && !ctx_it.value().isEmpty()) {
        QJsonParseError err{};
        const auto ctx_doc = QJsonDocument::fromJson(ctx_it.value(), &err);
        if (err.error == QJsonParseError::NoError && ctx_doc.isObject())
            SymbolContext::instance().from_json(ctx_doc.object());
        else
            LOG_WARN(kShellTag, logf("Workspace symbol context could not be restored",
                                     {{"name", workspace.name}, {"error", err.errorString()}}));
    }

    // The layout that is open from now on: this one, or for an automatic copy the
    // one that was open when it was taken — an older build did not record that;
    // it had always loaded the layout it had pinned. One that is not in the list
    // (a template an agent applied, a layout deleted since) cannot be saved into.
    LayoutId open_id = workspace.id;
    if (workspace.kind == QLatin1String("auto")) {
        if (workspace.based_on) {
            open_id = *workspace.based_on;
        } else {
            const auto last = LayoutCatalog::instance().last_loaded_id();
            open_id = last.is_ok() ? last.value() : LayoutId{};
        }
    }
    const auto entry = LayoutCatalog::instance().find(open_id);
    if (entry && entry->kind != QLatin1String("auto"))
        WorkspaceShell::set_current(entry->id, entry->name);
    else
        WorkspaceShell::clear_current();
    return applied;
}

bool ws_has_panels(const Workspace& w) {
    return std::any_of(w.frames.cbegin(), w.frames.cend(), [](const FrameLayout& f) { return !f.panels.isEmpty(); });
}

/// Hand the last automatic snapshots to `use`, newest first, until it returns true.
/// False when it never did.
template <typename Use>
bool ws_use_newest_snapshot(Use&& use) {
    // The shell owns the ring; it is gone during early init and shutdown.
    auto* ring = TerminalShell::instance().snapshot_ring();
    if (!ring)
        return false;
    const auto snaps = ring->latest_auto(kWsSnapshotsTried);
    if (snaps.is_err()) {
        LOG_WARN(kShellTag,
                 logf("Automatic snapshots could not be listed", {{"error", QString::fromStdString(snaps.error())}}));
        return false;
    }
    for (const auto& snap : snaps.value()) {
        const auto payload = ring->load_payload(snap.snapshot_id);
        if (payload.is_err()) {
            LOG_WARN(kShellTag, logf("Workspace auto snapshot could not be read",
                                     {{"error", QString::fromStdString(payload.error())}}));
            continue;
        }
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(payload.value(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            LOG_WARN(kShellTag, logf("Workspace auto snapshot could not be parsed", {{"error", err.errorString()}}));
            continue;
        }
        Workspace w = Workspace::from_json(doc.object());
        w.kind = QStringLiteral("auto"); // whatever it says: it is no layout of the list
        if (use(w))
            return true;
    }
    return false;
}

int ws_restore_last_session() {
    // Step 1: the last session, from the newest automatic snapshot that can be used.
    int restored = 0;
    const bool resumed = ws_use_newest_snapshot([&restored](const Workspace& w) {
        restored = ws_apply_frames(w, Contents::Latest);
        return restored > 0;
    });
    if (resumed) {
        LOG_INFO(kShellTag, logf("Workspace restored", {{"source", "auto_snapshot"}, {"frames", restored}}));
        return restored;
    }

    // Step 2: no usable snapshot: the layout opened last. If its file is gone,
    // log + fall through.
    const auto last = LayoutCatalog::instance().last_loaded_id();
    if (last.is_ok() && !last.value().is_null()) {
        const auto wr = LayoutCatalog::instance().load_workspace(last.value());
        if (wr.is_ok()) {
            const int n = ws_apply_frames(wr.value(), Contents::AsSaved);
            LOG_INFO(kShellTag,
                     logf("Workspace restored", {{"source", "last"}, {"name", wr.value().name}, {"frames", n}}));
            return n;
        }
        // The error text carries the file path: scrubbed (home folder -> ~).
        LOG_WARN(kShellTag, logf("Last loaded workspace could not be read",
                                 {{"layout", last.value().to_string()},
                                  {"error", log_scrub(QString::fromStdString(wr.error()))}}));
    }

    LOG_DEBUG(kShellTag, "load_last_or_default: nothing to restore (first run / fresh profile)");
    return 0;
}

} // namespace

int WorkspaceShell::load_last_or_default() {
    if (!std::exchange(g_ws_starting_fresh, false))
        return continue_last_session();
    LOG_INFO(kShellTag, "Session started without the last one's windows");
    g_ws_arranged = true;
    return 0;
}

int WorkspaceShell::continue_last_session() {
    g_ws_starting_fresh = false;
    const int restored = ws_restore_last_session();
    g_ws_arranged = true;
    return restored;
}

int WorkspaceShell::apply(const Workspace& workspace, Contents contents) {
    if (workspace.frames.isEmpty()) {
        LOG_DEBUG(kShellTag, QString("apply: workspace '%1' has no frames — nothing to do").arg(workspace.name));
        return 0;
    }
    // Something is opened over the windows in use: what they show can be had back.
    // The kept entry itself can be opened too, to go back; it then changes places.
    if (contents == Contents::AsSaved) {
        const auto kept = keep_arrangement(workspace.id == ws_kept_arrangement_id()
                                               ? tr("Windows before going back")
                                               : tr("Windows before opening \"%1\"").arg(workspace.name));
        // The layout asked for opens all the same: the automatic snapshot still has them.
        if (kept.is_err())
            LOG_WARN(kShellTag, logf("Present windows could not be kept",
                                     {{"error", log_scrub(QString::fromStdString(kept.error()))}}));
    }
    const int applied = ws_apply_frames(workspace, contents);
    // The snapshot follows at once: after a crash the session goes on from what was
    // opened, not from what it replaced.
    if (applied > 0 && contents == Contents::AsSaved)
        SessionManager::instance().flush_snapshot_now();
    return applied;
}

Result<void> WorkspaceShell::open(const LayoutId& id) {
    const auto fail = [](const QString& reason) { return Result<void>::err(reason.toStdString()); };
    const auto stored = LayoutCatalog::instance().load_workspace(id);
    if (stored.is_err())
        return fail(tr("The layout could not be read. %1").arg(QString::fromStdString(stored.error())));
    const Workspace& w = stored.value();
    if (w.frames.isEmpty())
        return fail(tr("Nothing has been saved in the layout \"%1\" yet. Set up the windows as you want them, then "
                       "use File > Save Layout As… with this name.")
                        .arg(w.name));
    const int applied = apply(w);
    if (applied == 0)
        return fail(tr("The layout \"%1\" could not be opened. What is on screen has not changed.").arg(w.name));
    if (applied < w.frames.size())
        return fail(tr("%1 of the %2 windows of the layout \"%3\" could be opened.")
                        .arg(applied)
                        .arg(w.frames.size())
                        .arg(w.name));
    return Result<void>::ok();
}

Result<void> WorkspaceShell::keep_arrangement(const QString& label) {
    Workspace w = capture(label, QStringLiteral("auto"));
    if (w.frames.isEmpty()) {
        ws_use_newest_snapshot([&w](const Workspace& last) {
            if (ws_has_panels(last))
                w = last;
            return ws_has_panels(last);
        });
        w.name = tr("Last session");
    }
    if (!ws_has_panels(w))
        return Result<void>::ok();
    w.id = ws_kept_arrangement_id();
    const auto saved = LayoutCatalog::instance().save_workspace(w);
    return saved.is_ok() ? Result<void>::ok() : Result<void>::err(saved.error());
}

Result<LayoutId> WorkspaceShell::save_current() {
    if (g_current_id.is_null())
        return Result<LayoutId>::err(tr("No layout is open.").toStdString());
    auto& catalog = LayoutCatalog::instance();
    // By its id, not its name: that is the layout the user sees as open. When its file is
    // gone or damaged it is written again under the same id and name.
    Workspace previous;
    if (const auto stored = catalog.load_workspace(g_current_id); stored.is_ok()) {
        previous = stored.value();
    } else {
        LOG_WARN(kShellTag, logf("Open layout could not be read, it is written anew",
                                 {{"layout", g_current_id.to_string()},
                                  {"error", log_scrub(QString::fromStdString(stored.error()))}}));
        previous.id = g_current_id;
        previous.created_at_unix = QDateTime::currentSecsSinceEpoch();
    }
    const Workspace w = capture(g_current_name, QStringLiteral("user"), &previous);
    const auto saved = catalog.save_workspace(w);
    if (saved.is_ok())
        set_current(saved.value(), w.name);
    return saved;
}

Result<LayoutId> WorkspaceShell::save_as(const QString& name) {
    const QString wanted = name.trimmed();
    if (wanted.isEmpty())
        return Result<LayoutId>::err(tr("Give the layout a name.").toStdString());
    auto& catalog = LayoutCatalog::instance();
    // The layout of that name is replaced, not joined by a second one nobody can tell apart.
    Workspace previous;
    const LayoutId same = catalog.find_by_name(wanted);
    if (!same.is_null()) {
        if (const auto stored = catalog.load_workspace(same); stored.is_ok()) {
            previous = stored.value();
        } else {
            previous.id = same;
            previous.created_at_unix = QDateTime::currentSecsSinceEpoch();
        }
    }
    const Workspace w = capture(wanted, QStringLiteral("user"), same.is_null() ? nullptr : &previous);
    const auto saved = catalog.save_workspace(w);
    if (saved.is_ok())
        set_current(saved.value(), w.name);
    return saved;
}

} // namespace fincept::layout
