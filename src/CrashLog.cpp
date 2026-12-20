// Crash reports, error log and the "closed unexpectedly" notice.
// The crash handlers only use memory prepared beforehand (fixed buffers, no Qt calls), because the
// heap or Qt itself may be what broke.
#include "CrashLog.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMutex>
#include <QPushButton>
#include <QScreen>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>
#include <new>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#else
#include <fcntl.h>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define PEP_HAVE_EXECINFO 1
#endif
#endif

namespace CrashLog {
namespace {

// ---------------------------------------------------------------- fixed buffers for the crash path

constexpr int kRing = 80;
constexpr int kLine = 240;
char g_ring[kRing][kLine];          // recent breadcrumbs and log lines, oldest overwritten
std::atomic<int> g_ringNext{0};
char g_folder8[1024];               // report folder, UTF-8 (non-Windows)
char g_version[64];
char g_system[256];
std::atomic<bool> g_inCrash{false};
#ifdef Q_OS_WIN
wchar_t g_folderW[1024];
using MiniDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                 PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpFn g_miniDump = nullptr;
DWORD g_mainThread = 0;
#endif

QString g_folder;
QFile* g_session = nullptr;
QMutex g_logMutex;
bool g_previousCrashed = false;
QString g_previousReport;
QtMessageHandler g_prevHandler = nullptr;

void pushRing(const QByteArray& line)
{
    const int i = g_ringNext.fetch_add(1) % kRing;
    const int n = std::min<int>(int(line.size()), kLine - 1);
    std::memcpy(g_ring[i], line.constData(), size_t(n));
    g_ring[i][n] = 0;
}

QString stamp() { return QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz"); }

void logLine(const QString& kind, const QString& text)
{
    const QString line = stamp() + "  " + kind + "  " + text;
    pushRing(line.toUtf8());
    QMutexLocker lock(&g_logMutex);
    if (g_session && g_session->isOpen()) {
        g_session->write(line.toUtf8() + "\n");
        g_session->flush();
    }
}

// ---------------------------------------------------------------- crash-safe writing

struct Out {
#ifdef Q_OS_WIN
    HANDLE h = INVALID_HANDLE_VALUE;
#else
    int fd = -1;
#endif
    void write(const char* s)
    {
        const size_t n = std::strlen(s);
#ifdef Q_OS_WIN
        DWORD done = 0;
        if (h != INVALID_HANDLE_VALUE)
            WriteFile(h, s, DWORD(n), &done, nullptr);
#else
        if (fd >= 0) {
            ssize_t r = ::write(fd, s, n);
            (void)r;
        }
#endif
    }
    void line(const char* s)
    {
        write(s);
#ifdef Q_OS_WIN
        write("\r\n");
#else
        write("\n");
#endif
    }
    void close()
    {
#ifdef Q_OS_WIN
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
#else
        if (fd >= 0)
            ::close(fd);
        fd = -1;
#endif
    }
};

void writeRing(Out& o)
{
    o.line("");
    o.line("Recent commands and messages (oldest first):");
    const int next = g_ringNext.load();
    for (int k = 0; k < kRing; ++k) {
        const int i = (next + k) % kRing;
        if (g_ring[i][0]) {
            o.write("  ");
            o.line(g_ring[i]);
        }
    }
}

void writeHeader(Out& o, const char* what)
{
    char buf[512];
    o.line("PhotoEditorPlus crash report");
    o.line("============================");
    std::snprintf(buf, sizeof buf, "Version: %s", g_version);
    o.line(buf);
    std::snprintf(buf, sizeof buf, "System:  %s", g_system);
    o.line(buf);
#ifdef Q_OS_WIN
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::snprintf(buf, sizeof buf, "Time:    %04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    o.line(buf);
#endif
    std::snprintf(buf, sizeof buf, "Problem: %s", what);
    o.line(buf);
}

#ifdef Q_OS_WIN

const char* exceptionName(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "Access violation (the program used memory it should not have)";
    case EXCEPTION_STACK_OVERFLOW: return "Stack overflow (too deep recursion)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "Integer divide by zero";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "Illegal instruction";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "Array bounds exceeded";
    case EXCEPTION_IN_PAGE_ERROR: return "In-page error (a file or memory page could not be read)";
    case EXCEPTION_PRIV_INSTRUCTION: return "Privileged instruction";
    case 0xE06D7363: return "Unhandled C++ exception";
    case 0xC0000409: return "Stack buffer overrun / fast fail";
    case 0xC0000374: return "Heap corruption";
    default: return "Unhandled exception";
    }
}

void moduleOf(DWORD64 addr, char* out, size_t outSize, DWORD64* offset)
{
    HMODULE mod = nullptr;
    out[0] = 0;
    *offset = addr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
        wchar_t path[MAX_PATH];
        const DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
        const wchar_t* name = path;
        for (DWORD i = 0; i < n; ++i)
            if (path[i] == L'\\' || path[i] == L'/')
                name = path + i + 1;
        WideCharToMultiByte(CP_UTF8, 0, name, -1, out, int(outSize), nullptr, nullptr);
        *offset = addr - reinterpret_cast<DWORD64>(mod);
    }
}

void writeStack(Out& o, CONTEXT* ctx)
{
    o.line("");
    o.line("Call stack (module + offset; the .dmp file has the full detail):");
    HMODULE dbg = GetModuleHandleW(L"dbghelp.dll");
    using SymInitFn = BOOL(WINAPI*)(HANDLE, PCSTR, BOOL);
    using StackWalkFn = BOOL(WINAPI*)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64, PVOID, PREAD_PROCESS_MEMORY_ROUTINE64,
                                      PFUNCTION_TABLE_ACCESS_ROUTINE64, PGET_MODULE_BASE_ROUTINE64,
                                      PTRANSLATE_ADDRESS_ROUTINE64);
    using SymFromAddrFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
    auto symInit = dbg ? reinterpret_cast<SymInitFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "SymInitialize"))) : nullptr;
    auto walk = dbg ? reinterpret_cast<StackWalkFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "StackWalk64"))) : nullptr;
    auto fromAddr = dbg ? reinterpret_cast<SymFromAddrFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "SymFromAddr"))) : nullptr;
    auto tableAccess = dbg ? reinterpret_cast<PFUNCTION_TABLE_ACCESS_ROUTINE64>(
                                 reinterpret_cast<void*>(GetProcAddress(dbg, "SymFunctionTableAccess64")))
                           : nullptr;
    auto moduleBase = dbg ? reinterpret_cast<PGET_MODULE_BASE_ROUTINE64>(
                                reinterpret_cast<void*>(GetProcAddress(dbg, "SymGetModuleBase64")))
                          : nullptr;
    char buf[600], mod[260];
    HANDLE proc = GetCurrentProcess();
