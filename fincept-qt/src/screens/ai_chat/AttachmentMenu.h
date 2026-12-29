#pragma once
// AttachmentMenu.h — the user's own data for a message: portfolios, watchlists and open screens
// in a menu. Used by the composer and the context rail.

#include "screens/ai_chat/AiChatTypes.h"

#include <functional>

class QMenu;
class QWidget;

namespace fincept::screens::aichat {

/// Fill `menu` with everything of `kind` (Portfolio, Watchlist or Screen) there is. `from`: the
/// widget the menu belongs to; the screen it is on is not offered. GUI thread.
void fill_attachment_menu(QMenu* menu, Attachment::Kind kind, QWidget* from,
                          const std::function<void(const Attachment&)>& chosen);

/// Submenus for the three kinds, each filled when it opens.
void add_attachment_submenus(QMenu* menu, QWidget* from, const std::function<void(const Attachment&)>& chosen);

} // namespace fincept::screens::aichat
