#include "core/crash/CrashHandler.h"

#include "core/logging/Logger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <string>

#ifdef _WIN32
#    include <windows.h>
// dbghelp.h MUST come after windows.h
#    include <dbghelp.h>

#    pragma comment(lib, "dbghelp.lib")

// These NTSTATUS values are the exception codes we care about for crash
// capture. Windows SDK only exposes them via <ntstatus.h>, which conflicts
// with <winnt.h> in the same TU. Define them locally.
#    ifndef STATUS_HEAP_CORRUPTION
#        define STATUS_HEAP_CORRUPTION ((DWORD)0xC0000374L)
#    endif
#    ifndef STATUS_FATAL_APP_EXIT
#        define STATUS_FATAL_APP_EXIT ((DWORD)0x40000015L)
#    endif
#else
#    include <dlfcn.h>
#    include <fcntl.h>
#    include <pthread.h>
#    include <signal.h>
#    include <sys/syscall.h>
#    include <sys/ucontext.h>
#    include <time.h>
#    include <unistd.h>
#    if __has_include(<execinfo.h>)
#        include <execinfo.h>
#        define FINCEPT_HAS_BACKTRACE 1
#    endif
#endif

#ifndef FINCEPT_VERSION_STRING
#    define FINCEPT_VERSION_STRING "?"
#endif

namespace fincept::crash {

namespace {

/// Dumps (up to 70 MB each) and notes that stay.
constexpr int crh_kKeep = 5;
/// Exceptions that may yet be handled: a process that lives with them must not fill the disk.
constexpr int crh_kReportsPerRun = 3;
constexpr int crh_kFrames = 32;
constexpr size_t crh_kPathLen = 1024;

// Everything the handler needs is prepared by install(): it may not allocate.
#ifdef _WIN32
using PathChar = wchar_t;
#else
using PathChar = char;
#endif
PathChar g_folder[crh_kPathLen] = {0};
PathChar g_note[crh_kPathLen] = {0};
PathChar g_log[crh_kPathLen] = {0}; ///< empty until the logger has a file
char g_reason[512] = {0};           ///< why the program ends itself

std::atomic<int> g_reports{0};
std::atomic_flag g_at_work = ATOMIC_FLAG_INIT;
std::atomic<uint64_t> g_writer{0}; ///< thread that writes the report

/// Text in a fixed buffer.
class Text {
  public:
    Text& clear() {
        n_ = 0;
        buf_[0] = 0;
        return *this;
    }
    Text& add(const char* s) {
        while (s && *s && n_ < sizeof(buf_) - 1)
            buf_[n_++] = *s++;
        buf_[n_] = 0;
        return *this;
    }
    Text& number(uint64_t v, unsigned base = 10) {
        char digits[24];
        size_t n = sizeof(digits) - 1;
        digits[n] = 0;
        do {
            digits[--n] = "0123456789ABCDEF"[v % base];
            v /= base;
        } while (v > 0 && n > 0);
        return add(digits + n);
    }
    Text& hex(uint64_t v) { return add("0x").number(v, 16); }
    const char* data() const { return buf_; }
    size_t size() const { return n_; }