#if defined(_M_X64) || defined(_M_ARM64)
    if (ctx && symInit && walk && tableAccess && moduleBase) {
        symInit(proc, nullptr, TRUE);
        CONTEXT c = *ctx;
        STACKFRAME64 f;
        std::memset(&f, 0, sizeof f);
#if defined(_M_X64)
        const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
        f.AddrPC.Offset = c.Rip;
        f.AddrFrame.Offset = c.Rbp;
        f.AddrStack.Offset = c.Rsp;
#else
        const DWORD machine = IMAGE_FILE_MACHINE_ARM64;
        f.AddrPC.Offset = c.Pc;
        f.AddrFrame.Offset = c.Fp;
        f.AddrStack.Offset = c.Sp;
#endif
        f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
        alignas(SYMBOL_INFO) char symBuf[sizeof(SYMBOL_INFO) + 256];
        for (int depth = 0; depth < 48; ++depth) {
            if (!walk(machine, proc, GetCurrentThread(), &f, &c, nullptr, tableAccess, moduleBase, nullptr))
                break;
            if (!f.AddrPC.Offset)
                break;
            DWORD64 off = 0;
            moduleOf(f.AddrPC.Offset, mod, sizeof mod, &off);
            auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
            std::memset(symBuf, 0, sizeof symBuf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            DWORD64 disp = 0;
            if (fromAddr && fromAddr(proc, f.AddrPC.Offset, &disp, sym))
                std::snprintf(buf, sizeof buf, "  #%02d %s+0x%llx  (%s+0x%llx)", depth, mod, (unsigned long long)off, sym->Name,
                              (unsigned long long)disp);
            else
                std::snprintf(buf, sizeof buf, "  #%02d %s+0x%llx", depth, mod, (unsigned long long)off);
            o.line(buf);
        }
        return;
    }
#endif
    void* frames[48];
    const USHORT n = CaptureStackBackTrace(0, 48, frames, nullptr);
    for (USHORT i = 0; i < n; ++i) {
        DWORD64 off = 0;
        moduleOf(reinterpret_cast<DWORD64>(frames[i]), mod, sizeof mod, &off);
        std::snprintf(buf, sizeof buf, "  #%02d %s+0x%llx", int(i), mod, (unsigned long long)off);
        o.line(buf);
    }
}

