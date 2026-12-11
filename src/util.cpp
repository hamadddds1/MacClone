#include "common.h"

#include <shlobj.h>

#include <atomic>
#include <cstdarg>
#include <cwchar>

namespace mc {

namespace {
std::atomic<HMONITOR> g_home{nullptr};
} // namespace

HMONITOR HomeMonitor() {
    HMONITOR m = g_home;
    if (m) {
        MONITORINFO mi = {sizeof(mi)};
        if (GetMonitorInfoW(m, &mi)) return m;
    }
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void SetHomeMonitor(HMONITOR m) { g_home = m; }

std::vector<Screen> Screens() {
    std::vector<Screen> out;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR h, HDC, LPRECT, LPARAM lp) -> BOOL {
            MONITORINFOEXW mi = {};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(h, &mi))
                reinterpret_cast<std::vector<Screen>*>(lp)->push_back(Screen{mi.szDevice, mi.rcMonitor, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0, h});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    std::stable_sort(out.begin(), out.end(), [](const Screen& a, const Screen& b) {
        if (a.primary != b.primary) return a.primary;
        return a.rect.left < b.rect.left;
    });
    return out;
}

namespace {
std::atomic<bool> g_indonesian{false};
std::atomic<bool> g_noDisk{false};
}

void SetNoDisk(bool v) { g_noDisk = v; }

bool Indonesian() { return g_indonesian.load(); }
void SetIndonesian(bool id) { g_indonesian = id; }

std::wstring DataDir() {
    static std::wstring dir = [] {
        std::wstring d;
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &p)) && p) {
            d = p;
            CoTaskMemFree(p);
        } else {
            wchar_t buf[MAX_PATH] = {};
            GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
            d = buf;
        }
        d += L"\\MacClone";
        if (!g_noDisk) CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    return dir;
}

std::wstring LogDir() {
    static std::wstring dir = [] {
        std::wstring d = DataDir() + L"\\logs";
        if (!g_noDisk) CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    return dir;
}

void Log(const wchar_t* fmt, ...) {
    if (g_noDisk) return;
    wchar_t msg[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, std::size(msg) - 1, fmt, ap);
    va_end(ap);
    msg[std::size(msg) - 1] = 0;

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1200];
    _snwprintf(line, std::size(line) - 1, L"%04d-%02d-%02d %02d:%02d:%02d [%lu] %ls\r\n", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(), msg);
    line[std::size(line) - 1] = 0;
    const std::string utf8 = WideToUtf8(line);

    const std::wstring path = LogDir() + L"\\macclone.log";
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 2 * 1024 * 1024) {
        // Keep the log small: start over once it passes 2 MB.
        CloseHandle(f);
        DeleteFileW(path.c_str());
        f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    DWORD written = 0;
    WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(f);
}

// Returns true only when the text is really on the clipboard. Another app (clipboard history,
// a password manager) may hold the clipboard for a moment, so opening it is tried a few times.
bool CopyToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    // Windows wants CR LF line breaks for pasting into most apps.
    std::wstring s;
    s.reserve(text.size() + 16);
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') s += L'\r';
        s += c;
    }
    bool open = false;
    for (int i = 0; i < 10 && !(open = OpenClipboard(owner)); ++i) Sleep(15);
    if (!open) return false;
    bool ok = false;
    if (EmptyClipboard()) {
        const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* p = GlobalLock(g)) {
                memcpy(p, s.c_str(), bytes);
                GlobalUnlock(g);
                ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;
            }
            if (!ok) GlobalFree(g);
        }
    }
    CloseClipboard();
    return ok;
}

} // namespace mc
