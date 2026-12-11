// Shared includes and small helpers used by every part of MacClone.
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

#define MACCLONE_VERSION L"0.0.0.6"
#define MACCLONE_VERSION_NUM 0, 0, 0, 5

// Pixels of one icon, 32-bit BGRA with premultiplied alpha, top-down rows.
struct IconPixels {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> px;
    bool Empty() const { return w <= 0 || h <= 0 || px.empty(); }
};

// Private window messages shared across the app.
enum : UINT {
    WM_MC_GLASS = WM_APP + 1,      // new desktop picture for the glass
    WM_MC_STATUS,                  // wifi, volume or battery changed
    WM_MC_ICONS,                   // icons finished loading on a worker thread
    WM_MC_COMMAND,                 // a command from another MacClone process (wParam = command id)
    WM_MC_APPINDEX,                // the launcher's app list is ready
    WM_MC_STACK,                   // a dock folder finished loading
    WM_MC_FOREGROUND,              // the window in front changed
    WM_MC_TASKBAR,                 // the Windows taskbar tried to show itself
    WM_MC_NETWORKS,                // wifi scan finished
    WM_MC_DOCKBG,                  // the dock background GIF finished decoding
    WM_MC_TOASTS,                  // other apps posted Windows notifications
    WM_MC_CHAT,                    // MacChat: the reply sent new events
    WM_MC_MEDIA,                   // the playing song, its art or its state changed
    WM_MC_UPDATE,                  // the updater's phase or download progress changed
    WM_MC_BT,                      // Bluetooth devices changed (bt.h)
    WM_MC_TRAY,                    // other apps' tray icons changed (tray.h)
    WM_MC_OCR,                     // Live Text finished reading (lParam: ocr::Result*, receiver deletes)
    WM_MC_SHOT,                    // a new screenshot file (lParam: shot::Ready*, receiver deletes)
    WM_MC_PRIVACY,                 // apps using the camera or microphone changed (privacy.h)
    WM_MC_CALENDAR,                // calendar links were read (ical.h)
    WM_MC_ACCENT,                  // the wallpaper's accent color is ready (wParam: 0xRRGGBB or -1)
    WM_MC_SCROLLSHOT,              // a scrolling screenshot is done (lParam: IconPixels*, the receiver deletes it)
    WM_MC_TURNEDOFF,               // a part crashed and was turned off; MacClone carried on (crash.h)
};

// Commands sent between MacClone processes (wParam of WM_MC_COMMAND).
enum : WPARAM {
    MC_CMD_QUIT = 1,
    MC_CMD_SETTINGS,
    MC_CMD_LAUNCHER,
    MC_CMD_INTRO,
};

namespace mc {

// The screen MacClone lives on (the dock, the menu bar, the glass): the main screen unless
// Settings picks another. Set by the app; read from any thread.
HMONITOR HomeMonitor();
void SetHomeMonitor(HMONITOR m);
// Every screen: its device name (\\.\DISPLAY1...), whole area and whether it is the main one,
// main screen first, then left to right.
struct Screen {
    std::wstring device;
    RECT rect;
    bool primary;
    HMONITOR handle;
};
std::vector<Screen> Screens();

// Puts text on the clipboard. True only when it is really there (another app may hold the
// clipboard for a moment, so opening it is tried a few times).
bool CopyToClipboard(HWND owner, const std::wstring& text);

inline double Now() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / static_cast<double>(freq.QuadPart);
}

// Moves v toward target with a frame-rate independent exponential ease.
inline float Approach(float v, float target, float rate, float dt) {
    v += (target - v) * (1.0f - std::exp(-rate * dt));
    if (std::fabs(target - v) < 0.002f) v = target;
    return v;
}

// Advances a damped spring (position x, speed v) toward target by dt seconds. Small fixed steps
// keep it stable at any refresh rate. Returns true while it is still moving.
inline bool SpringStep(float& x, float& v, float target, float omega, float zeta, float dt) {
    float left = dt;
    while (left > 0) {
        const float h = left < 1.0f / 480.0f ? left : 1.0f / 480.0f;
        const float a = -2 * zeta * omega * v - omega * omega * (x - target);
        v += a * h;
        x += v * h;
        left -= h;
    }
    if (std::fabs(x - target) < 0.0015f && std::fabs(v) < 0.02f) {
        x = target;
        v = 0;
        return false;
    }
    return true;
}

inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float EaseOutCubic(float t) {
    t = Clamp(t, 0, 1);
    const float u = 1 - t;
    return 1 - u * u * u;
}
inline float EaseInOut(float t) {
    t = Clamp(t, 0, 1);
    return t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
}
// A gentle spring overshoot (back-out), used for pop-in motion.
inline float EaseOutBack(float t) {
    t = Clamp(t, 0, 1);
    const float c1 = 1.2f, c3 = c1 + 1;
    return 1 + c3 * std::pow(t - 1, 3) + c1 * std::pow(t - 1, 2);
}

inline std::wstring ToLower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], static_cast<DWORD>(s.size()));
    return s;
}

inline bool StartsWithI(const std::wstring& s, const std::wstring& prefix) {
    if (s.size() < prefix.size()) return false;
    return CompareStringOrdinal(s.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
                                static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

inline bool EndsWithI(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return CompareStringOrdinal(s.c_str() + (s.size() - suffix.size()), static_cast<int>(suffix.size()),
                                suffix.c_str(), static_cast<int>(suffix.size()), TRUE) == CSTR_EQUAL;
}

inline bool ContainsI(const std::wstring& hay, const std::wstring& needle) {
    return ToLower(hay).find(ToLower(needle)) != std::wstring::npos;
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

inline std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return buf;
}

inline std::wstring DirOf(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}

// %APPDATA%\MacClone (created on first use).
std::wstring DataDir();
// %APPDATA%\MacClone\logs (created on first use).
std::wstring LogDir();
// Appends one line with a timestamp to logs\macclone.log. Never throws, never blocks long.
void Log(const wchar_t* fmt, ...);
// The installer and uninstaller write nothing to %APPDATA% (no log, no data folder).
void SetNoDisk(bool v);

// UI language: true for Indonesian, false for English.
bool Indonesian();
void SetIndonesian(bool id);
// Picks the Indonesian or English text.
inline const wchar_t* T(const wchar_t* id, const wchar_t* en) { return Indonesian() ? id : en; }

} // namespace mc