void writeCrash(const char* what, EXCEPTION_POINTERS* ep)
{
    if (g_inCrash.exchange(true))
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t base[1200], path[1300];
    _snwprintf_s(base, _TRUNCATE, L"%s\\crash-%04d%02d%02d-%02d%02d%02d", g_folderW, t.wYear, t.wMonth, t.wDay, t.wHour,
                 t.wMinute, t.wSecond);
    // Minidump first: it is the most useful and does not depend on our own memory.
    if (g_miniDump) {
        _snwprintf_s(path, _TRUNCATE, L"%s.dmp", base);
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info;
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = ep;
            info.ClientPointers = FALSE;
            const auto type = MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                            MiniDumpWithUnloadedModules | MiniDumpScanMemory);
            g_miniDump(GetCurrentProcess(), GetCurrentProcessId(), f, type, ep ? &info : nullptr, nullptr, nullptr);
            CloseHandle(f);
        }
    }
    _snwprintf_s(path, _TRUNCATE, L"%s.txt", base);
    Out o;
    o.h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    char buf[700];
    if (ep && ep->ExceptionRecord) {
        const DWORD code = ep->ExceptionRecord->ExceptionCode;
        std::snprintf(buf, sizeof buf, "%s - %s (code 0x%08lX)", what, exceptionName(code), (unsigned long)code);
        writeHeader(o, buf);
        char mod[260];
        DWORD64 off = 0;
        moduleOf(reinterpret_cast<DWORD64>(ep->ExceptionRecord->ExceptionAddress), mod, sizeof mod, &off);
        std::snprintf(buf, sizeof buf, "Where:   %s+0x%llx", mod, (unsigned long long)off);
        o.line(buf);
        if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
            const ULONG_PTR rw = ep->ExceptionRecord->ExceptionInformation[0];
            std::snprintf(buf, sizeof buf, "Detail:  %s address 0x%llx", rw == 0 ? "reading" : (rw == 1 ? "writing" : "executing"),
                          (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
            o.line(buf);
        }
        std::snprintf(buf, sizeof buf, "Thread:  %lu%s", (unsigned long)GetCurrentThreadId(),
                      g_mainThread == GetCurrentThreadId() ? " (main)" : " (worker)");
        o.line(buf);
        writeStack(o, ep->ContextRecord);
    } else {
        writeHeader(o, what);
        writeStack(o, nullptr);
    }
    writeRing(o);
    o.line("");
    o.line("A .dmp file with the same name was saved next to this report (if it could be written).");
    o.close();
}

LONG WINAPI onUnhandled(EXCEPTION_POINTERS* ep)
{
    writeCrash("The program crashed", ep);
    return EXCEPTION_EXECUTE_HANDLER;
}

void onPureCall() { writeCrash("Pure virtual function call", nullptr); std::abort(); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t)
{
    writeCrash("Invalid parameter passed to a C runtime function", nullptr);
    std::abort();
}

#else // ---------------------------------------------------------------- other systems

void writeCrash(const char* what, void*)
{
    if (g_inCrash.exchange(true))
        return;
    char path[1200];
    std::snprintf(path, sizeof path, "%s/crash-%ld.txt", g_folder8, long(time(nullptr)));
    Out o;
    o.fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    writeHeader(o, what);
#ifdef PEP_HAVE_EXECINFO
    o.line("");
    o.line("Call stack:");
    void* frames[48];
    const int n = backtrace(frames, 48);
    if (o.fd >= 0)
        backtrace_symbols_fd(frames, n, o.fd);
#endif
    writeRing(o);
    o.close();
}

#endif

