#include "CrashHandler.h"

#include <QCoreApplication>
#include <QDir>
#include <QSysInfo>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>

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
#include <dlfcn.h>
#include <execinfo.h>
#define PEP_HAVE_EXECINFO 1
#endif
#endif

// The handlers only use memory prepared beforehand (fixed buffers, no Qt calls), because the heap or Qt itself may be
// what broke.
namespace CrashHandler {
namespace {

// Calls that belong to the handler itself are left out of the call stack (or every report would seem to come from here):
// so these must stay calls of their own.
#ifdef _MSC_VER
#define PEP_OWN_CALL __declspec(noinline)
#else
#define PEP_OWN_CALL __attribute__((noinline))
#endif

constexpr int kRing = 80;
constexpr int kLine = 240;
char g_ring[kRing][kLine];          // recent breadcrumbs and log lines, oldest overwritten
std::atomic<int> g_ringNext{0};
char g_folder8[1024];               // report folder, UTF-8 (non-Windows)
char g_prefix[32] = "crash";        // report files are called <prefix>-<time>.txt
char g_program[64] = "Editor";
char g_version[64];
char g_system[256];
std::atomic<bool> g_inCrash{false};
#ifdef Q_OS_WIN
wchar_t g_folderW[1024], g_prefixW[32];
using MiniDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                 PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpFn g_miniDump = nullptr;
DWORD g_mainThread = 0;
#endif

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
    std::snprintf(buf, sizeof buf, "Program: %s", g_program);
    o.line(buf);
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

// The program files the call stack goes through, listed under it: with them the addresses can be turned into function names.
constexpr int kParts = 48;
HMODULE g_parts[kParts];
int g_partCount = 0;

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
        int i = 0;
        while (i < g_partCount && g_parts[i] != mod)
            ++i;
        if (i == g_partCount && i < kParts)
            g_parts[g_partCount++] = mod;
    }
}

// "  Qt6Core.dll  base 0x7ff8... size 0x5f2000 code 65f0c1a25f2000 debug 9c2a902b-6fdf-40ad-8308-588a41d572a0-1 Qt6Core.pdb"
void writeParts(Out& o)
{
    if (!g_partCount)
        return;
    o.line("");
    o.line("Program files in the call stack:");
    char buf[700], name[260];
    for (int i = 0; i < g_partCount; ++i) {
        const BYTE* base = reinterpret_cast<const BYTE*>(g_parts[i]);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            continue;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            continue;
        DWORD64 off = 0;
        moduleOf(reinterpret_cast<DWORD64>(base), name, sizeof name, &off);
        const DWORD size = nt->OptionalHeader.SizeOfImage;
        int n = std::snprintf(buf, sizeof buf, "  %s  base 0x%llx size 0x%lx code %08lx%lx", name, (unsigned long long)reinterpret_cast<DWORD64>(base),
                              (unsigned long)size, (unsigned long)nt->FileHeader.TimeDateStamp, (unsigned long)size);
        const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
        if (dir.VirtualAddress && dir.VirtualAddress + dir.Size <= size) {
            const auto* d = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + dir.VirtualAddress);
            for (DWORD k = 0; k < dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++k) {
                if (d[k].Type != IMAGE_DEBUG_TYPE_CODEVIEW || !d[k].AddressOfRawData || d[k].SizeOfData < 25
                    || d[k].AddressOfRawData + d[k].SizeOfData > size)
                    continue;
                const BYTE* cv = base + d[k].AddressOfRawData;
                if (std::memcmp(cv, "RSDS", 4) != 0)
                    continue;
                GUID g;
                DWORD age = 0;
                std::memcpy(&g, cv + 4, sizeof g);
                std::memcpy(&age, cv + 20, sizeof age);
                // Only the name of the file, not the folder it was built in.
                const char* pdb = reinterpret_cast<const char*>(cv + 24);
                const char* last = pdb;
                const char* end = reinterpret_cast<const char*>(cv + d[k].SizeOfData);
                const char* c = pdb;
                for (; c < end && *c; ++c)
                    if (*c == '\\' || *c == '/')
                        last = c + 1;
                std::snprintf(buf + n, sizeof buf - size_t(n), " debug %08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x-%lx %.*s", (unsigned long)g.Data1,
                              g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7],
                              (unsigned long)age, int(std::min<ptrdiff_t>(c - last, 200)), last);
                break;
            }
        }
        o.line(buf);
    }
}

PEP_OWN_CALL void writeStack(Out& o, CONTEXT* ctx)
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
    const USHORT n = CaptureStackBackTrace(3, 48, frames, nullptr);
    for (USHORT i = 0; i < n; ++i) {
        DWORD64 off = 0;
        moduleOf(reinterpret_cast<DWORD64>(frames[i]), mod, sizeof mod, &off);
        std::snprintf(buf, sizeof buf, "  #%02d %s+0x%llx", int(i), mod, (unsigned long long)off);
        o.line(buf);
    }
}

