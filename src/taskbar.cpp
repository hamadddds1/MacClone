#include "taskbar.h"

#include <shellapi.h>

namespace {

const wchar_t kKey[] = L"Software\\MacClone";

DWORD ReadDword(const wchar_t* name, DWORD def) {
    DWORD v = def, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
        return def;
    return v;
}

void WriteDword(const wchar_t* name, DWORD v) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
    RegCloseKey(key);
}

HWND MainTray() { return taskbar::ExplorerTray(); }

UINT GetState() {
    APPBARDATA abd = {};
    abd.cbSize = sizeof(abd);
    abd.hWnd = MainTray();
    return static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
}

void SetState(UINT state) {
    APPBARDATA abd = {};
    abd.cbSize = sizeof(abd);
    abd.hWnd = MainTray();
    if (!abd.hWnd) return;
    abd.lParam = static_cast<LPARAM>(state);
    SHAppBarMessage(ABM_SETSTATE, &abd);
}

// Calls fn for the main taskbar and the taskbars on other monitors.
template <typename Fn> void ForEachTray(Fn fn) {
    struct Ctx {
        Fn* fn;
    } ctx = {&fn};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            wchar_t cls[32] = {};
            GetClassNameW(h, cls, 32);
            if ((!lstrcmpW(cls, L"Shell_TrayWnd") || !lstrcmpW(cls, L"Shell_SecondaryTrayWnd")) && !taskbar::IsOurTray(h))
                (*reinterpret_cast<Ctx*>(lp)->fn)(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
}

DWORD g_peekUntil = 0;

} // namespace

namespace taskbar {

bool IsOurTray(HWND hwnd) {
    wchar_t title[32] = {};
    GetWindowTextW(hwnd, title, 32);
    return !lstrcmpW(title, kOurTrayTitle);
}

HWND ExplorerTray() {
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr)) != nullptr)
        if (!IsOurTray(h)) return h;
    return nullptr;
}

bool IsTaskbarWindow(HWND hwnd) {
    if (!hwnd || IsOurTray(hwnd)) return false;
    wchar_t cls[32] = {};
    GetClassNameW(hwnd, cls, 32);
    return !lstrcmpW(cls, L"Shell_TrayWnd") || !lstrcmpW(cls, L"Shell_SecondaryTrayWnd");
}

bool HiddenByUs() { return ReadDword(L"TaskbarHidden", 0) != 0; }

void Hide() {
    if (!MainTray()) return; // Explorer is not running (yet); try again later
    if (!HiddenByUs()) {
        WriteDword(L"TaskbarPrevState", GetState());
        WriteDword(L"TaskbarHidden", 1);
        mc::Log(L"Taskbar hidden");
    }
    const UINT prev = ReadDword(L"TaskbarPrevState", ABS_ALWAYSONTOP);
    if (!(GetState() & ABS_AUTOHIDE)) SetState(prev | ABS_AUTOHIDE); // frees the space it kept
    ForEachTray([](HWND h) {
        if (IsWindowVisible(h)) ShowWindow(h, SW_HIDE);
    });
}

void Restore() {
    const bool ours = HiddenByUs();
    if (ours) {
        SetState(ReadDword(L"TaskbarPrevState", ABS_ALWAYSONTOP));
        WriteDword(L"TaskbarHidden", 0);
    }
    ForEachTray([](HWND h) {
        if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOWNA);
    });
    g_peekUntil = 0;
    if (ours) mc::Log(L"Taskbar restored");
}

bool KeepHidden() {
    if (g_peekUntil && GetTickCount() < g_peekUntil) return false;
    g_peekUntil = 0;
    bool hid = false;
    ForEachTray([&hid](HWND h) {
        if (IsWindowVisible(h)) {
            ShowWindow(h, SW_HIDE);
            hid = true;
        }
    });
    return hid;
}

void PeekTray() {
    g_peekUntil = GetTickCount() + 8000;
    if (HWND tray = MainTray()) {
        ShowWindow(tray, SW_SHOWNA);
        SetForegroundWindow(tray); // auto-hide taskbars slide in once they are active
    }
}

} // namespace taskbar