  private:
    char buf_[4096] = {0};
    size_t n_ = 0;
};
// Not on the stack: that may be what ran out.
Text g_what, g_where, g_stack, g_text;
char g_lines[10'000];
const void* g_frames[crh_kFrames] = {nullptr}; ///< the calls that led there, innermost first
int g_frame_count = 0;

// ── Files, by the system's calls ─────────────────────────────────────────────

#ifdef _WIN32
void write_file(const wchar_t* path, bool append, const char* data, size_t size) {
    const HANDLE f = CreateFileW(path, append ? FILE_APPEND_DATA : GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(f, data, static_cast<DWORD>(size), &written, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
}
uint64_t this_thread() {
    return GetCurrentThreadId();
}
void pause_10_ms() {
    Sleep(10);
}
#else
void write_file(const char* path, bool append, const char* data, size_t size) {
    const int f = ::open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0600);
    if (f < 0)
        return;
    while (size > 0) {
        const ssize_t n = ::write(f, data, size);
        if (n <= 0)
            break;
        data += n;
        size -= static_cast<size_t>(n);
    }
    ::fsync(f);
    ::close(f);
}
uint64_t this_thread() {
#    ifdef __APPLE__
    uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return id;
#    else
    return static_cast<uint64_t>(::syscall(SYS_gettid));
#    endif
}
void pause_10_ms() {
    const timespec t{0, 10'000'000};
    nanosleep(&t, nullptr);
}
#endif

/// "Qt6Core.dll+0x16AE"; the plain address outside every module.
void add_place(Text& out, const void* address) {
    const auto at = reinterpret_cast<uintptr_t>(address);
#ifdef _WIN32
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &module) &&
        module) {
        static wchar_t path[crh_kPathLen];
        static char name[crh_kPathLen];
        const DWORD n = GetModuleFileNameW(module, path, crh_kPathLen);
        const wchar_t* base = path;
        for (DWORD i = 0; i < n; ++i)
            base = path[i] == L'\\' ? path + i + 1 : base;
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, base, -1, name, sizeof(name) - 1, nullptr, nullptr);
        out.add(bytes > 0 ? name : "?").add("+").hex(at - reinterpret_cast<uintptr_t>(module));
        return;
    }
#else
    Dl_info info{};
    if (dladdr(address, &info) != 0 && info.dli_fname) {
        const char* slash = std::strrchr(info.dli_fname, '/');
        out.add(slash ? slash + 1 : info.dli_fname).add("+").hex(at - reinterpret_cast<uintptr_t>(info.dli_fbase));
        return;
    }
#endif
    out.hex(at);
}

/// The log gets the lines that were waiting and what is in g_what and g_frames; the folder gets the note.
/// `thread`: the one that crashed. `where`: the instruction, null when that says nothing.
void leave_word(uint64_t thread, const void* where, const char* dump) {
    g_where.clear();
    if (where)
        add_place(g_where, where);
    g_stack.clear();
    for (int i = 0; i < g_frame_count; ++i)
        add_place(g_stack.add(i > 0 ? " " : ""), g_frames[i]);

    if (g_log[0]) {
        auto& log = Logger::instance();
        g_text.clear().add(g_what.data());
        if (g_where.size() > 0)
            g_text.add(" where=").add(g_where.data());
        g_text.add(" thread=").number(thread).add(" version=" FINCEPT_VERSION_STRING);
        qsizetype n = log.crash_line(g_lines, sizeof(g_lines), g_text.data());
        if (g_stack.size() > 0) {
            g_text.clear().add("Calls, innermost first: ").add(g_stack.data());
            n += log.crash_line(g_lines + n, static_cast<qsizetype>(sizeof(g_lines)) - n, g_text.data());
        }
        if (!log.last_words(g_lines, n))
            write_file(g_log, /*append=*/true, g_lines, static_cast<size_t>(n));
    }
    g_text.clear().add("time=").number(static_cast<uint64_t>(std::time(nullptr)));
    g_text.add("\nversion=" FINCEPT_VERSION_STRING "\nwhat=").add(g_what.data());
    g_text.add("\nwhere=").add(g_where.data()).add("\ndump=").add(dump);
    g_text.add("\nstack=").add(g_stack.data()).add("\n");
    write_file(g_note, /*append=*/false, g_text.data(), g_text.size());
}

/// False when there is nothing to write: enough has been written, or another thread crashed a moment ago.
/// Its report comes first, so wait for it: the end of this thread may be the end of the process.
bool begin_report(bool fatal) {
    if (g_folder[0] == 0)
        return false;
    if (g_at_work.test_and_set()) {
        if (this_thread() != g_writer.load())
            for (int i = 0; i < 2000 && g_at_work.test(); ++i)
                pause_10_ms();
        return false;
    }
    if (fatal || g_reports.fetch_add(1) < crh_kReportsPerRun)
        return true;
    g_at_work.clear();
    return false;
}

/// On one line: the note and the log are read line by line.
void keep_reason(const char* prefix, const char* text) {
    size_t n = 0;
    for (const char* part : {prefix, text})
        for (; part && *part && n + 1 < sizeof(g_reason); ++part)
            g_reason[n++] = static_cast<unsigned char>(*part) < 0x20 ? ' ' : *part;
    g_reason[n] = 0;
}

/// The exception this thread is dealing with, if any.
void keep_current_exception() {
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            keep_reason("Uncaught C++ exception: ", x.what());
        } catch (...) {
            keep_reason("Uncaught C++ exception", "");
        }
    }
}

