#pragma once
// DiagnosticsFacts — the part of a diagnostics bundle that is known without reading files: versions, the
// state of the data, settings, installed Python packages. GUI thread; quick.

#include "core/diagnostics/DiagnosticsBundle.h"

namespace fincept::diagnostics {

QVector<File> facts();

/// Names that must not leave the computer (user, computer, accounts) and what stands for them.
QHash<QString, QString> known_names();

} // namespace fincept::diagnostics
