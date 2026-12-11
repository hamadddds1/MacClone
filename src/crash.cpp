#include "crash.h"

#include "recovery.h"

#include <dbghelp.h>
#include <csignal>
#include <exception>
#include <mutex>
#include <map>
#include <set>

namespace {

typedef BOOL(WINAPI* MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

const wchar_t kOffKey[] = L"Software\\MacClone\\TurnedOff";
const int kSymbolsResource = 900; // RCDATA: "rva name" lines, sorted, written by build-mingw.sh

struct DumpJob {
    EXCEPTION_POINTERS* ep;
    DWORD threadId;
};

// A guarded call on this thread (see crash::Guard).
struct GuardFrame {
    intptr_t buf[5];
    const char* part;
    const wchar_t* name;
    void* prev;
};

DWORD g_tlsGuard = TLS_OUT_OF_INDEXES;
DWORD g_tlsWhere = TLS_OUT_OF_INDEXES;
DWORD g_tlsPart = TLS_OUT_OF_INDEXES;  // const char* id of the part this thread is in (crash::Within)
DWORD g_tlsPartName = TLS_OUT_OF_INDEXES;
const wchar_t kCountKey[] = L"Software\\MacClone\\Crashes";

std::mutex g_offMu;
std::map<std::string, std::wstring> g_off; // parts turned off (loaded at start): id -> name
std::vector<std::wstring> g_newlyOff;  // names turned off since start, for the banner
HWND g_window = nullptr;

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

// ---- Symbols ----------------------------------------------------------------------------------

// The address range of MacClone.exe's code.
bool OwnCode(uintptr_t a, uintptr_t* rva) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const uintptr_t lo = base + sec->VirtualAddress, hi = lo + std::max(sec->Misc.VirtualSize, sec->SizeOfRawData);
        if (a >= lo && a < hi) {
            if (rva) *rva = a - base;
            return true;
        }
    }
    return false;
}

// The function holding rva, from the symbol list built into the exe. Reads the resource in place
// (no heap use), so it also works while the program is going down.
std::wstring FunctionAt(uintptr_t rva) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(kSymbolsResource), MAKEINTRESOURCEW(10) /*RT_RCDATA*/);
    if (!r) return L"";
    HGLOBAL g = LoadResource(nullptr, r);
    const char* p = g ? static_cast<const char*>(LockResource(g)) : nullptr;
    const DWORD size = SizeofResource(nullptr, r);
    if (!p || !size) return L"";
    const char* end = p + size;
    const char *best = nullptr, *bestEnd = nullptr;
    while (p < end) {
        uintptr_t v = 0;
        const char* q = p;
        while (q < end && *q != ' ' && *q != '\n') {
            const char c = *q++;
            v = v * 16 + (c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
        }
        const char* nameStart = q < end && *q == ' ' ? q + 1 : q;
        const char* lineEnd = nameStart;
        while (lineEnd < end && *lineEnd != '\n') ++lineEnd;
        if (v > rva) break;
        best = nameStart;
        bestEnd = lineEnd;
        p = lineEnd + 1;
    }
    if (!best || (bestEnd - best == 1 && *best == '~')) return L""; // "~": C++ library code
    return std::wstring(best, bestEnd); // ASCII names
}

std::wstring Describe(uintptr_t addr) {
    wchar_t buf[512];
    uintptr_t rva = 0;
    if (OwnCode(addr, &rva)) {
        const std::wstring fn = FunctionAt(rva);
        swprintf(buf, 512, L"MacClone.exe+0x%llx %ls", static_cast<unsigned long long>(rva), fn.empty() ? L"?" : fn.c_str());
        return buf;
    }
    HMODULE mod = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(addr), &mod) &&
        mod)
        GetModuleFileNameW(mod, path, MAX_PATH);
    const wchar_t* file = wcsrchr(path, L'\\');
    swprintf(buf, 512, L"%ls+0x%llx", file ? file + 1 : path,
             static_cast<unsigned long long>(addr - reinterpret_cast<uintptr_t>(mod)));
    return buf;
}