[[noreturn]] void on_terminate() {
    // Reached with an exception nobody catches, or with one that leaves a function that may throw none.
    keep_current_exception();
    std::abort();
}

/// abort() was called: by on_terminate(), by qFatal(), by a library.
void describe_abort() {
    g_what.clear().add(g_reason[0] ? g_reason : "The program called abort()");
}

#ifdef _WIN32

// ── Windows ──────────────────────────────────────────────────────────────────
// Windows Error Reporting may write a dump of its own, but only when the user has it enabled, and it is
// hard to retrieve. Ours has a known place and name; WER still gets its turn (EXCEPTION_CONTINUE_SEARCH).

constexpr DWORD crh_kCppException = 0xE06D7363;    // "msc"
constexpr DWORD crh_kInvalidArgument = 0xE0000001; // ours, see install_platform()

HANDLE g_wanted = nullptr, g_done = nullptr, g_reporter = nullptr;
EXCEPTION_POINTERS* g_exception = nullptr;
DWORD g_crashed_thread = 0;
wchar_t g_dump[crh_kPathLen] = {0};
std::atomic<bool> g_fatal{false}; ///< the process does not survive the exception
std::atomic<const void*> g_last_address{nullptr};

/// Reads what may be broken itself: if `f` fails, only `f` ends.
void guarded(void (*f)()) {
    __try {
        f();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

const char* name_of(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
            return "Access violation";
        case EXCEPTION_STACK_OVERFLOW:
            return "Stack overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION:
            return "Illegal instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
            return "Division by zero";
        case EXCEPTION_PRIV_INSTRUCTION:
            return "Privileged instruction";
        case EXCEPTION_IN_PAGE_ERROR:
            return "A file of the program could not be read";
        case STATUS_HEAP_CORRUPTION:
            return "Heap corruption";
        case crh_kCppException:
            return "Uncaught C++ exception";
        case crh_kInvalidArgument:
            return "Invalid argument to a C runtime function";
        default:
            return "Exception";
    }
}

/// what() of a thrown object that is a std::exception.
/// https://devblogs.microsoft.com/oldnewthing/20100730-00/?p=13273
const char* thrown_text(const EXCEPTION_RECORD& r) {
#    ifdef _WIN64
    if (r.NumberParameters < 4 || !r.ExceptionInformation[2])
        return nullptr;
    const ULONG_PTR base = r.ExceptionInformation[3];
    const auto at = [base](int offset) { return reinterpret_cast<const int*>(base + static_cast<unsigned>(offset)); };
    const int* types = at(reinterpret_cast<const int*>(r.ExceptionInformation[2])[3]);
    for (int i = 1; i <= types[0]; ++i) { // the class and its bases
        const int* type = at(types[i]);   // flags, descriptor, offset in the object, …
        const auto* name = reinterpret_cast<const char*>(at(type[1])) + 2 * sizeof(void*);
        if (std::strcmp(name, ".?AVexception@std@@") == 0)
            return reinterpret_cast<const std::exception*>(r.ExceptionInformation[1] + type[2])->what();
    }
#    else
    (void)r;
#    endif
    return nullptr;
}

void describe() {
    const EXCEPTION_RECORD& r = *g_exception->ExceptionRecord;
    if (r.ExceptionCode == STATUS_FATAL_APP_EXIT) {
        describe_abort();
        return;
    }
    g_what.clear().add(name_of(r.ExceptionCode));
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
        const ULONG_PTR how = r.ExceptionInformation[0];
        g_what.add(how == 0 ? " reading " : how == 1 ? " writing " : " executing ").hex(r.ExceptionInformation[1]);
    } else if (r.ExceptionCode == crh_kCppException) {
        if (const char* text = thrown_text(r)) {
            keep_reason(": ", text);
            g_what.add(g_reason);
        }
    }
    g_what.add(" (").hex(r.ExceptionCode).add(")");
}

void walk_stack() {
    g_frame_count = 0;
#    ifdef _M_X64
    static CONTEXT c; // over 1 KB
    c = *g_exception->ContextRecord;
    while (g_frame_count < crh_kFrames && (c.Rip || g_frame_count == 0)) {
        g_frames[g_frame_count++] = reinterpret_cast<const void*>(c.Rip);
        DWORD64 base = 0;
        if (auto* function = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) {
            void* data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, function, &c, &data, &frame, nullptr);
        } else { // a function without a frame, or a call into nowhere: the way back is on top of the stack
            c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp);
            c.Rsp += sizeof(DWORD64);
        }
    }
