#pragma once
// LeaveTerminal — the question before the terminal closes while it looks after live positions: stops
// and targets it has to act on itself, and live algos, rest until it is opened again.

class QWidget;

namespace fincept {

/// False: the user stays. Asks only when something would rest, and once for one closing.
bool may_leave_terminal(QWidget* parent);

} // namespace fincept
