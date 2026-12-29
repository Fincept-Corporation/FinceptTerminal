#pragma once
// HealthFix.h — carries out what a HealthIssue offers. Used by the bottom bar's chip, the dashboard's
// Connection Health tile and Settings › Python Env.

#include "core/HealthRules.h"

class QWidget;

namespace fincept::ui {

/// `context` parents the dialogs. GUI thread.
void fix_health_issue(const HealthIssue& issue, QWidget* context);

/// The repair of the Python environment, with the questions it needs: whether to begin, and whether
/// programs that are running may be stopped. The outcome is told in a short message.
void repair_python_environment(QWidget* context);

} // namespace fincept::ui
