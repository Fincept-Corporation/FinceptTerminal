#pragma once
// What a layout command has to ask before it can run (a name, which layout, a file),
// and the words of a row in a list of layouts. One place for the File menu, the command
// palette and the Launchpad.

#include "core/layout/LayoutCatalog.h"

#include <QCoreApplication>
#include <QString>

class QWidget;

namespace fincept {
struct CommandContext;
}

namespace fincept::ui {

class LayoutPrompts {
    Q_DECLARE_TR_FUNCTIONS(fincept::ui::LayoutPrompts)
  public:
    enum class Answer {
        NotNeeded, ///< nothing to ask: no layout command, or one that is complete as it is
        Given,     ///< the answers are in `ctx.args`
        Cancelled, ///< the user changed their mind: do not run the command
    };

    /// Ask what the action `action_id` ("layout.save", "layout.switch" …) needs.
    static Answer ask(const QString& action_id, QWidget* parent, CommandContext& ctx);

    /// "There is a layout named … already": true when the user wants it replaced.
    static bool confirm_replace(const QString& name, QWidget* parent);

    /// Two lines: the name, marked when it is the open layout, over its kind and date.
    static QString row_text(const LayoutCatalog::Entry& entry);
};

} // namespace fincept::ui
