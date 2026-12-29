#pragma once
// ScreenReadout.h — a screen of the terminal as text, for a message to an AI model.
//
// The walk of ui_snapshot / ui_read (UiEngine.h), written for reading: headings, "name: value"
// lines and whole tables in Markdown, without refs and without the buttons. A field that holds a
// key or a password is left out altogether. A screen behind another tab is read as it last looked.
//
// Not a tool: only the terminal's own chat uses it, when the user asks. GUI thread only.
// Covered by tests/tst_screen_readout.cpp.

#include <QDateTime>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

namespace fincept::mcp::core {

struct OpenScreen {
    QPointer<QWidget> panel;
    QString id;            ///< "equity_research", "news#dup2"
    QString title;         ///< as on its tab
    bool in_front = false; ///< shown now, not behind another tab
};

/// The open screens but the one `from` is in: those of its window first, and of each window those
/// in front first.
QVector<OpenScreen> open_screens(QWidget* from);
/// One of them again, also when it moved to another window; null when it is no longer open.
QWidget* open_screen(const QString& id);

struct ScreenReadout {
    QString title;     ///< "Equity Research · AAPL"
    QString text;      ///< empty when there was nothing to read
    QDateTime read_at; ///< local time; invalid when nothing was read yet
};

/// Read the screen in `panel`. `done` is called once, later, never after `ctx` is gone; charts on
/// web pages answer from their own process, which can take some seconds.
void read_screen(QWidget* panel, QObject* ctx, std::function<void(const ScreenReadout& readout)> done);

} // namespace fincept::mcp::core
