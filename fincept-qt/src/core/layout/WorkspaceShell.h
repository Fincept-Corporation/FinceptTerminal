#pragma once
#include "core/identity/Uuid.h"
#include "core/layout/LayoutTypes.h"
#include "core/layout/PanelContents.h"
#include "core/result/Result.h"

#include <QCoreApplication>
#include <QString>

namespace fincept::layout {

/// Phase 6 final: shell-level Workspace capture/apply helpers.
///
/// These walk `WindowRegistry` (every live `WindowFrame`) and either
/// gather their `FrameLayout`s into a `Workspace`, or take a saved
/// `Workspace` and apply each of its FrameLayouts to existing or
/// freshly-spawned frames.
///
/// `capture` also captures the current monitor topology and stores
/// per-frame geometry into a `WorkspaceVariant`, so the workspace
/// becomes self-contained for the desk-vs-laptop variant matcher
/// (decision 4.5).
///
/// `apply` consults `WorkspaceMatcher::match` to pick the variant that
/// best fits the current monitor topology, then applies frame
/// geometries from that variant after each frame's `apply_layout`
/// finishes restoring its dock contents.
///
/// What a user can rely on:
///   * The terminal starts where it was left: the arrangement, and what each
///     panel showed, come from the last session (its automatic snapshot), not
///     from the layout that was open. That layout stays "open": its name is in
///     the title, and Save updates it.
///   * A saved layout changes only when the user saves it.
///   * Opening a layout shows it as it was saved, contents included. What was on
///     screen before is kept as one entry in the list of layouts.
///   * A layout covers every window: Save stores all that is on screen. Windows an
///     opened layout does not know stay as they are.
class WorkspaceShell {
    Q_DECLARE_TR_FUNCTIONS(fincept::layout::WorkspaceShell)
  public:
    /// Capture the current shell state into a `Workspace`. The returned
    /// Workspace gets a fresh UUID + updated_at timestamp and a
    /// `WorkspaceVariant` for the current monitor topology.
    ///
    /// `name` and `kind` populate the Workspace metadata. If `previous`
    /// is provided, its UUID + variants list are preserved (so adding
    /// a new variant for a different monitor topology doesn't lose the
    /// existing variants).
    ///
    /// Of kind "auto" it holds no frames until the session's windows are set up
    /// (is_arranged()): a window closed on the lock screen must not replace the
    /// last session's snapshot with an empty one.
    static Workspace capture(const QString& name, const QString& kind = "user", const Workspace* previous = nullptr);

    /// Open a Workspace: somebody asked for it. What is on screen now is kept as
    /// an entry in the list of layouts first (keep_arrangement()). Walks the
    /// workspace's frames, reuses existing frames where window UUIDs match, spawns
    /// new frames otherwise. Each frame's apply_layout restores dock
    /// contents. The matched WorkspaceVariant (via WorkspaceMatcher)
    /// supplies frame geometries. `contents`: what its panels show (PanelContents.h).
    ///
    /// Returns the number of frames successfully applied; 0: nothing changed.
    static int apply(const Workspace& workspace, Contents contents = Contents::AsSaved);

    /// Open the layout `id` of the list. The error tells the user why it could not
    /// be opened, or that only some of its windows were.
    static Result<void> open(const LayoutId& id);

    /// Name of the saved layout that is open: the one opened or saved last, in
    /// this session or the one it goes on from. Empty when there is none.
    /// Drives the title bar suffix.
    static QString current_name();

    /// UUID of that layout, null when there is none. Drives the toolbar's
    /// "Save Layout" (vs "Save Layout As…") decision.
    static LayoutId current_id();

    /// The saved layout `id` is open from now on: in the titles, for Save, and
    /// when the terminal starts without a snapshot.
    static void set_current(const LayoutId& id, const QString& name);

    /// No layout is open any more (`current_name` / `current_id`). Called by
    /// `LayoutCatalog::remove_layout` when the
    /// deleted layout is the currently-loaded one (so the title bar suffix
    /// and the toolbar's Save-vs-Save-As decision don't keep pointing at a
    /// dead UUID), and by `TerminalShell::shutdown` for hygiene.
    static void clear_current();

    /// Save what is on screen into the layout that is open. An error when none is.
    static Result<LayoutId> save_current();

    /// Save what is on screen as the layout `name` and make it the open one. A
    /// layout of that name is replaced: asking first is the caller's part.
    static Result<LayoutId> save_as(const QString& name);

    /// Keep what is on screen as the one entry "`label`" of kind "auto" in the
    /// list of layouts, in place of the one kept before. With no window open that
    /// is the last session, from its automatic snapshot, under a name that says
    /// so. Having nothing to keep is no error.
    static Result<void> keep_arrangement(const QString& label);

    /// Set up the windows at the start of a session. Tries, in order:
    ///   1. the most recent readable `kind='auto'` snapshot from the
    ///      `TerminalShell::snapshot_ring()`: the last session goes on;
    ///   2. `LayoutCatalog::last_loaded_id()`: the layout opened last;
    ///   3. No-op (first run / fresh profile — Launchpad's template picker
    ///      handles this case).
    /// Returns the number of frames restored (0 if nothing restored).
    /// Safe to call before any frame exists; will spawn frames as needed.
    static int load_last_or_default();

    /// The same when the user asks for it ("Continue from last session"): also
    /// after they had chosen to start without it.
    static int continue_last_session();

    /// The windows of this session are set up: a layout was applied, or
    /// load_last_or_default() has run.
    static bool is_arranged();

    /// Start this session without the last one's windows and panels: neither a
    /// snapshot nor the last layout nor the windows' own dock layouts are
    /// restored. The last session goes into the list of layouts first
    /// (keep_arrangement()); when that fails, nothing is changed. Ends with
    /// load_last_or_default(). Call before the first window.
    static Result<void> start_fresh();
    static bool starting_fresh();
};

} // namespace fincept::layout