// Walks the crashed thread's stack with the unwind tables the compiler wrote into the exe and
// into Windows' DLLs. Returns the frames, newest first.
std::vector<uintptr_t> Walk(const CONTEXT* start) {
    std::vector<uintptr_t> out;
    if (!start) return out;
    CONTEXT c = *start;
    for (int i = 0; i < 32 && c.Rip; ++i) {
        out.push_back(c.Rip);
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &imageBase, nullptr);
        if (!fn) { // a leaf function: the return address is on top of the stack
            c.Rip = *reinterpret_cast<DWORD64*>(c.Rsp);
            c.Rsp += 8;
        } else {
            void* handlerData = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, c.Rip, fn, &c, &handlerData, &frame, nullptr);
        }
    }
    return out;
}

const wchar_t* CodeName(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return L"bad memory access";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return L"bad instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return L"privileged instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return L"divide by zero";
    case EXCEPTION_STACK_OVERFLOW: return L"stack overflow";
    case EXCEPTION_IN_PAGE_ERROR: return L"page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return L"misaligned data";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return L"array bounds";
    case 0xC0000374: return L"heap corruption";
    default: return L"exception";
    }
}

bool Recoverable(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        return true;
    default:
        return false;
    }
}

const char* WhereNow() {
    return g_tlsWhere != TLS_OUT_OF_INDEXES ? static_cast<const char*>(TlsGetValue(g_tlsWhere)) : nullptr;
}

// Writes the report lines to the log and returns the function it stopped in (for the banner).
std::wstring Report(EXCEPTION_POINTERS* ep, const wchar_t* what, const char* where, const char* part) {
    const DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    const uintptr_t at = ep && ep->ExceptionRecord ? reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress) : 0;
    std::wstring w = where ? std::wstring(where, where + strlen(where)) : L"";
    mc::Log(L"Crash: %ls, %ls (code 0x%08lX) in thread %lu%ls%ls%ls%ls", what, CodeName(code), code, GetCurrentThreadId(),
            w.empty() ? L"" : L", while ", w.c_str(), part ? L", in the guarded part " : L"",
            part ? std::wstring(part, part + strlen(part)).c_str() : L"");
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        mc::Log(L"Crash: tried to %ls address 0x%llx", ep->ExceptionRecord->ExceptionInformation[0] == 8 ? L"run"
                                                       : ep->ExceptionRecord->ExceptionInformation[0] ? L"write"
                                                                                                      : L"read",
                static_cast<unsigned long long>(ep->ExceptionRecord->ExceptionInformation[1]));
    std::wstring first;
    if (at) {
        mc::Log(L"Crash: at %ls", Describe(at).c_str());
        const std::vector<uintptr_t> frames = Walk(code == EXCEPTION_STACK_OVERFLOW ? nullptr : ep->ContextRecord);
        int n = 0;
        for (uintptr_t f : frames) {
            uintptr_t rva = 0;
            if (first.empty() && OwnCode(f, &rva)) first = FunctionAt(rva);
            if (n++ == 0) continue; // the crash address itself, logged above
            mc::Log(L"Crash:   called from %ls", Describe(f - 1).c_str());
        }
    }
    if (part) return first; // recovered: nothing for the banner after a restart
    // For the "MacClone is back" banner after the restart: where, function, part id, part name.
    const char* inPart = g_tlsPart != TLS_OUT_OF_INDEXES ? static_cast<const char*>(TlsGetValue(g_tlsPart)) : nullptr;
    const wchar_t* inName = g_tlsPartName != TLS_OUT_OF_INDEXES ? static_cast<const wchar_t*>(TlsGetValue(g_tlsPartName)) : nullptr;
    const std::wstring path = mc::DataDir() + L"\\last-crash.txt";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        const std::string text = mc::WideToUtf8(w + L"\n" + first + L"\n" +
                                                (inPart ? std::wstring(inPart, inPart + strlen(inPart)) : L"") + L"\n" +
                                                (inName ? inName : L"") + L"\n");
        DWORD n = 0;
        WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
        CloseHandle(f);
    }
    return first;
}

volatile LONG g_inCrash = 0;