PEP_OWN_CALL void writeCrash(const char* what, EXCEPTION_POINTERS* ep)
{
    if (g_inCrash.exchange(true))
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t base[1200], path[1300];
    _snwprintf_s(base, _TRUNCATE, L"%s\\%s-%04d%02d%02d-%02d%02d%02d", g_folderW, g_prefixW, t.wYear, t.wMonth, t.wDay, t.wHour,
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
    writeParts(o);
    writeRing(o);
    if (g_miniDump) {
        o.line("");
        o.line("A .dmp file with the same name was saved next to this report (if it could be written).");
    }
    o.close();
}

LONG WINAPI onUnhandled(EXCEPTION_POINTERS* ep)
{
    writeCrash("The program crashed", ep);
    return EXCEPTION_EXECUTE_HANDLER;
}

PEP_OWN_CALL void onPureCall() { writeCrash("Pure virtual function call", nullptr); std::abort(); }
PEP_OWN_CALL void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t)
{
    writeCrash("Invalid parameter passed to a C runtime function", nullptr);
    std::abort();
}

#else // ---------------------------------------------------------------- other systems

PEP_OWN_CALL void writeCrash(const char* what, void*)
{
    if (g_inCrash.exchange(true))
        return;
    char path[1200];
    std::snprintf(path, sizeof path, "%s/%s-%ld.txt", g_folder8, g_prefix, long(time(nullptr)));
    Out o;
    o.fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    writeHeader(o, what);
#ifdef PEP_HAVE_EXECINFO
    o.line("");
    o.line("Call stack:");
    void* frames[48];
    const int n = backtrace(frames, 48);
    char buf[600];
    for (int i = 2; i < n; ++i) { // as on Windows: file + offset, without folders
        Dl_info d{};
        if (!dladdr(frames[i], &d) || !d.dli_fname)
            continue;
        const char* name = std::strrchr(d.dli_fname, '/');
        std::snprintf(buf, sizeof buf, "  #%02d %s+0x%llx", i - 2, name ? name + 1 : d.dli_fname,
                      (unsigned long long)(static_cast<char*>(frames[i]) - static_cast<char*>(d.dli_fbase)));
        o.line(buf);
    }
#endif
    writeRing(o);
    o.close();
}

#endif

PEP_OWN_CALL void onSignal(int sig)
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

PEP_OWN_CALL void onTerminate()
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

} // namespace

void push(const QByteArray& line)
{
    const int i = g_ringNext.fetch_add(1) % kRing;
    const int n = std::min<int>(int(line.size()), kLine - 1);
    std::memcpy(g_ring[i], line.constData(), size_t(n));
    g_ring[i][n] = 0;
}

QStringList recent()
{
    QStringList l;
    const int next = g_ringNext.load();
    for (int k = 0; k < kRing; ++k)
        if (const char* line = g_ring[(next + k) % kRing]; line[0])
            l << QString::fromUtf8(line);
    return l;
}

QString version() { return QString::fromUtf8(g_version); }
QString system() { return QString::fromUtf8(g_system); }

void report(const QByteArray& what) { writeCrash(what.constData(), nullptr); }

void watchThread()
{
    if (g_folder8[0]) // (only where install() was called)
        std::set_terminate(onTerminate);
}

void install(const Setup& setup)
{
    std::snprintf(g_prefix, sizeof g_prefix, "%s", setup.prefix.toUtf8().constData());
    std::snprintf(g_program, sizeof g_program, "%s", setup.program.toUtf8().constData());
    std::snprintf(g_version, sizeof g_version, "%s", QCoreApplication::applicationVersion().toUtf8().constData());
    if (!g_version[0])
        std::snprintf(g_version, sizeof g_version, "%s", APP_VERSION);
    std::snprintf(g_system, sizeof g_system, "%s (%s), Qt %s", QSysInfo::prettyProductName().toUtf8().constData(),
                  QSysInfo::currentCpuArchitecture().toUtf8().constData(), qVersion());
    std::snprintf(g_folder8, sizeof g_folder8, "%s", QDir::toNativeSeparators(setup.folder).toUtf8().constData());
    std::set_terminate(onTerminate);
    std::signal(SIGABRT, onSignal);
#ifndef Q_OS_WIN // (there they come to onUnhandled, which knows the exact place; a signal handler would get them first)
    std::signal(SIGSEGV, onSignal);
    std::signal(SIGFPE, onSignal);
    std::signal(SIGILL, onSignal);
#endif
#ifdef Q_OS_WIN
    g_mainThread = GetCurrentThreadId();
    wcsncpy_s(g_folderW, QDir::toNativeSeparators(setup.folder).toStdWString().c_str(), _TRUNCATE);
    wcsncpy_s(g_prefixW, setup.prefix.toStdWString().c_str(), _TRUNCATE);
    if (HMODULE dbg = LoadLibraryW(L"dbghelp.dll"); dbg && setup.memoryFile)
        g_miniDump = reinterpret_cast<MiniDumpFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "MiniDumpWriteDump")));
    SetUnhandledExceptionFilter(onUnhandled);
    ULONG guarantee = 64 * 1024; // room to write the report after a stack overflow
    SetThreadStackGuarantee(&guarantee);
    _set_purecall_handler(onPureCall);
    _set_invalid_parameter_handler(onInvalidParameter);
#endif
}

} // namespace CrashHandler
