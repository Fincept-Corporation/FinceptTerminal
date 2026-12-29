#include "core/keys/WindowCycler.h"

#include "app/DockScreenRouter.h"
#include "app/MonitorPickerDialog.h"
#include "app/WindowFrame.h"
#include "core/logging/Logger.h"
#include "core/window/WindowRegistry.h"

#include <QGuiApplication>
#include <QScreen>

#include <algorithm>

namespace fincept {

WindowCycler& WindowCycler::instance() {
    static WindowCycler s;
    return s;
}

void WindowCycler::register_window(WindowFrame* w) {
    WindowRegistry::instance().register_frame(w);
}

void WindowCycler::unregister_window(WindowFrame* w) {
    WindowRegistry::instance().unregister_frame(w);
}

WindowFrame* WindowCycler::current_focused() const {
    return WindowRegistry::instance().frame_in_use();
}

void WindowCycler::focus_window_by_index(int n) {
    const auto list = WindowRegistry::instance().frames();
    if (n < 0 || n >= list.size())
        return;
    list.at(n)->bring_to_front();
}

void WindowCycler::cycle_windows(bool forward) {
    const auto list = WindowRegistry::instance().frames();
    if (list.size() < 2)
        return;
    auto* current = current_focused();
    int idx = current ? list.indexOf(current) : -1;
    if (idx < 0)
        idx = 0;
    else
        idx = (idx + (forward ? 1 : -1) + list.size()) % list.size();
    list.at(idx)->bring_to_front();
}

void WindowCycler::cycle_panels_in_current_window(bool forward) {
    auto* w = current_focused();
    if (!w)
        return;
    if (auto* router = w->dock_router())
        router->cycle_focused_panel(forward);
}

WindowFrame* WindowCycler::new_window_on_next_monitor(bool empty) {
    // When more than one monitor is connected, ask the user which one. If
    // they cancel, no window is created. With a single monitor the picker
    // short-circuits and returns it directly. (Used by the toolbar action,
    // Ctrl+Shift+N, the Launchpad "New Window" button, and right-click
    // "Tear off into new window" — so the prompt covers all paths.)
    auto* src = current_focused();
    QScreen* target = MonitorPickerDialog::pick(src, src ? src->screen() : nullptr);
    if (!target)
        return nullptr;

    // A window that is given its identity leaves its panels to whoever opened it.
    auto* w = new WindowFrame(WindowFrame::next_window_id(), nullptr, empty ? WindowId::generate() : WindowId{});
    w->setAttribute(Qt::WA_DeleteOnClose);

    const QRect sg = target->availableGeometry();
    w->resize(sg.width() * 9 / 10, sg.height() * 9 / 10);
    w->move(sg.center() - w->rect().center());

    w->show();
    w->raise();
    w->activateWindow();
    return w;
}

void WindowCycler::move_current_window_to_monitor(int monitor_index) {
    const auto screens = QGuiApplication::screens();
    if (monitor_index < 0 || monitor_index >= screens.size()) {
        LOG_DEBUG("WindowCycler", QString("Ignoring move-to-monitor %1 — only %2 screen(s) connected")
                                      .arg(monitor_index)
                                      .arg(screens.size()));
        return;
    }
    auto* w = current_focused();
    if (!w)
        return;
    w->move_to_screen(screens.at(monitor_index));
}

} // namespace fincept