void HandleFatal(EXCEPTION_POINTERS* ep, const wchar_t* what) {
    if (InterlockedExchange(&g_inCrash, 1)) return;
    // The taskbar first: it is what matters to the user, and it is cheap.
    recovery::RestoreSystem();
    Report(ep, what, WhereNow(), nullptr);
    // Write the dump on a fresh thread, so it still works after a stack overflow.
    DumpJob job = {ep, GetCurrentThreadId()};
    HANDLE t = CreateThread(nullptr, 256 * 1024, WriteDump, &job, 0, nullptr);
    if (t) {
        WaitForSingleObject(t, 5000);
        CloseHandle(t);
    }
}

LONG WINAPI Filter(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    auto* g = g_tlsGuard != TLS_OUT_OF_INDEXES ? static_cast<GuardFrame*>(TlsGetValue(g_tlsGuard)) : nullptr;
    if (g && Recoverable(code) && !g_inCrash) {
        // Inside a guarded call: abandon it and carry on (see crash::Guard).
        TlsSetValue(g_tlsGuard, g->prev);
        Report(ep, L"recovered", WhereNow(), g->part);
        __builtin_longjmp(g->buf, 1);
    }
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

void LoadOff() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kOffKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    std::lock_guard<std::mutex> lock(g_offMu);
    for (DWORD i = 0;; ++i) {
        wchar_t name[128];
        DWORD n = 128;
        wchar_t data[128] = {};
        DWORD type = 0, bytes = sizeof(data) - sizeof(wchar_t);
        if (RegEnumValueW(k, i, name, &n, nullptr, &type, reinterpret_cast<BYTE*>(data), &bytes) != ERROR_SUCCESS) break;
        g_off[mc::WideToUtf8(name)] = type == REG_SZ && data[0] ? std::wstring(data) : std::wstring(name);
    }
    RegCloseKey(k);
}