void onSignal(int sig)
{
    const char* what = sig == SIGSEGV ? "Crash: invalid memory access (SIGSEGV)"
                       : sig == SIGABRT ? "The program aborted (SIGABRT)"
                       : sig == SIGFPE  ? "Arithmetic error (SIGFPE)"
                       : sig == SIGILL  ? "Illegal instruction (SIGILL)"
                                        : "Fatal signal";
    writeCrash(what, nullptr);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void onTerminate()
{
    char what[300] = "std::terminate called (an error nobody handled)";
    try {
        if (auto e = std::current_exception())
            std::rethrow_exception(e);
    } catch (const std::exception& e) {
        std::snprintf(what, sizeof what, "Unhandled C++ exception: %s", e.what());
    } catch (...) {
    }
    writeCrash(what, nullptr);
    std::abort();
}

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg)
{
    static const char* kinds[] = {"debug", "warning", "CRITICAL", "FATAL", "info"};
    const int k = int(type) >= 0 && int(type) < 5 ? int(type) : 0;
    if (type != QtDebugMsg) {
        QString where;
        if (ctx.file)
            where = QString(" [%1:%2]").arg(QFileInfo(QString::fromUtf8(ctx.file)).fileName()).arg(ctx.line);
        logLine(kinds[k], msg + where);
    }
    if (type == QtFatalMsg)
        writeCrash(("Fatal error: " + msg).toUtf8().left(400).constData(), nullptr);
    if (g_prevHandler)
        g_prevHandler(type, ctx, msg);
}

QString lockPath() { return g_folder + "/running.lock"; }

} // namespace

// ---------------------------------------------------------------- public

QString folder() { return g_folder; }
bool previousRunCrashed() { return g_previousCrashed; }
QString lastSessionReport() { return g_previousReport; }

void install()
{
    g_folder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CrashReports";
    QDir().mkpath(g_folder);
    std::snprintf(g_version, sizeof g_version, "%s", QCoreApplication::applicationVersion().toUtf8().constData());
    if (!g_version[0])
        std::snprintf(g_version, sizeof g_version, "%s", APP_VERSION);
    std::snprintf(g_system, sizeof g_system, "%s (%s), Qt %s", QSysInfo::prettyProductName().toUtf8().constData(),
                  QSysInfo::currentCpuArchitecture().toUtf8().constData(), qVersion());
    std::snprintf(g_folder8, sizeof g_folder8, "%s", QDir::toNativeSeparators(g_folder).toUtf8().constData());

    // Did the last run end without saying goodbye?
    QFileInfo lock(lockPath());
    if (lock.exists()) {
        g_previousCrashed = true;
        const QDateTime since = lock.lastModified();
        QDateTime newest;
        QDirIterator it(g_folder, {"crash-*.txt"}, QDir::Files);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            if (fi.lastModified() >= since.addSecs(-2) && (!newest.isValid() || fi.lastModified() > newest)) {
                newest = fi.lastModified();
                g_previousReport = fi.absoluteFilePath();
            }
        }
    }
    {
        QFile f(lockPath());
        if (f.open(QIODevice::WriteOnly))
            f.write(QByteArray::number(QCoreApplication::applicationPid()));
    }
    // Session log: this run, with the previous one kept beside it.
    const QString sessionPath = g_folder + "/session.log";
    QFile::remove(g_folder + "/session-previous.log");
    QFile::rename(sessionPath, g_folder + "/session-previous.log");
    g_session = new QFile(sessionPath);
    if (g_session->open(QIODevice::WriteOnly | QIODevice::Text))
        g_session->write(QString("PhotoEditorPlus %1 started %2 on %3\n").arg(g_version, stamp(), g_system).toUtf8());
    // Keep only the newest 20 reports.
    QFileInfoList old = QDir(g_folder).entryInfoList({"crash-*", "error-*"}, QDir::Files, QDir::Time);
    for (int i = 40; i < old.size(); ++i)
        QFile::remove(old[i].absoluteFilePath());

    g_prevHandler = qInstallMessageHandler(messageHandler);
    std::set_terminate(onTerminate);
    std::signal(SIGSEGV, onSignal);
    std::signal(SIGABRT, onSignal);
    std::signal(SIGFPE, onSignal);
    std::signal(SIGILL, onSignal);
#ifdef Q_OS_WIN
    g_mainThread = GetCurrentThreadId();
    const std::wstring w = QDir::toNativeSeparators(g_folder).toStdWString();
    wcsncpy_s(g_folderW, w.c_str(), _TRUNCATE);
    if (HMODULE dbg = LoadLibraryW(L"dbghelp.dll"))
        g_miniDump = reinterpret_cast<MiniDumpFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "MiniDumpWriteDump")));
    SetUnhandledExceptionFilter(onUnhandled);
    ULONG guarantee = 64 * 1024; // room to write the report after a stack overflow
    SetThreadStackGuarantee(&guarantee);
    _set_purecall_handler(onPureCall);
    _set_invalid_parameter_handler(onInvalidParameter);
