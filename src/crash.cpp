#include "crash.h"

#include "recovery.h"

#include <dbghelp.h>
#include <csignal>
#include <exception>

namespace {

typedef BOOL(WINAPI* MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

struct DumpJob {
    EXCEPTION_POINTERS* ep;
    DWORD threadId;
};

DWORD WINAPI WriteDump(void* p) {
    auto* job = static_cast<DumpJob*>(p);
    HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
    if (!dbg) return 0;
    auto write = reinterpret_cast<MiniDumpWriteDumpFn>(reinterpret_cast<void*>(GetProcAddress(dbg, "MiniDumpWriteDump")));
    if (!write) return 0;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, 64, L"\\crash-%04d%02d%02d-%02d%02d%02d.dmp", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond);
    const std::wstring path = mc::LogDir() + name;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 0;
    MINIDUMP_EXCEPTION_INFORMATION info = {};
    info.ThreadId = job->threadId;
    info.ExceptionPointers = job->ep;
    info.ClientPointers = FALSE;
    write(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, job->ep ? &info : nullptr, nullptr, nullptr);
    CloseHandle(f);
    return 0;
}

volatile LONG g_inCrash = 0;

void HandleFatal(EXCEPTION_POINTERS* ep, const wchar_t* what) {
    if (InterlockedExchange(&g_inCrash, 1)) return;
    // The taskbar first: it is what matters to the user, and it is cheap.
    recovery::RestoreSystem();
    mc::Log(L"Crash: %ls (code 0x%08lX)", what, ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0ul);
    // Write the report on a fresh thread, so it still works after a stack overflow.
    DumpJob job = {ep, GetCurrentThreadId()};
    HANDLE t = CreateThread(nullptr, 256 * 1024, WriteDump, &job, 0, nullptr);
    if (t) {
        WaitForSingleObject(t, 5000);
        CloseHandle(t);
    }
}

LONG WINAPI Filter(EXCEPTION_POINTERS* ep) {
    HandleFatal(ep, L"unhandled exception");
    return EXCEPTION_EXECUTE_HANDLER; // ends the process; the watchdog sees the crash and restarts us
}

void OnTerminate() {
    HandleFatal(nullptr, L"std::terminate");
    TerminateProcess(GetCurrentProcess(), 0xC0DE0001);
}

void OnAbort(int) {
    HandleFatal(nullptr, L"abort");
    TerminateProcess(GetCurrentProcess(), 0xC0DE0002);
}

} // namespace

namespace crash {

void Install() {
    // No Windows error dialog: it would keep the dead process around and delay the recovery.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(Filter);
    std::set_terminate(OnTerminate);
    std::signal(SIGABRT, OnAbort);
    // Keep heap corruption from being silently ignored.
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
}

} // namespace crash