#    endif
}

void write_dump() {
    const HANDLE file = CreateFileW(g_dump, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    MINIDUMP_EXCEPTION_INFORMATION mei = {};
    mei.ThreadId = g_crashed_thread;
    mei.ExceptionPointers = g_exception;
    mei.ClientPointers = FALSE;
    // Enough for a usable stack and its variables in WinDbg without a dump of gigabytes.
    const MINIDUMP_TYPE type =
        static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithThreadInfo |
                                   MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithUnloadedModules);
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &mei, nullptr, nullptr);
    CloseHandle(file);
}

void write_report() {
    g_writer.store(this_thread());
    guarded(describe);
    guarded(walk_stack);
    const void* where = g_exception->ExceptionRecord->ExceptionAddress;
    if (const DWORD code = g_exception->ExceptionRecord->ExceptionCode; code == crh_kCppException)
        where = g_frame_count > 2 ? g_frames[2] : nullptr; // behind RaiseException and _CxxThrowException
    else if (code == STATUS_FATAL_APP_EXIT || code == crh_kInvalidArgument)
        where = nullptr; // always the same place in the runtime

    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[64] = {0};
    // _snprintf_s / _snwprintf_s write to the buffer given and do not allocate for these formats.
    _snprintf_s(name, _TRUNCATE, "crash_%04d%02d%02d_%02d%02d%02d_%lu.dmp", st.wYear, st.wMonth, st.wDay, st.wHour,
                st.wMinute, st.wSecond, GetCurrentProcessId());
    _snwprintf_s(g_dump, _TRUNCATE, L"%s\\%hs", g_folder, name);
    leave_word(g_crashed_thread, where, name);
    write_dump();
}

