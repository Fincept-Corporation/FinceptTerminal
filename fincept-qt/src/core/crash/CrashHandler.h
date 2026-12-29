#pragma once
// CrashHandler — what the terminal still does when it is about to die: write the log lines that were
// waiting, say in fincept.log what happened and where (exception, module + offset, the calls that led
// there), leave a note for the next start, and on Windows a memory dump. The system's own crash report
// still follows.
//
// Nothing in the handler allocates, and no lock is waited for longer than a moment: the heap may be the
// broken thing, and the crashed thread may hold any lock.
//
// Not everything can be told. Windows ends a process that has overwritten its own stack ("fail fast",
// 0xC0000409) without asking anybody, and a power cut or a kill leaves no note either: then
// last_session() is empty.

#include <QDateTime>
#include <QString>

#include <optional>

namespace fincept::crash {

/// Install the handler; notes and dumps go to `folder` (the newest few are kept). Once, first thing in
/// main(), before any Qt object is made.
void install(const QString& folder);

/// The logger has opened its file: from now on the last words go there.
void set_log_file(const QString& path);

/// Why the program is about to end itself. abort() alone would not tell.
void set_reason(const QString& reason);

/// How an earlier session crashed.
struct LastCrash {
    QDateTime at;
    QString what;    ///< "Access violation reading 0x10 (0xC0000005)"
    QString where;   ///< "Qt6Core.dll+0x16AE"; empty when not known
    QString version; ///< of the terminal that crashed
    QString note;    ///< file with everything that was noted
    QString dump;    ///< memory dump; may be gone or empty
};
/// Reads the note and puts it aside under a name of its own, so that it is told once.
std::optional<LastCrash> take_last();
/// take_last() as it was at the start of this session. GUI thread.
const std::optional<LastCrash>& last_session();

} // namespace fincept::crash