#endif
    logLine("info", "session started");
}

void note(const QString& breadcrumb) { logLine("did", breadcrumb); }

void markCleanExit()
{
    logLine("info", "closed normally");
    QFile::remove(lockPath());
}

QString diagnosticText()
{
    QString s;
    QTextStream t(&s);
    t << "PhotoEditorPlus diagnostic report\n";
    t << "Version: " << g_version << "\n";
    t << "System:  " << g_system << "\n";
    t << "Time:    " << stamp() << "\n";
    if (QScreen* sc = QGuiApplication::primaryScreen())
        t << "Screen:  " << sc->size().width() << "x" << sc->size().height() << " at " << sc->devicePixelRatio() * 100 << "%\n";
    t << "Threads: " << QThread::idealThreadCount() << "\n";
    t << "Reports: " << QDir::toNativeSeparators(g_folder) << "\n\nRecent commands and messages:\n";
    const int next = g_ringNext.load();
    for (int k = 0; k < kRing; ++k) {
        const int i = (next + k) % kRing;
        if (g_ring[i][0])
            t << "  " << QString::fromUtf8(g_ring[i]) << "\n";
    }
    return s;
}

QString writeErrorReport(const QString& what)
{
    logLine("ERROR", what);
    const QString path = g_folder + "/error-" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".txt";
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        f.write(("An error was caught (the program kept running)\nProblem: " + what + "\n\n").toUtf8());
        f.write(diagnosticText().toUtf8());
    }
    return path;
}

void showStartupNotice(QWidget* parent)
{
    if (!g_previousCrashed)
        return;
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("PhotoEditorPlus");
    box.setText("PhotoEditorPlus closed unexpectedly last time.");
    QString info = g_previousReport.isEmpty()
                       ? "No crash report was written (the program may have been stopped from outside, or the PC lost power).\n"
                         "The log of that session is saved as session-previous.log."
                       : "A crash report was saved:\n" + QDir::toNativeSeparators(g_previousReport) +
                             "\n\nSend the .txt file (and the .dmp file beside it) so the cause can be found.";
    box.setInformativeText(info);
    QPushButton* open = box.addButton("Open Reports Folder", QMessageBox::ActionRole);
    QPushButton* copy = g_previousReport.isEmpty() ? nullptr : box.addButton("Copy Report", QMessageBox::ActionRole);
    box.addButton(QMessageBox::Close);
    box.exec();
    if (box.clickedButton() == open)
        QDesktopServices::openUrl(QUrl::fromLocalFile(g_folder));
    else if (copy && box.clickedButton() == copy) {
        QFile f(g_previousReport);
        if (f.open(QIODevice::ReadOnly))
            QGuiApplication::clipboard()->setText(QString::fromUtf8(f.readAll()));
    }
    g_previousCrashed = false;
}

// ---------------------------------------------------------------- Application

Application::Application(int& argc, char** argv) : QApplication(argc, argv) {}

bool Application::notify(QObject* receiver, QEvent* event)
{
    try {
        return QApplication::notify(receiver, event);
    } catch (const std::bad_alloc&) {
        const QString path = writeErrorReport("Out of memory while handling an event");
        QMessageBox::warning(activeWindow(), "PhotoEditorPlus",
                             "There was not enough memory to finish that command.\n\nA report was saved:\n" +
                                 QDir::toNativeSeparators(path));
    } catch (const std::exception& e) {
        const QString path = writeErrorReport(QString("Error: ") + e.what());
        QMessageBox::warning(activeWindow(), "PhotoEditorPlus",
                             QString("Something went wrong: %1\n\nThe program kept running. A report was saved:\n%2")
                                 .arg(e.what(), QDir::toNativeSeparators(path)));
    } catch (...) {
        const QString path = writeErrorReport("Unknown error while handling an event");
        QMessageBox::warning(activeWindow(), "PhotoEditorPlus",
                             "Something went wrong.\n\nThe program kept running. A report was saved:\n" +
                                 QDir::toNativeSeparators(path));
    }
    return false;
}

} // namespace CrashLog