/// Waits from the start for something to report. The crashed thread may have no stack left for it.
DWORD WINAPI reporter(LPVOID) {
    bool undecided = false; // nobody has said yet whether the process survives
    for (;;) {
        if (WaitForSingleObject(g_wanted, undecided ? 10'000 : INFINITE) == WAIT_OBJECT_0) {
            write_report();
            undecided = true;
            SetEvent(g_done);
            continue;
        }
        undecided = false;
        if (g_fatal.load())
            continue;
        // Still here: the code it happened in has dealt with it (graphics drivers do that). No crash then.
        DeleteFileW(g_note);
        DeleteFileW(g_dump);
        LOG_INFO("Crash", "The exception was handled where it happened, the session goes on");
    }
}

void report(EXCEPTION_POINTERS* ep, bool fatal) {
    if (fatal)
        g_fatal.store(true);
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord || !begin_report(fatal))
        return;
    g_exception = ep;
    g_crashed_thread = GetCurrentThreadId();
    g_last_address.store(ep->ExceptionRecord->ExceptionAddress);
    ResetEvent(g_done);
    SetEvent(g_wanted);
    // Gone already when the process is on its way out: then this thread has to do it.
    const HANDLE either[] = {g_done, g_reporter};
    const DWORD r = WaitForMultipleObjects(2, either, FALSE, 30'000);
    if (r != WAIT_OBJECT_0 && r != WAIT_TIMEOUT)
        write_report();
    g_at_work.clear();
}

LONG WINAPI unhandled_exception_filter(EXCEPTION_POINTERS* ep) {
    // The vectored handler below has reported most of them already.
    g_fatal.store(true);
    if (!ep || !ep->ExceptionRecord || ep->ExceptionRecord->ExceptionAddress != g_last_address.load())
        report(ep, /*fatal=*/true);
    // Let WER + debugger attach still see the exception. Returning EXCEPTION_EXECUTE_HANDLER would swallow it
    // and skip WER, which means the user loses the crash dialog. We want both our dump AND WER.
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI vectored_handler(EXCEPTION_POINTERS* ep) {
    // Only the "this is about to kill us" codes. Filtering keeps benign SEH (e.g. C++ exceptions, which are SEH
    // internally with code 0xE06D7363) from being reported on every throw.
    if (!ep || !ep->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    switch (ep->ExceptionRecord->ExceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_STACK_OVERFLOW:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_IN_PAGE_ERROR:
            report(ep, /*fatal=*/false);
            break;
        case STATUS_HEAP_CORRUPTION: // ends the process without the filter above
            report(ep, /*fatal=*/true);
            break;
        default:
            break;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void on_abort(int) {
    // abort() ends the process without an exception anybody could see. Threads have terminate handlers of
    // their own here, so what was thrown may still have to be asked for.
    if (!g_reason[0])
        guarded(keep_current_exception);
    static CONTEXT context;
    static EXCEPTION_RECORD record;
    static EXCEPTION_POINTERS both{&record, &context};
    RtlCaptureContext(&context);
    record.ExceptionCode = STATUS_FATAL_APP_EXIT;
    report(&both, /*fatal=*/true);
}

void install_platform() {
    g_wanted = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_reporter = CreateThread(nullptr, 256ULL * 1024, reporter, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    // Room for the handler when the main thread has used up its stack.
    ULONG reserve = 64 * 1024;
    SetThreadStackGuarantee(&reserve);

    // A previously-installed filter (Qt's WER stub, say) is chained via EXCEPTION_CONTINUE_SEARCH so we don't
    // clobber it.
    SetUnhandledExceptionFilter(unhandled_exception_filter);
    // Also a vectored handler as a second line of defence. The MSVC runtime can silently call
    // SetUnhandledExceptionFilter(nullptr) from inside __CxxFrameHandler when a C++ exception propagates unwind,
    // which would disable our top-level filter. Vectored handlers run before SEH's __except blocks and cannot be
    // overridden by the CRT.
    AddVectoredExceptionHandler(/*FirstHandler=*/0, vectored_handler);
    // Make sure MSVC's runtime doesn't end the process by itself when one of its functions gets nonsense: raise an
    // exception our filter sees.
    // https://learn.microsoft.com/cpp/c-runtime-library/reference/set-invalid-parameter-handler
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
        RaiseException(crh_kInvalidArgument, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    });
    std::signal(SIGABRT, on_abort);
}

#else

// ── macOS, Linux ─────────────────────────────────────────────────────────────
// Only functions that may run inside a signal handler, dladdr() and backtrace() apart: they do in practice
// once they have been called before (install_platform()).

const void* faulting_instruction(const void* context) {
    if (!context)
        return nullptr;
    const auto* uc = static_cast<const ucontext_t*>(context);
#    if defined(__APPLE__) && defined(__aarch64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext->__ss.__pc);
#    elif defined(__APPLE__) && defined(__x86_64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext->__ss.__rip);
#    elif defined(__linux__) && defined(__x86_64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext.gregs[REG_RIP]);
#    elif defined(__linux__) && defined(__aarch64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext.pc);
#    else
    (void)uc;
    return nullptr;
#    endif
}

void on_signal(int sig, siginfo_t* info, void* context) {
    // SA_RESETHAND has put the default back: when this returns, the same fault happens again and the system
    // makes its own report. This thread may hold a lock the report needs; it does not hang for that.
    ::alarm(20);
    if (!begin_report(/*fatal=*/true))
        return;
    g_writer.store(this_thread());
    const void* where = nullptr;
    if (sig == SIGABRT) {
        describe_abort();
    } else {
        where = faulting_instruction(context);
        g_what.clear().add(sig == SIGSEGV  ? "Segmentation fault"
                           : sig == SIGBUS ? "Bus error"
                           : sig == SIGILL ? "Illegal instruction"
                                           : "Arithmetic error");
        if (info && (sig == SIGSEGV || sig == SIGBUS))
            g_what.add(" at ").hex(reinterpret_cast<uintptr_t>(info->si_addr));
        g_what.add(" (signal ").number(static_cast<uint64_t>(sig)).add(")");
    }
#    ifdef FINCEPT_HAS_BACKTRACE
    void* frames[crh_kFrames] = {nullptr};
    const int n = backtrace(frames, crh_kFrames);
    int first = 0; // what is above the fault is this handler
    for (int i = 0; where && i < n; ++i)
        first = frames[i] == where ? i : first;
    for (int i = first; i < n; ++i)
        g_frames[g_frame_count++] = frames[i];
#    endif
    leave_word(this_thread(), where, "");
    g_at_work.clear();
}

void install_platform() {
    // Room for the handler when the main thread has used up its stack.
    static char stack[128 * 1024];
    stack_t alternative{};
    alternative.ss_sp = stack;
    alternative.ss_size = sizeof(stack);
    sigaltstack(&alternative, nullptr);
#    ifdef FINCEPT_HAS_BACKTRACE
    void* once[1];
    backtrace(once, 1); // loads what it needs now, not in the handler
#    endif
    struct sigaction action {};
    action.sa_sigaction = on_signal;
    action.sa_flags = static_cast<int>(SA_SIGINFO | SA_ONSTACK | SA_RESETHAND);
    sigemptyset(&action.sa_mask);
    for (const int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT})
        sigaction(sig, &action, nullptr);
}

#endif

// ── Outside the handler ──────────────────────────────────────────────────────

QString g_folder_text; ///< install()'s

QString note_path() {
    return g_folder_text + QStringLiteral("/last_crash.txt");
}

bool set_path(PathChar (&target)[crh_kPathLen], const QString& path) {
    const QString native = QDir::toNativeSeparators(path);
#ifdef _WIN32
    const std::wstring text = native.toStdWString();
#else
    const std::string text = QFile::encodeName(native).toStdString();
#endif
    target[0] = 0;
    // A path that does not fit would lead somewhere else.
    if (text.size() + 80 >= crh_kPathLen)
        return false;
    std::memcpy(target, text.c_str(), (text.size() + 1) * sizeof(PathChar));
    return true;
}

/// The newest few of each kind stay.
void tidy(const QString& folder) {
    for (const char* pattern : {"crash_*.dmp", "crash_*.txt"}) {
        const auto files = QDir(folder).entryInfoList({QString::fromLatin1(pattern)}, QDir::Files, QDir::Time);
        for (qsizetype i = crh_kKeep; i < files.size(); ++i)
            QFile::remove(files.at(i).absoluteFilePath());
    }
}

} // namespace

void install(const QString& folder) {
    if (!g_folder_text.isEmpty())
        return;
    QDir().mkpath(folder);
    tidy(folder);
    if (!set_path(g_note, folder + QStringLiteral("/last_crash.txt")) || !set_path(g_folder, folder))
        return;
    g_folder_text = folder;
    install_platform();
    std::set_terminate(on_terminate);
    // main() has returned: whatever was reported on the way was handled. A crash after this is noted again.
    std::atexit([]() {
        if (g_reports.load() > 0)
            QFile::remove(note_path());
    });
}

void set_log_file(const QString& path) {
    set_path(g_log, QFileInfo(path).absoluteFilePath());
}

void set_reason(const QString& reason) {
    keep_reason(reason.toUtf8().constData(), "");
}

std::optional<LastCrash> take_last() {
    QFile file(note_path());
    if (g_folder_text.isEmpty() || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    QHash<QByteArray, QString> values;
    const QList<QByteArray> lines = file.readAll().split('\n');
    file.close();
    for (const QByteArray& line : lines) {
        if (const qsizetype eq = line.indexOf('='); eq > 0)
            values.insert(line.left(eq), QString::fromUtf8(line.mid(eq + 1)));
    }
    LastCrash c;
    c.at = QDateTime::fromSecsSinceEpoch(values.value("time").toLongLong());
    c.what = values.value("what");
    c.where = values.value("where");
    c.version = values.value("version");
    if (const QString dump = values.value("dump"); !dump.isEmpty())
        c.dump = g_folder_text + QLatin1Char('/') + QFileInfo(dump).fileName();
    c.note = g_folder_text + QStringLiteral("/crash_") + c.at.toString(QStringLiteral("yyyyMMdd_hhmmss")) +
             QStringLiteral(".txt");
    QFile::remove(c.note);
    if (!file.rename(c.note))
        file.remove();
    if (c.what.isEmpty())
        return std::nullopt; // it did not get far enough to say anything
    return c;
}

const std::optional<LastCrash>& last_session() {
    static const std::optional<LastCrash> last = []() {
        auto c = take_last();
        if (c)
            LOG_WARN("Crash",
                     logf(QStringLiteral("The last session crashed"), {{"at", c->at.toString(Qt::ISODate)},
                                                                       {"what", c->what},
                                                                       {"where", c->where},
                                                                       {"version", c->version},
                                                                       {"note", QFileInfo(c->note).fileName()},
                                                                       {"dump", QFileInfo(c->dump).fileName()}}));
        return c;
    }();
    return last;
}

} // namespace fincept::crash