void TurnOff(const char* part, const wchar_t* name) {
    {
        std::lock_guard<std::mutex> lock(g_offMu);
        const std::wstring shown = name ? name : mc::Utf8ToWide(part);
        if (!g_off.emplace(part, shown).second) return;
        g_newlyOff.push_back(shown);
    }
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kOffKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        const std::wstring shown = name ? name : mc::Utf8ToWide(part);
        RegSetValueExW(k, mc::Utf8ToWide(part).c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(shown.c_str()),
                       static_cast<DWORD>((shown.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
    }
    mc::Log(L"Turned off after a crash: %ls", name ? name : L"");
    if (g_window) PostMessageW(g_window, WM_MC_TURNEDOFF, 0, 0);
}

} // namespace

namespace crash {

void Install() {
    if (g_tlsGuard == TLS_OUT_OF_INDEXES) g_tlsGuard = TlsAlloc();
    if (g_tlsWhere == TLS_OUT_OF_INDEXES) g_tlsWhere = TlsAlloc();
    if (g_tlsPart == TLS_OUT_OF_INDEXES) g_tlsPart = TlsAlloc();
    if (g_tlsPartName == TLS_OUT_OF_INDEXES) g_tlsPartName = TlsAlloc();
    LoadOff();
    // No Windows error dialog: it would keep the dead process around and delay the recovery.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(Filter);
    std::set_terminate(OnTerminate);
    std::signal(SIGABRT, OnAbort);
    // Keep heap corruption from being silently ignored.
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
}

void SetWindow(HWND hwnd) { g_window = hwnd; }

void Where(const char* what) {
    if (g_tlsWhere != TLS_OUT_OF_INDEXES) TlsSetValue(g_tlsWhere, const_cast<char*>(what));
}

Within::Within(const char* part, const wchar_t* name) {
    if (g_tlsPart == TLS_OUT_OF_INDEXES || !part) return;
    active_ = true;
    prevPart_ = TlsGetValue(g_tlsPart);
    prevName_ = TlsGetValue(g_tlsPartName);
    TlsSetValue(g_tlsPart, const_cast<char*>(part));
    TlsSetValue(g_tlsPartName, const_cast<wchar_t*>(name));
}

Within::~Within() {
    if (!active_) return;
    TlsSetValue(g_tlsPart, prevPart_);
    TlsSetValue(g_tlsPartName, prevName_);
}

bool IsOff(const char* part) {
    std::lock_guard<std::mutex> lock(g_offMu);
    return g_off.count(part) != 0;
}

__attribute__((noinline)) bool Guard(const char* part, const wchar_t* name, const std::function<void()>& fn) {
    if (IsOff(part)) return false;
    if (g_tlsGuard == TLS_OUT_OF_INDEXES) {
        fn();
        return true;
    }
    void* const savedPart = g_tlsPart != TLS_OUT_OF_INDEXES ? TlsGetValue(g_tlsPart) : nullptr;
    void* const savedName = g_tlsPart != TLS_OUT_OF_INDEXES ? TlsGetValue(g_tlsPartName) : nullptr;
    GuardFrame* volatile frame = new GuardFrame{};
    frame->part = part;
    frame->name = name;
    frame->prev = TlsGetValue(g_tlsGuard);
    if (__builtin_setjmp(frame->buf) == 0) {
        TlsSetValue(g_tlsGuard, frame);
        fn();
        TlsSetValue(g_tlsGuard, frame->prev);
        delete frame;
        return true;
    }
    // Back here from Filter: fn crashed and was abandoned (its Within scopes never ended).
    if (g_tlsPart != TLS_OUT_OF_INDEXES) {
        TlsSetValue(g_tlsPart, savedPart);
        TlsSetValue(g_tlsPartName, savedName);
    }
    GuardFrame* f = frame;
    TurnOff(f->part, f->name);
    delete f;
    return false;
}

std::vector<std::wstring> TakeNewlyOff() {
    std::lock_guard<std::mutex> lock(g_offMu);
    std::vector<std::wstring> v;
    v.swap(g_newlyOff);
    return v;
}

void ResetOff() {
    {
        std::lock_guard<std::mutex> lock(g_offMu);
        g_off.clear();
    }
    RegDeleteKeyW(HKEY_CURRENT_USER, kOffKey);
    RegDeleteKeyW(HKEY_CURRENT_USER, kCountKey);
}

std::vector<std::wstring> OffNames() {
    std::vector<std::wstring> out;
    std::lock_guard<std::mutex> lock(g_offMu);
    for (const auto& p : g_off) out.push_back(p.second);
    return out;
}

Last TakeLast() {
    Last l;
    const std::wstring path = mc::DataDir() + L"\\last-crash.txt";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return l;
    char buf[1024] = {};
    DWORD n = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(f);
    DeleteFileW(path.c_str());
    const std::wstring text = mc::Utf8ToWide(std::string(buf, n));
    std::vector<std::wstring> lines;
    size_t at = 0;
    while (at <= text.size() && lines.size() < 4) {
        size_t nl = text.find(L'\n', at);
        if (nl == std::wstring::npos) nl = text.size();
        std::wstring line = text.substr(at, nl - at);
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(line);
        at = nl + 1;
    }
    lines.resize(4);
    l.found = true;
    l.where = lines[0];
    l.func = lines[1];
    l.partName = lines[3];
    const std::wstring part = lines[2];
    if (!part.empty()) {
        // A crash inside a part (say Control Center): the second one turns that part off, so a
        // click that always crashes can't keep taking MacClone down.
        DWORD count = 0, size = sizeof(count);
        RegGetValueW(HKEY_CURRENT_USER, kCountKey, part.c_str(), RRF_RT_REG_DWORD, nullptr, &count, &size);
        ++count;
        HKEY k = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kCountKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(k, part.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&count), sizeof(count));
            RegCloseKey(k);
        }
        if (count >= 2) {
            const std::string id = mc::WideToUtf8(part);
            TurnOff(id.c_str(), l.partName.empty() ? nullptr : l.partName.c_str());
            l.turnedOff = true;
        }
    }
    return l;
}

bool TestGuard() {
    // Crash on purpose inside a guard; the part name is never saved (test-only id is removed after).
    const bool ran = Guard("selftest-crash", L"Self-test", [] {
        volatile int* p = nullptr;
        *p = 1;
    });
    const bool off = IsOff("selftest-crash");
    {
        std::lock_guard<std::mutex> lock(g_offMu);
        g_off.erase("selftest-crash");
        g_newlyOff.clear();
    }
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kOffKey, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, L"selftest-crash");
        RegCloseKey(k);
    }
    return !ran && off;
}

std::wstring SymbolFor(const void* addr) {
    uintptr_t rva = 0;
    if (!OwnCode(reinterpret_cast<uintptr_t>(addr), &rva)) return L"";
    return FunctionAt(rva);
}

} // namespace crash
