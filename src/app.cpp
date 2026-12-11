#include "app.h"
#include "notify.h"

#include "apps.h"
#include "chat.h"
#include "markup.h"
#include "media.h"
#include "scrollshot.h"
#include "player.h"
#include "crash.h"
#include "dock.h"
#include "launcher.h"
#include "menubar.h"
#include "overlays.h"
#include "panels.h"
#include "recovery.h"
#include "settings.h"
#include "sysinfo.h"
#include "taskbar.h"
#include "tray.h"
#include "winanim.h"
#include "updatecard.h"
#include "bt.h"
#include "devicehud.h"
#include "island.h"
#include "stats.h"
#include "privacy.h"
#include "updater.h"
#include "spotlight.h"
#include "mission.h"
#include "switcher.h"

#include <dwmapi.h>
#include "quicklook.h"
#include "stage.h"
#include "widgets.h"
#include "tile.h"
#include "ocr.h"
#include "picker.h"
#include "shot.h"
#include "clip.h"
#include "focus.h"
#include "wall.h"

#include <dbt.h>
#include <psapi.h>
#include <wtsapi32.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

void WinAnimRestoreDone(WPARAM w);

namespace {

const wchar_t kShellClass[] = L"MacClone.Shell";
const int kHotkeyLauncher = 1;
const int kHotkeyMission = 2;
const int kHotkeyTile0 = 10; // left, right, fill, back: 10..13
const int kHotkeyLiveText = 14;
const int kHotkeyClip = 15;
const int kHotkeyMusic0 = 16; // play/pause, previous, next: 16..18
const int kHotkeyScrollShot = 19;
const int kHotkeyColor = 20;
const UINT_PTR kTimerPeek = 1, kTimerBench = 2, kTimerIdleTest = 3, kTimerStartBench = 4, kTimerSnapshot = 6, kTimerSelfTest = 7;
// After a screenshot key: how long captures see MacClone, then how long until the live glass
// takes a new picture (so it never blurs a picture of MacClone itself).
const UINT_PTR kTimerShotHide = 8, kTimerShotThaw = 9;
// Software update: the first look 30 s after start (start-up stays quick), then every 6 hours.
const UINT_PTR kTimerUpdate = 10, kTimerUpdateShow = 11;
// Memory trim: once start-up settles, and a moment after windows give their buffers back.
const UINT_PTR kTimerTrim = 12;
const UINT_PTR kTimerShotSave = 13; // no shot file came: save the clipboard picture
const UINT_PTR kTimerFocus = 14; // next Focus change (end time or Sleep schedule)
const UINT_PTR kTimerWall = 15;  // next dynamic wallpaper picture
const UINT_PTR kTimerCal = 16;   // read the calendar links again (every 30 minutes)
const UINT_PTR kTimerShotReplay = 17; // the held screenshot key goes on (see OnShotKeyHeld)
const UINT_PTR kTimerWallGlass = 18;  // Wallpaper glass over a live wallpaper app: a fresh still now and then
const UINT kWallGlassMs = 60 * 1000;
const double kShotKeyWindow = 25.0; // seconds after a screenshot key in which a new clipboard picture counts
const UINT kTrimAfterStartMs = 45000, kReleaseSoonAfterLockMs = 20000; // panels let go 15 s after closing
const UINT kUpdateFirstMs = 30000, kUpdateEveryMs = 6 * 3600 * 1000;
const UINT kShotVisibleMs = 10000, kShotThawMs = 250;
const UINT kShotReplayMs = 60; // after MacClone shows to captures, the held screenshot key goes on
const UINT kMsgRestoreDone = WM_APP + 91;
const GUID kPowerSaving = {0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}}; // GUID_POWER_SAVING_STATUS
const GUID kBatteryPercent = {0xa7ad8041, 0xb45a, 0x4cae, {0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1}}; // GUID_BATTERY_PERCENTAGE_REMAINING
const GUID kPowerSource = {0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}}; // GUID_ACDC_POWER_SOURCE

bool HasArg(const std::wstring& cmd, const wchar_t* a) { return cmd.find(a) != std::wstring::npos; }

std::wstring ArgAfter(const std::wstring& cmd, const wchar_t* a) {
    size_t p = cmd.find(a);
    if (p == std::wstring::npos) return L"";
    p += wcslen(a);
    while (p < cmd.size() && cmd[p] == L' ') ++p;
    if (p < cmd.size() && cmd[p] == L'"') {
        const size_t e = cmd.find(L'"', p + 1);
        return cmd.substr(p + 1, e == std::wstring::npos ? std::wstring::npos : e - p - 1);
    }
    const size_t e = cmd.find(L' ', p);
    return cmd.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p);
}

// ---- Hot corners: four 2x2-pixel see-through windows in the screen corners. The pointer resting
// on one for a moment runs its action. No hook and no polling: Windows tells the tiny window when
// the pointer arrives.
class HotCorners {
public:
    ~HotCorners() { Destroy(); }
    void Create() {
        static bool reg = false;
        if (!reg) {
            WNDCLASSW wc = {};
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"MacClone.Corner";
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
            reg = true;
        }
        for (int i = 0; i < 4; ++i) {
            if (w_[i]) continue;
            w_[i] = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"MacClone.Corner", L"", WS_POPUP, 0,
                                    0, 2, 2, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!w_[i]) continue;
            SetWindowLongPtrW(w_[i], GWLP_USERDATA, i + 1);
            SetLayeredWindowAttributes(w_[i], 0, 1, LWA_ALPHA); // practically invisible, still gets the mouse
        }
        Place();
    }
    void Place() {
        const RECT m = App::Get().MonitorRect();
        const POINT pts[4] = {{m.left, m.top}, {m.right - 2, m.top}, {m.left, m.bottom - 2}, {m.right - 2, m.bottom - 2}};
        for (int i = 0; i < 4; ++i)
            if (w_[i])
                SetWindowPos(w_[i], HWND_TOPMOST, pts[i].x, pts[i].y, 2, 2, SWP_NOACTIVATE | (shown_ ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    // Another MacClone window covers the corner (the menu bar at the top): it tells us the pointer is there.
    // corner -1: the pointer moved on the bar away from both top corners.
    void Poke(int corner) {
        if (corner < 0) {
            for (int i = 0; i < 2; ++i)
                if (w_[i] && GetPropW(w_[i], L"armed")) {
                    KillTimer(w_[i], 1);
                    RemovePropW(w_[i], L"armed");
                    RemovePropW(w_[i], L"fired");
                }
            return;
        }
        if (corner > 3 || !w_[corner] || !shown_ || GetPropW(w_[corner], L"armed")) return;
        SetPropW(w_[corner], L"armed", reinterpret_cast<HANDLE>(1));
        SetTimer(w_[corner], 1, 280, nullptr);
    }
    void SetShown(bool s) {
        if (s == shown_) return;
        shown_ = s;
        Place();
    }
    void Destroy() {
        for (HWND& h : w_)
            if (h) {
                DestroyWindow(h);
                h = nullptr;
            }
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        const int corner = static_cast<int>(GetWindowLongPtrW(h, GWLP_USERDATA)) - 1;
        switch (m) {
        case WM_MOUSEMOVE:
            if (!GetPropW(h, L"armed")) {
                SetPropW(h, L"armed", reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0};
                TrackMouseEvent(&t);
                SetTimer(h, 1, 280, nullptr); // a short rest, so passing through doesn't fire it
            }
            return 0;
        case WM_MOUSELEAVE:
            KillTimer(h, 1);
            RemovePropW(h, L"armed");
            RemovePropW(h, L"fired");
            return 0;
        case WM_TIMER: {
            KillTimer(h, 1);
            POINT p;
            RECT r;
            GetCursorPos(&p);
            GetWindowRect(h, &r);
            InflateRect(&r, 2, 2);
            if (!PtInRect(&r, p) || corner < 0) {
                // Gone: the next visit can run it again.
                RemovePropW(h, L"armed");
                RemovePropW(h, L"fired");
                return 0;
            }
            if (GetPropW(h, L"fired")) {
                SetTimer(h, 1, 250, nullptr); // ran once this visit: wait for the pointer to leave
                return 0;
            }
            if (!App::Get().HotCornerKeyHeld(corner)) {
                // This corner wants a key held: keep watching while the pointer stays.
                SetTimer(h, 1, 120, nullptr);
                return 0;
            }
            SetPropW(h, L"fired", reinterpret_cast<HANDLE>(1)); // once per visit
            SetTimer(h, 1, 250, nullptr);
            App::Get().RunHotCorner(corner);
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DESTROY:
            RemovePropW(h, L"armed");
            RemovePropW(h, L"fired");
            break;
        }
        return DefWindowProcW(h, m, w, l);
    }
    HWND w_[4] = {};
    bool shown_ = true;
};

std::unique_ptr<HotCorners> g_corners;
std::unique_ptr<PerfOverlay> g_perf;

// ---- Benchmark: a scripted run through the parts that animate, with every frame timed.
struct Bench {
    bool on = false;
    bool headless = false;      // started from the command line: write the report and quit
    std::wstring reportPath;
    double start = 0, seconds = 20;
    int phase = -1;
    double phaseStart = 0;
    double lastToggle = 0;
    int lastPage = -1;
    std::vector<double> phaseFrames[6];
    Gfx::Timing phaseTimes[6], timesAtStart;
    std::vector<double> intervals[6];
    double lastFrameAt = 0;
    double cpuStart = 0;
    double wsStart = 0, privStart = 0, wsPeak = 0, privPeak = 0;
    std::vector<std::pair<double, double>> memSamples; // seconds, private MB
    Config saved;
    bool soak = false;
    // Idle test
    bool idle = false;
    double idleStart = 0, idleSeconds = 60;
    uint64_t wakeups = 0, messages = 0, timers = 0, frames = 0;
    FILETIME k0 = {}, u0 = {};
} g_bench;

// ---- Snapshot (tests): stages each part of MacClone and saves every visible window as a PNG, plus
// a list of where each one sits on the screen, so the test can put the screenshots together.
struct Snapshot {
    bool on = false;
    std::wstring dir;
    std::wstring only; // --only: just the stages whose names start with this
    int stage = -1;
    FILE* list = nullptr;
} g_snap;

// ---- Self-test (tests): real mouse messages on the dock, the notification parser and the
// notification path into MacClone's banners. Writes a report and quits.
struct SelfTest {
    bool on = false;
    std::wstring reportPath;
    int step = 0;
    int launchesBefore = 0;
    std::vector<std::wstring> lines;
    int failed = 0;
    std::vector<UINT> trayMsgs; // mouse messages a test tray icon got, as its app sees them
    void Check(bool ok, const std::wstring& what) {
        lines.push_back(std::wstring(ok ? L"PASS  " : L"FAIL  ") + what);
        if (!ok) ++failed;
    }
} g_test;

// Made-up Bluetooth devices for the snapshots and the self-test.
std::vector<bt::Device> TestDevices() {
    std::vector<bt::Device> v(4);
    v[0].name = L"AirPods Pro";
    v[0].kind = bt::Kind::Headphones;
    v[0].connected = v[0].audio = true;
    v[0].battery = 82;
    v[0].addr = 0x1a2b3c4d5e01ULL;
    v[1].name = L"MX Master 3S";
    v[1].kind = bt::Kind::Mouse;
    v[1].connected = true;
    v[1].addr = 0x1a2b3c4d5e02ULL;
    v[2].name = L"JBL Flip 6";
    v[2].kind = bt::Kind::Speaker;
    v[2].audio = true;
    v[2].addr = 0x1a2b3c4d5e03ULL;
    v[3].name = L"Keychron K2";
    v[3].kind = bt::Kind::Keyboard;
    v[3].addr = 0x1a2b3c4d5e04ULL;
    return v;
}


const wchar_t* kSnapStages[] = {L"desktop",        L"controlcenter",  L"calendar",       L"calendar-open",  L"logomenu",       L"appmenu",        L"launcher-search", L"spotlight-settings", L"spotlight-convert", L"launcher-chrome",
                                L"launcher-grid",  L"settings-modules", L"settings-look", L"settings-dock",  L"settings-notify", L"settings-winanim",
                                L"settings-system", L"settings-about", L"banner",        L"alert",          L"intro-hello",
                                L"intro-tips",     L"chat-empty",     L"chat-working",   L"chat-done",      L"chat-activity",  L"chat-list", L"player",         L"update-available", L"update-progress",  L"update-done", L"bt-page", L"sound-page", L"bt-hud", L"bt-hud-off", L"bar-calm", L"bar-pop", L"bar-joining", L"bar-phones", L"bar-tray", L"dock-badges", L"mission", L"switcher", L"quicklook-image", L"quicklook-text", L"livetext", L"shot-thumb", L"clip", L"focus", L"wallpaper", L"settings-wallpaper", L"settings-corners", L"island", L"island-player", L"island-device", L"island-power", L"bar-stats", L"bar-privacy", L"island-camera", L"calendar-events", L"music-sources", L"markup", L"stage", L"widgets", L"perf",           L"light-desktop",  L"light-controlcenter", L"light-settings", L"light-chat",     L"light-player"};

const wchar_t* kPhaseNames[6] = {L"Dock: pointer sweeps (magnify)", L"Control Center + calendar open/close",
                                 L"Launcher grid: page slides",     L"Settings: page and module changes",
                                 L"Stress: dock ASCII background + full redraw of every window", L"Soak"};

double Percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(p * (v.size() - 1) + 0.5));
    return v[i];
}

uint64_t Ft(const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

} // namespace

// ---------------------------------------------------------------------------------------------

glass::Style AppGlassStyle() {
    const Config& c = App::Get().Cfg();
    glass::Style s;
    s.blur = static_cast<float>(c.blur);
    s.tint = c.tint / 100.0f;
    s.dark = App::Get().Dark();
    return s;
}

App& App::Get() {
    static App app;
    return app;
}

int App::Run(const std::wstring& cmdLine) {
    if (!Init(cmdLine)) {
        Shutdown();
        return exitCode_ ? exitCode_ : 3;
    }
    Loop();
    Shutdown();
    return exitCode_;
}

bool App::InitTool(bool layered) {
    if (tool_) return true; // already set up (the screenshot run shows two windows in turn)
    using SetCtx = BOOL(WINAPI*)(HANDLE);
    if (auto f = reinterpret_cast<SetCtx>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")))
        f(reinterpret_cast<HANDLE>(-4));
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MacClone.Tool";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"MacClone Setup", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            wc.hInstance, nullptr);
    if (!hwnd_) return false;
    tool_ = true;
    if (layered) Gfx::Get().ForceLayered();
    if (!Gfx::Get().Init()) return false;
    UpdateMonitor();
    UpdateTheme();
    glass::Glass::Get().Start(hwnd_, glass::kWallpaper);
    return true;
}

int App::RunTool() {
    Loop();
    return exitCode_;
}

void App::Quit(int code) {
    exitCode_ = code;
    quit_ = true;
    PostMessageW(hwnd_, WM_NULL, 0, 0);
}

bool App::Init(const std::wstring& cmd) {
    const bool safeNotice = HasArg(cmd, L"--safe-notice");
    using SetCtx = BOOL(WINAPI*)(HANDLE);
    if (auto f = reinterpret_cast<SetCtx>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")))
        f(reinterpret_cast<HANDLE>(-4)); // per-monitor v2
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!safeNotice) crash::Install();

    cfg_.Load();
    mc::SetIndonesian(cfg_.indonesian);
    ui::SetAccent(cfg_.accent);
    ui::SetFontFamily(cfg_.uiFont);
    mc::Log(L"MacClone %ls starting (%ls)", MACCLONE_VERSION, cmd.c_str());

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kShellClass;
    RegisterClassExW(&wc);
    // A real hidden top-level window: the watchdog checks that it answers, and it hears about
    // log off, theme changes and the shell restarting.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kShellClass, L"MacClone", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd_) {
        mc::Log(L"Could not create the main window (%lu)", GetLastError());
        return false;
    }

    if (HasArg(cmd, L"--layered") || HasArg(cmd, L"--snapshot")) Gfx::Get().ForceLayered();
    UpdateMonitor(); // first: the graphics device prefers the GPU of MacClone's screen
    if (!Gfx::Get().Init()) {
        mc::Log(L"Graphics could not start (Direct3D 11 / DirectComposition)");
        return false;
    }
    UpdateTheme();
    Gfx::Get().SetReleasedHook([this] { TrimSoon(3000); });
    menu_ = std::make_unique<MenuPopup>();
    menu_->Create();

    if (safeNotice) {
        // Safe mode: MacClone crashed 3 times in 2 minutes. The taskbar is back; explain, offer a retry.
        recovery::RestoreSystem();
        ShowAlert(mc::T(L"MacClone dihentikan sementara", L"MacClone was stopped for now"),
                  mc::T(L"MacClone berhenti tiba-tiba 3 kali dalam 2 menit, jadi untuk sementara dimatikan. Taskbar Windows sudah "
                        L"kembali seperti biasa dan tidak ada yang berubah di Windows. Catatan kejadiannya ada di folder log.",
                        L"MacClone stopped unexpectedly 3 times in 2 minutes, so it is off for now. The Windows taskbar is back and "
                        L"nothing in Windows was changed. The details are in the logs folder."),
                  {mc::T(L"Coba Lagi", L"Try Again"), mc::T(L"Buka Folder Log", L"Open Logs"), mc::T(L"Tutup", L"Close")},
                  [this](int b) {
                      if (b == 0) apps::OpenAsync(mc::ExePath());
                      if (b == 1) apps::OpenAsync(mc::DataDir() + L"\\logs");
                      Quit(0);
                  },
                  true);
        return true;
    }

    glass::Glass::Get().Start(hwnd_, EffectiveGlass());
    UpdateCaptureVisibility();
    UpdateWallGlassTimer();
    sys::Start(hwnd_);
    bt::Start(hwnd_);
    privacy::Start(hwnd_);
    UpdateWallpaperAccent();
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    shellHookMsg_ = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(hwnd_);
    fgHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0,
                              WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    powerNotify_ = RegisterPowerSettingNotification(hwnd_, &kPowerSaving, DEVICE_NOTIFY_WINDOW_HANDLE);
    // The battery level and the charger: Windows tells us when either changes, so the menu bar
    // stays live without any polling.
    batteryNotify_ = RegisterPowerSettingNotification(hwnd_, &kBatteryPercent, DEVICE_NOTIFY_WINDOW_HANDLE);
    sourceNotify_ = RegisterPowerSettingNotification(hwnd_, &kPowerSource, DEVICE_NOTIFY_WINDOW_HANDLE);
    // Lock and unlock (Win+L, switching users, remote desktop).
    sessionNotify_ = WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION) != FALSE;

    topSlot_ = std::make_unique<AppBarSlot>();
    bottomSlot_ = std::make_unique<AppBarSlot>();
    topSlot_->Create(ABE_TOP);
    bottomSlot_->Create(ABE_BOTTOM);
    topSlot_->Listen(true); // hears when a full-screen app opens or closes

    ApplyModules();
    if (cfg_.hideTaskbar) HideTaskbar();
    RegisterHotkeys();
    CheckFocus(); // a Focus left on (or due by its schedule) carries on
    ApplyDynamicWallpaper();
    UpdateReservedSpace();
    CheckFullscreen();
    UpdateGlassInterest();

    {
        // Read the last crash note once, whether or not the watchdog said so (and so count the
        // crash for its part).
        const crash::Last last = crash::TakeLast();
        if (HasArg(cmd, L"--recovered")) {
            std::wstring body = mc::T(L"Tadi sempat berhenti, taskbar sudah dijaga.", L"It stopped for a moment; the taskbar was kept safe.");
            if (last.found && last.turnedOff && !last.partName.empty())
                body = last.partName +
                       mc::T(L" crash dua kali, jadi dimatikan. Settings > About menyalakannya lagi.",
                             L" crashed twice, so it is off now. Settings > About turns it back on.");
            else if (last.found && !last.where.empty())
                body = mc::T(L"Berhenti saat ", L"It stopped while ") + last.where + mc::T(L". Detailnya ada di log.", L". Details are in the log.");
            Notify(mc::T(L"MacClone jalan lagi", L"MacClone is back"), body);
        }
    }
    if (!cfg_.firstRunDone && !HasArg(cmd, L"--bench") && !HasArg(cmd, L"--idle-test")) ShowIntro();
    if (HasArg(cmd, L"--settings")) OpenSettings();

    update::SetFeedOverride(cfg_.updateFeed);
    update::Updater::Get().SetWindow(hwnd_);
    if (!HasArg(cmd, L"--bench") && !HasArg(cmd, L"--idle-test") && !HasArg(cmd, L"--snapshot") && !HasArg(cmd, L"--selftest")) {
        // Back from an update: say how it went.
        const update::Outcome o = update::TakeOutcome();
        if (o.found) {
            mc::Log(L"Update result: %ls %ls %ls", o.ok ? L"ok" : L"failed", o.version.c_str(), o.error.c_str());
            update::CleanUp(); // the installer has run; its copy isn't needed any more
            updateCard_ = std::make_unique<UpdateCard>();
            if (updateCard_->Create()) updateCard_->ShowOutcome(o);
            else updateCard_.reset();
        }
        const bool soon = GetEnvironmentVariableW(L"MACCLONE_UPDATE_CHECK_NOW", nullptr, 0) > 0; // tests
        SetTimer(hwnd_, kTimerUpdate, soon ? 2000 : kUpdateFirstMs, nullptr);
        TrimSoon(kTrimAfterStartMs);
    }

    if (HasArg(cmd, L"--bench")) {
        g_bench.headless = true;
        g_bench.reportPath = ArgAfter(cmd, L"--report");
        const std::wstring secs = ArgAfter(cmd, L"--bench");
        g_bench.seconds = secs.empty() ? 20 : std::max(10.0, _wtof(secs.c_str()));
        g_bench.soak = HasArg(cmd, L"--soak");
        SetTimer(hwnd_, kTimerStartBench, 3000, nullptr); // let start-up settle first
    }
    if (HasArg(cmd, L"--snapshot")) {
        g_snap.on = true;
        g_snap.dir = ArgAfter(cmd, L"--snapshot");
        g_snap.only = ArgAfter(cmd, L"--only");
        cfg_.firstRunDone = true;
        media::SetTestSong(true); // so the music tile and player have a song to show
        SetTimer(hwnd_, kTimerSnapshot, 2500, nullptr);
    }
    if (HasArg(cmd, L"--selftest")) {
        g_test.on = true;
        g_test.reportPath = ArgAfter(cmd, L"--report");
        cfg_.firstRunDone = true;
        SetTimer(hwnd_, kTimerSelfTest, 4000, nullptr);
    }
    if (HasArg(cmd, L"--idle-test")) {
        const std::wstring secs = ArgAfter(cmd, L"--idle-test");
        g_bench.idleSeconds = secs.empty() ? 60 : std::max(5.0, _wtof(secs.c_str()));
        g_bench.reportPath = ArgAfter(cmd, L"--report");
        SetTimer(hwnd_, kTimerIdleTest, 5000, nullptr); // start measuring after start-up settles
    }
    return true;
}

void App::Shutdown() {
    if (hwnd_) {
        UnregisterHotKey(hwnd_, kHotkeyLauncher);
        for (int i = 0; i < 4; ++i) UnregisterHotKey(hwnd_, kHotkeyTile0 + i);
        UnregisterHotKey(hwnd_, kHotkeyLiveText);
        UnregisterHotKey(hwnd_, kHotkeyClip);
        for (int i = 0; i < 3; ++i) UnregisterHotKey(hwnd_, kHotkeyMusic0 + i);
        UnregisterHotKey(hwnd_, kHotkeyScrollShot);
        UnregisterHotKey(hwnd_, kHotkeyColor);
        UnregisterHotKey(hwnd_, kHotkeyMission);
        DeregisterShellHookWindow(hwnd_);
    }
    if (fgHook_) UnhookWinEvent(fgHook_);
    if (showHook_) UnhookWinEvent(showHook_);
    fgHook_ = showHook_ = nullptr;
    if (sessionNotify_) WTSUnRegisterSessionNotification(hwnd_);
    sessionNotify_ = false;
    if (powerNotify_) UnregisterPowerSettingNotification(powerNotify_);
    if (batteryNotify_) UnregisterPowerSettingNotification(batteryNotify_);
    if (sourceNotify_) UnregisterPowerSettingNotification(sourceNotify_);
    powerNotify_ = batteryNotify_ = sourceNotify_ = nullptr;
    winanim_.reset();
    g_corners.reset();
    g_perf.reset();
    if (topSlot_) topSlot_->Remove();
    if (bottomSlot_) bottomSlot_->Remove();
    sys::Stop();
    bt::Stop();
    privacy::Stop();
    tray::Stop();
    deviceHud_.reset();
    island_.reset();
    notify::Feed::Get().Stop();
    glass::Glass::Get().Stop();
    update::Updater::Get().Stop();
    update::Updater::Get().SetWindow(nullptr);
    updateCard_.reset();
    alerts_.clear();
    settings_.reset();
    intro_.reset();
    banner_.reset();
    launcher_.reset();
    mission_.reset();
    switcher::SetShotTarget(nullptr);
    switcher_.reset();
    quicklook_.reset();
    picker_.reset();
    shotWatch_.reset();
    thumb_.reset();
    clip_.reset();
    if (clipListen_) RemoveClipboardFormatListener(hwnd_);
    clipListen_ = false;
    stage_.reset(); // brings back every window it set aside
    widgets_.reset();
    cal_.reset();
    cc_.reset();
    dock_.reset();
    bar_.reset();
    menu_.reset();
    // Put Windows back exactly as it was.
    recovery::RestoreSystem();
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    mc::Log(L"MacClone ended (code %d)", exitCode_);
}

// ---- modules ---------------------------------------------------------------------------------

void App::ApplyModules() {
    // A module that is off has no window, no timer and no hook.
    if (cfg_.modMenuBar && !bar_) {
        bar_ = std::make_unique<MenuBar>();
        if (!bar_->Create()) bar_.reset();
    } else if (!cfg_.modMenuBar && bar_) {
        bar_.reset();
    }
    if (cfg_.modDock && !dock_) {
        dock_ = std::make_unique<Dock>();
        if (!dock_->Create()) dock_.reset();
    } else if (!cfg_.modDock && dock_) {
        dock_.reset();
    }
    if (cfg_.modControlCenter && !cc_) {
        cc_ = std::make_unique<ControlCenter>();
        if (!cc_->Create()) cc_.reset();
    } else if (!cfg_.modControlCenter && cc_) {
        cc_.reset();
    }
    const bool wantCal = cfg_.modMenuBar || cfg_.modNotifications;
    if (wantCal && !cal_) {
        cal_ = std::make_unique<CalendarPanel>();
        if (!cal_->Create()) cal_.reset();
    } else if (!wantCal && cal_) {
        cal_.reset();
    }
    if (cfg_.modLauncher && !launcher_) {
        launcher_ = std::make_unique<Launcher>();
        if (launcher_->Create()) launcher_->Reindex(); // index in the background so the first open is instant
        else launcher_.reset();
    } else if (!cfg_.modLauncher && launcher_) {
        launcher_.reset();
    }
    if (cfg_.switcher && !switcher_) {
        switcher_ = std::make_unique<AppSwitcher>();
        if (!switcher_->Create()) switcher_.reset();
    } else if (!cfg_.switcher && switcher_) {
        switcher_.reset();
    }
    if (cfg_.quickLook && !quicklook_) {
        quicklook_ = std::make_unique<QuickLook>();
        if (!quicklook_->Create()) quicklook_.reset();
    } else if (!cfg_.quickLook && quicklook_) {
        quicklook_.reset();
    }
    // Screenshot thumbnail: watch the screenshot folder and the clipboard.
    if (cfg_.shotThumb) {
        if (!thumb_) {
            thumb_ = std::make_unique<ShotThumb>();
            if (!thumb_->Create()) thumb_.reset();
        }
        if (thumb_ && !shotWatch_ && !g_test.on && !g_snap.on) {
            shotWatch_ = std::make_unique<shot::Watcher>();
            if (!shotWatch_->Start(shot::Folder(), hwnd_, WM_MC_SHOT)) shotWatch_.reset();
        }
    } else {
        shotWatch_.reset();
        thumb_.reset();
        shotPending_ = IconPixels();
    }
    // Clipboard history.
    if (cfg_.clipHistory && !clip_) {
        clip_ = std::make_unique<ClipPanel>();
        if (!clip_->Create()) clip_.reset();
    } else if (!cfg_.clipHistory && clip_) {
        clip_.reset();
    }
    // Both hear about clipboard changes (Windows tells MacClone; nothing polls).
    const bool listen = (thumb_ || clip_) && !g_test.on && !g_snap.on;
    if (listen && !clipListen_) clipListen_ = AddClipboardFormatListener(hwnd_);
    if (!listen && clipListen_) {
        RemoveClipboardFormatListener(hwnd_);
        clipListen_ = false;
    }
    if (hwnd_) UpdateCaptureVisibility(); // the screenshot keys are heard while the thumbnail is on
    if (cfg_.stageManager) {
        if (!stage_) {
            stage_ = std::make_unique<StageManager>();
            if (!stage_->Create()) stage_.reset();
        }
        if (stage_) stage_->SetOn(true);
    } else if (stage_) {
        stage_.reset();
    }
    if (cfg_.widgets) {
        if (!widgets_) {
            widgets_ = std::make_unique<DesktopWidgets>();
            if (!widgets_->Create()) widgets_.reset();
        }
        if (widgets_) widgets_->Configure();
    } else if (widgets_) {
        widgets_.reset();
    }
    if (cfg_.modNotifications && !banner_) {
        banner_ = std::make_unique<Banner>();
        if (!banner_->Create()) banner_.reset();
    } else if (!cfg_.modNotifications && banner_) {
        banner_.reset();
    }
    // Notifications from other apps, read from Windows' own list (no admin, nothing injected).
    if (cfg_.modNotifications && cfg_.notifyOtherApps) notify::Feed::Get().Start(hwnd_);
    else notify::Feed::Get().Stop();
    ApplyWindowsBanners();
    if (cfg_.modHotCorners && !g_corners) {
        g_corners = std::make_unique<HotCorners>();
        g_corners->Create();
    } else if (!cfg_.modHotCorners && g_corners) {
        g_corners.reset();
    }
    if (cfg_.modPerfOverlay && !g_perf) {
        g_perf = std::make_unique<PerfOverlay>();
        if (g_perf->Create()) g_perf->Start();
        else g_perf.reset();
    } else if (!cfg_.modPerfOverlay && g_perf) {
        g_perf.reset();
    }
    const bool wantAnim = cfg_.winAnim && cfg_.winAnimWarned;
    if (wantAnim && !winanim_) winanim_ = std::make_unique<WinAnim>();
    if (winanim_) winanim_->ApplyConfig();
    if (!wantAnim) winanim_.reset();
    media::SetNotifyWindow(hwnd_);
    // The menu bar's music icon needs to know when something plays.
    media::Background((cfg_.modMenuBar && cfg_.showNowPlaying) || (cfg_.widgets && cfg_.widgetMusic) || cfg_.island);
    // Calendar links: read now and every 30 minutes; nothing at all without one.
    if (!g_test.on && !g_snap.on) {
        std::vector<std::wstring> links;
        if (!cfg_.calLink.empty()) links.push_back(cfg_.calLink);
        calFeed_.Set(links, cfg_.calHolidays ? ical::HolidaysUrl(mc::Indonesian()) : L"", hwnd_);
        if (CalendarLinked()) SetTimer(hwnd_, kTimerCal, 30 * 60 * 1000, nullptr);
        else KillTimer(hwnd_, kTimerCal);
    }
    // Dynamic Island: made when it is turned on, gone when it is turned off.
    if (cfg_.island && !island_) {
        island_ = std::make_unique<Island>();
        if (island_->Create()) {
            island_->SetQuiet(fullscreen_);
            island_->OnMedia();
        } else {
            island_.reset();
        }
    } else if (!cfg_.island && island_) {
        island_.reset();
    }
    // Other apps' tray icons, only while the menu bar shows them.
    if (cfg_.modMenuBar && cfg_.trayIcons && !g_test.on && !g_snap.on) tray::Start(hwnd_);
    else if (tray::Running()) tray::Stop();
    if (bar_) bar_->OnTray();
}

void App::ApplyConfig() {
    mc::SetIndonesian(cfg_.indonesian);
    if (hwnd_ && monitor_) {
        // Settings picked another screen.
        HMONITOR want = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        for (const auto& sc : mc::Screens())
            if (!cfg_.display.empty() && !lstrcmpiW(sc.device.c_str(), cfg_.display.c_str())) want = sc.handle;
        if (want != monitor_) ScreenChanged();
    }
    ui::SetAccent(cfg_.accent);
    UpdateWallpaperAccent();
    ui::SetFontFamily(cfg_.uiFont);
    update::SetFeedOverride(cfg_.updateFeed);
    UpdateTheme();
    if (glass::Glass::Get().Requested() != EffectiveGlass()) {
        glass::Glass::Get().Stop();
        glass::Glass::Get().Start(hwnd_, EffectiveGlass());
    }
    UpdateCaptureVisibility();
    UpdateWallGlassTimer();
    ApplyModules();
    if (dock_) {
        dock_->Relayout();
        dock_->ConfigureBackground();
    }
    if (bar_) {
        bar_->Relayout();
        bar_->RestartClock();
    }
    if (cfg_.hideTaskbar && !taskbar::HiddenByUs()) HideTaskbar();
    if (!cfg_.hideTaskbar && taskbar::HiddenByUs()) ShowTaskbar();
    RegisterHotkeys();
    if (wallMode_ != -1) ApplyDynamicWallpaper(); // at startup it runs once Focus is checked
    UpdateReservedSpace();
    CheckFullscreen();
    UpdateGlassInterest();
    for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
}

// ---- taskbar ---------------------------------------------------------------------------------

void App::HideTaskbar() {
    taskbar::Hide();
    // Windows sometimes shows the taskbar again (Start menu, explorer restart). Instead of checking
    // on a timer, listen for explorer's windows being shown.
    if (showHook_) UnhookWinEvent(showHook_);
    showHook_ = nullptr;
    DWORD pid = 0;
    if (HWND tray = taskbar::ExplorerTray()) GetWindowThreadProcessId(tray, &pid);
    if (pid)
        showHook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, WinEventProc, pid, 0, WINEVENT_OUTOFCONTEXT);
}

void App::ShowTaskbar() {
    if (showHook_) UnhookWinEvent(showHook_);
    showHook_ = nullptr;
    taskbar::Restore();
}

void App::RestoreTaskbarNow() {
    cfg_.hideTaskbar = false;
    cfg_.Save();
    ShowTaskbar();
    Notify(mc::T(L"Taskbar Windows kembali", L"Windows taskbar restored"),
           mc::T(L"Bisa disembunyikan lagi di Pengaturan > Sistem.", L"You can hide it again in Settings > System."));
}

void App::PeekTray() {
    taskbar::PeekTray();
    SetTimer(hwnd_, kTimerPeek, 8500, nullptr);
}

// ---- geometry --------------------------------------------------------------------------------

void App::ScreenChanged() {
    const HMONITOR before = monitor_;
    const RECT beforeRect = monRect_;
    UpdateMonitor();
    const bool moved = before != monitor_ || !EqualRect(&beforeRect, &monRect_);
    CloseTransientPanels();
    if (bar_) bar_->Relayout();
    if (dock_) dock_->Relayout();
    if (g_corners) g_corners->Place();
    if (moved && topSlot_) {
        // The reserved strips belong to one screen: make them again on the new one.
        topSlot_->Remove();
        bottomSlot_->Remove();
        topSlot_->Create(ABE_TOP);
        bottomSlot_->Create(ABE_BOTTOM);
        topSlot_->Listen(true);
    }
    UpdateReservedSpace();
    glass::Glass::Get().Restart();
    for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
    if (moved) mc::Log(L"MacClone's screen: %ld,%ld %ldx%ld", monRect_.left, monRect_.top, monRect_.right - monRect_.left,
                       monRect_.bottom - monRect_.top);
}

void App::UpdateMonitor() {
    // The screen picked in Settings, while it is plugged in; otherwise the main screen.
    monitor_ = nullptr;
    const auto screens = mc::Screens();
    if (!cfg_.display.empty())
        for (const auto& sc : screens)
            if (!lstrcmpiW(sc.device.c_str(), cfg_.display.c_str())) monitor_ = sc.handle;
    static size_t logged = 0;
    if (screens.size() != logged) {
        logged = screens.size();
        for (const auto& sc : screens)
            mc::Log(L"Screen %ls: %ldx%ld at %ld,%ld%ls", sc.device.c_str(), sc.rect.right - sc.rect.left, sc.rect.bottom - sc.rect.top,
                    sc.rect.left, sc.rect.top, sc.primary ? L" (main)" : L"");
    }
    if (!monitor_) monitor_ = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    mc::SetHomeMonitor(monitor_);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(monitor_, &mi);
    monRect_ = mi.rcMonitor;
    UINT dpi = 96;
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static GetDpi getDpi = [] {
        HMODULE m = LoadLibraryW(L"shcore.dll");
        return m ? reinterpret_cast<GetDpi>(GetProcAddress(m, "GetDpiForMonitor")) : nullptr;
    }();
    UINT dx = 96, dy = 96;
    if (getDpi && SUCCEEDED(getDpi(monitor_, 0, &dx, &dy))) dpi = dx;
    monScale_ = dpi / 96.0f;
}

int App::MenuBarHeight() const { return bar_ ? bar_->HeightPx() : 0; }

RECT App::WorkRect() const {
    RECT r = monRect_;
    r.top += MenuBarHeight();
    if (dock_) r.bottom -= dock_->ReservedHeight();
    return r;
}

void App::UpdateReservedSpace() {
    if (!topSlot_) return;
    topSlot_->SetThickness(bar_ && !fullscreen_ ? MenuBarHeight() : 0);
    bottomSlot_->SetThickness(dock_ && cfg_.reserveSpace && !cfg_.autoHide ? dock_->ReservedHeight() : 0);
}

void App::TrimSoon(UINT ms) {
    if (hwnd_ && !tool_) SetTimer(hwnd_, kTimerTrim, ms, nullptr);
}

std::pair<double, double> App::TrimMemory(const wchar_t* why, bool force) {
    auto ws = [] {
        PROCESS_MEMORY_COUNTERS pm = {};
        pm.cb = sizeof(pm);
        return GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof(pm)) ? pm.WorkingSetSize / 1048576.0 : 0.0;
    };
    const ULONGLONG now = GetTickCount64();
    const double before = ws();
    if (!force && lastTrim_ && now - lastTrim_ < 60000) return {before, before}; // at most once a minute
    lastTrim_ = now;
    ++trims_;
    Gfx::Get().Trim();
    // Freed heap pages go back to Windows (HeapOptimizeResources, Windows 8.1 and later).
    struct {
        DWORD version, flags;
    } opt = {1, 0};
    HeapSetInformation(nullptr, static_cast<HEAP_INFORMATION_CLASS>(3), &opt, sizeof(opt));
    // Pages not touched while idle leave the working set; they come back in if used again.
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    const double after = ws();
    mc::Log(L"Memory trimmed (%ls): %.1f MB -> %.1f MB working set", why, before, after);
    return {before, after};
}

void App::Woke(const wchar_t* why) {
    // Waking from sleep sends two resume messages, often with an unlock right after: once is enough.
    const ULONGLONG now = GetTickCount64();
    if (lastWoke_ && now - lastWoke_ < 3000) return;
    lastWoke_ = now;
    ++wokeCount_;
    mc::Log(L"Back from %s: refreshing", why);
    // The screen may have changed while away (a monitor unplugged, a new resolution).
    ScreenChanged();
    // Live glass may have given up while the lock screen held the screen: try it again, and take
    // a fresh copy so the glass never shows a picture from before the lock.
    glass::Glass::Get().Resume();
    // Windows sometimes shows its taskbar again after unlock or sleep.
    if (cfg_.hideTaskbar) HideTaskbar();
    if (bar_) {
        bar_->RestartClock();
        bar_->OnStatus();
    }
    if (dock_) {
        dock_->RefreshRunning();
        dock_->UpdateBackgroundTimer();
    }
    media::Touch();
    for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
}

void App::OnPowerChanged() {
    const bool wasCharging = sys::Get().charging, hadPower = sys::Get().hasBattery;
    if (!sys::RefreshPower()) return;
    ++powerEvents_;
    const sys::Status& ps = sys::Get();
    if (island_ && hadPower && ps.hasBattery && ps.charging != wasCharging && !game_) {
        Island::Activity a;
        a.kind = Island::kPower;
        a.on = ps.charging;
        a.level = ps.battery;
        a.title = ps.charging ? mc::T(L"Mengisi daya", L"Charging") : mc::T(L"Pakai baterai", L"On battery");
        a.sub = ps.charging ? mc::T(L"Charger tersambung", L"Charger connected") : mc::T(L"Charger dilepas", L"Charger disconnected");
        island_->News(a);
    }
    if (bar_) bar_->OnStatus();
    if (cc_) cc_->OnStatus();
    if (dock_) dock_->ConfigureBackground(); // pause-on-battery may now apply
}

void App::UpdateTheme() {
    const bool d = forceDark_ || (cfg_.theme == 0 ? apps::SystemUsesDarkTheme() : cfg_.theme == 2);
    if (d != dark_ || true) {
        dark_ = d;
        ui::SetDark(dark_);
        for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
    }
}

void App::UpdateGlassInterest() {
    std::vector<RECT> rects;
    for (Surface* s : Gfx::Get().Surfaces()) {
        if (auto* g = dynamic_cast<GlassSource*>(s)) g->GlassRects(rects);
        else if (s->Visible() && s != g_perf.get()) rects.push_back(s->ScreenRect()); // panels, Settings, launcher
    }
    glass::Glass::Get().SetInterest(rects);
    glassDirty_ = false;
}

// ---- panels ----------------------------------------------------------------------------------

void App::CloseTransientPanels(Surface* except) {
    if (cc_ && cc_.get() != except) cc_->Close();
    if (cal_ && cal_.get() != except) cal_->Close();
    if (launcher_ && launcher_.get() != except) launcher_->Close();
    if (mission_ && mission_.get() != except && mission_->IsOpen()) mission_->Close();
    if (music_ && music_.get() != except) music_->Close();
    if (clip_ && clip_.get() != except && clip_->IsOpen()) clip_->Close();
    if (menu_ && menu_.get() != except && menu_->IsOpen()) menu_->Close();
}

void App::ToggleControlCenter() {
    if (!cc_) return;
    if (crash::IsOff("controlcenter")) {
        Notify(mc::T(L"Control Center mati", L"Control Center is off"),
               mc::T(L"Dua kali crash, jadi MacClone mematikannya. Settings > About > Turn parts back on menyalakannya lagi.",
                     L"It crashed twice, so MacClone turned it off. Settings > About > Turn parts back on brings it back."));
        return;
    }
    crash::Within within("controlcenter", L"Control Center");
    if (cc_->IsOpen()) {
        cc_->Close();
        return;
    }
    CloseTransientPanels(cc_.get());
    cc_->OpenAt(bar_ ? bar_->PanelAnchor(0) : POINT{monRect_.right - 8, monRect_.top});
}

void App::ToggleCalendar() {
    if (!cal_) return;
    if (cal_->IsOpen()) {
        cal_->Close();
        return;
    }
    CloseTransientPanels(cal_.get());
    cal_->OpenAt(bar_ ? bar_->PanelAnchor(1) : POINT{monRect_.right - 8, monRect_.top});
}

void App::ToggleLauncher(bool grid) {
    if (!launcher_) return;
    if (launcher_->IsOpen() && launcher_->Grid() == grid) {
        launcher_->Close();
        return;
    }
    CloseTransientPanels(launcher_.get());
    launcher_->Open(grid);
}

void App::OpenSettings(int page) {
    if (!settings_) {
        settings_ = std::make_unique<SettingsWindow>();
        if (!settings_->Create()) {
            settings_.reset();
            return;
        }
    }
    settings_->Open(page);
}

void App::OpenChat() {
    if (!chat_) {
        chat_ = std::make_unique<ChatWindow>();
        // Chats are kept in %APPDATA%\MacClone\chats; tests and snapshots keep nothing.
        if (!g_test.on && !g_snap.on) chat_->SetStoreDir(mc::DataDir() + L"\\chats");
        if (!chat_->Create()) {
            chat_.reset();
            return;
        }
    }
    chat_->Open();
}

void App::ToggleMusic(bool fromControlCenter) {
    if (!music_) {
        music_ = std::make_unique<MusicPanel>();
        if (!music_->Create()) {
            music_.reset();
            return;
        }
    }
    if (music_->IsOpen()) {
        music_->Close();
        return;
    }
    CloseTransientPanels(music_.get());
    music_->OpenAt(bar_ ? bar_->PanelAnchor(fromControlCenter ? 0 : 2) : POINT{monRect_.right - 8, monRect_.top});
}

bool App::MusicOpen() const { return music_ && music_->IsOpen(); }

void App::ShowIntro() {
    if (!intro_) {
        intro_ = std::make_unique<Intro>();
        if (!intro_->Create()) {
            intro_.reset();
            return;
        }
    }
    intro_->Play();
}

void App::ApplyWindowsBanners() {
    const bool hide = cfg_.modNotifications && cfg_.notifyOtherApps && cfg_.hideWindowsBanners &&
                      notify::Feed::Get().Working();
    if (hide) notify::HideWindowsBanners(notify::Feed::Get().KnownApps());
    else if (notify::WindowsBannersHidden()) notify::RestoreWindowsBanners();
}

void App::OnToasts() {
    for (auto& t : notify::Feed::Get().Take()) {
        Notice n;
        n.title = t.title;
        n.body = t.body;
        n.app = t.app;
        n.aumid = t.aumid;
        n.icon = t.icon;
        GetLocalTime(&n.when);
        notices_.push_back(n);
        if (notices_.size() > 50) notices_.erase(notices_.begin());
        if (Quiet()) {
            if (cfg_.focusMode) ++heldNotices_;
        } else if (banner_ && !game_) {
            banner_->Push(t.title, t.body, t.app, t.aumid, &t.icon);
        }
    }
    if (cal_) cal_->Refresh();
    if (dock_) dock_->UpdateBadges();
    ApplyWindowsBanners(); // also covers an app that notified for the first time
    if (settings_) settings_->Invalidate();
}

namespace {
// A press and release on a window, as the mouse would send them (the release runs ReleaseCapture,
// which is where the dock lost its clicks before).
void ClickAt(HWND h, POINT p) {
    const LPARAM at = MAKELPARAM(p.x, p.y);
    SendMessageW(h, WM_MOUSEMOVE, 0, at);
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(h, WM_LBUTTONUP, 0, at);
}
} // namespace

namespace {
bool MakeShortcut(const std::wstring& lnk, const std::wstring& target) {
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    link->SetPath(target.c_str());
    Microsoft::WRL::ComPtr<IPersistFile> file;
    return SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

// A picture file for tests: a soft diagonal gradient (24-bit BMP).
bool WriteTestBmp(const std::wstring& path, int w, int h) {
    const int stride = (w * 3 + 3) & ~3;
    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = h;
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biSizeImage = stride * h;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + ih.biSizeImage;
    std::vector<uint8_t> px(ih.biSizeImage, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &px[static_cast<size_t>(y) * stride + x * 3];
            const float u = static_cast<float>(x) / w, v = static_cast<float>(y) / h;
            p[0] = static_cast<uint8_t>(120 + 120 * v);     // blue
            p[1] = static_cast<uint8_t>(90 + 100 * u);      // green
            p[2] = static_cast<uint8_t>(240 - 140 * u * v); // red
        }
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    WriteFile(f, &fh, sizeof(fh), &n, nullptr);
    WriteFile(f, &ih, sizeof(ih), &n, nullptr);
    WriteFile(f, px.data(), static_cast<DWORD>(px.size()), &n, nullptr);
    CloseHandle(f);
    return true;
}

bool WriteTestText(const std::wstring& path, const std::string& utf8) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &n, nullptr);
    CloseHandle(f);
    return true;
}

void DeleteTree(const std::wstring& dir) {
    std::wstring from = dir + L'\0';
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}
} // namespace

template <class T> void AppListTest(T& t) {
    // A Start menu folder in the temp folder, shaped like the common Start Menu on a PC with
    // Chrome, 7-Zip, the Windows SDK and a game installed. Nothing is added to the real Start.
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring root = std::wstring(tmp) + L"MacCloneAppListTest";
    DeleteTree(root);
    const std::wstring progs = root + L"\\Programs", pf = root + L"\\Program Files";
    for (const std::wstring& d : {root, progs, progs + L"\\7-Zip", progs + L"\\Windows Kits", pf, pf + L"\\Chrome",
                                  pf + L"\\7-Zip", pf + L"\\431960"})
        CreateDirectoryW(d.c_str(), nullptr);
    for (const std::wstring& f : {pf + L"\\Chrome\\chrome.exe", pf + L"\\7-Zip\\7zFM.exe", pf + L"\\7-Zip\\Uninstall.exe"}) {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring s = sys;
    MakeShortcut(progs + L"\\Google Chrome.lnk", pf + L"\\Chrome\\chrome.exe");
    MakeShortcut(progs + L"\\7-Zip\\7-Zip File Manager.lnk", pf + L"\\7-Zip\\7zFM.exe");
    MakeShortcut(progs + L"\\7-Zip\\Uninstall 7-Zip.lnk", pf + L"\\7-Zip\\Uninstall.exe");
    MakeShortcut(progs + L"\\7-Zip\\7-Zip Help.lnk", pf + L"\\7-Zip\\7-zip.chm");
    MakeShortcut(progs + L"\\Windows Kits\\Application Verifier (X64).lnk", s + L"\\appverif.exe");
    MakeShortcut(progs + L"\\Windows Kits\\Debuggable Package Manager.lnk", pf + L"\\7-Zip\\7zFM.exe");
    MakeShortcut(progs + L"\\431960.lnk", pf + L"\\431960");
    MakeShortcut(progs + L"\\Disk Cleanup.lnk", s + L"\\cleanmgr.exe");
    MakeShortcut(progs + L"\\Event Viewer.lnk", s + L"\\eventvwr.msc");
    MakeShortcut(progs + L"\\Notepad.lnk", s + L"\\notepad.exe");
    const auto list = apps::IndexStartMenuFolder(progs);
    std::wstring names;
    for (const auto& a : list) names += (names.empty() ? L"" : L", ") + a.name;
    auto has = [&](const wchar_t* n) {
        for (const auto& a : list)
            if (a.name == n) return true;
        return false;
    };
    t.Check(has(L"Google Chrome") && has(L"7-Zip File Manager") && has(L"Notepad") && list.size() == 3,
            L"app list keeps real apps and leaves out uninstallers, help, SDK tools, folders and Windows Tools (" + names + L")");
    auto best = [&](const wchar_t* q) {
        int bi = -1, bs = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const int sc = apps::MatchScore(list[i].name, q);
            if (sc > bs) bs = sc, bi = static_cast<int>(i);
        }
        return bi < 0 ? std::wstring(L"nothing") : list[bi].name;
    };
    const std::wstring a = best(L"chrome"), b = best(L"CHROME"), c = best(L"chorme"), d = best(L"gc"), e = best(L"zip");
    t.Check(a == L"Google Chrome" && b == L"Google Chrome" && c == L"Google Chrome" && d == L"Google Chrome" && e == L"7-Zip File Manager",
            L"search finds Chrome by \"chrome\", \"CHROME\", \"chorme\" and \"gc\", and 7-Zip by \"zip\"");
    DeleteTree(root);
}

void App::SelfTestStep() {
    auto& t = g_test;
    switch (t.step++) {
    case 0: {
        media::Refresh(); // start the media session reader now, so step 12 can report on it
        // 0. Crash guard: a crash inside a guarded part is survived, logged and that part turned off;
        //    crash reports can name MacClone's own functions.
        t.Check(crash::TestGuard(), L"crash guard: a crash inside a guarded part is survived and the part turned off");
        {
            const std::wstring fn = crash::SymbolFor(reinterpret_cast<const void*>(&crash::TestGuard));
            t.Check(fn.find(L"TestGuard") != std::wstring::npos, L"crash report: names MacClone's own functions (" + fn + L")");
            bool survived = false;
            std::thread([&survived] {
                survived = !crash::Guard("selftest-thread", L"Self-test thread", [] {
                    volatile int* p = reinterpret_cast<int*>(16);
                    *p = 2;
                });
            }).join();
            const bool off = crash::IsOff("selftest-thread");
            crash::ResetOff();
            t.Check(survived && off && !crash::IsOff("selftest-thread"), L"crash guard: works on a worker thread too, and Turn parts back on clears it");
        }
        // 1. Toast payloads as apps send them.
        auto texts = notify::ToastTexts(
            "<toast launch=\"x\"><visual><binding template=\"ToastGeneric\"><text>Rina</text>"
            "<text>Nanti jadi ketemu jam 4? &amp; bawa &#x1F382; &lt;3</text>"
            "<text placement=\"attribution\">via Discord</text></binding></visual></toast>");
        t.Check(texts.size() == 2 && texts[0] == L"Rina" &&
                    texts[1] == L"Nanti jadi ketemu jam 4? & bawa \U0001F382 <3",
                L"toast text: title, body, entities, emoji, attribution left out");
        texts = notify::ToastTexts("<toast><visual><binding template=\"ToastText02\"><text id=\"1\"><![CDATA[Build <ok>]]></text>"
                                   "<text id=\"2\"/><text id=\"3\">line\none</text></binding></visual></toast>");
        t.Check(texts.size() == 2 && texts[0] == L"Build <ok>" && texts[1] == L"line one",
                L"toast text: CDATA, empty text, line breaks");
        t.Check(notify::ToastTexts("<toast><visual><binding><texture/></binding></visual></toast>").empty(),
                L"toast text: no <text> gives nothing");
        // 1b. Software update: versions, the feed GitHub serves, notes, SHA-256 and a download.
        {
            using namespace update;
            t.Check(Compare(L"0.0.0.10", L"0.0.0.9") > 0 && Compare(L"v0.0.0.5", L"0.0.0.5") == 0 && Compare(L"0.0.0.4", L"0.0.0.5") < 0 &&
                        Compare(L"1.0", L"0.9.9.9") > 0 && Compare(L"0.0.0.5", L"0.0.0.5.0") == 0,
                    L"update: versions compare by number (0.0.0.10 is newer than 0.0.0.9)");
            const std::string sha(64, 'a');
            const std::string gh =
                "{\"tag_name\":\"v0.0.0.9\",\"html_url\":\"https://github.com/hamadddds1/MacClone/releases/tag/v0.0.0.9\","
                "\"draft\":false,\"prerelease\":false,"
                "\"body\":\"## What's new in 0.0.0.9\\n\\n- **Updates itself**: checks\\n  GitHub and restarts.\\n- `Copy` fixed, see [docs](https://x)\\n\\n"
                "**Full Changelog**: https://github.com/x\\n\\n<!-- macclone-update {\\\"version\\\":\\\"0.0.0.9\\\",\\\"file\\\":\\\"MacCloneSetup.exe\\\","
                "\\\"size\\\":1234,\\\"sha256\\\":\\\"" + sha + "\\\"} -->\","
                "\"assets\":[{\"name\":\"MacCloneSetup.exe\",\"size\":1234,\"digest\":\"sha256:" + sha + "\","
                "\"browser_download_url\":\"https://github.com/hamadddds1/MacClone/releases/download/v0.0.0.9/MacCloneSetup.exe\"}]}";
            Release r;
            std::wstring err;
            const bool ok = ParseFeed(gh, true, r, err);
            t.Check(ok && r.version == L"0.0.0.9" && r.size == 1234 && r.sha256 == std::wstring(64, L'a') &&
                        r.url == L"https://github.com/hamadddds1/MacClone/releases/download/v0.0.0.9/MacCloneSetup.exe",
                    L"update: GitHub release with the embedded manifest is read" + (ok ? L"" : L" (" + err + L")"));
            t.Check(r.notes == L"• Updates itself: checks GitHub and restarts.\n• Copy fixed, see docs",
                    L"update: release notes become plain text (" + r.notes + L")");
            const std::wstring lead = CleanNotes(L"- **Fixed the dock.** Long details\n  that go on.\n- Plain item");
            t.Check(lead == L"• Fixed the dock.\n• Plain item", L"update: a bullet with a bold first sentence keeps just that sentence (" + lead + L")");
            std::string bad = gh;
            bad.replace(bad.find("\"digest\":\"sha256:") + 17, 1, "b");
            t.Check(!ParseFeed(bad, true, r, err), L"update: a checksum that disagrees with GitHub's is refused");
            std::string noMf = gh.substr(0, gh.find("<!--")) + "\",\"assets\":" + gh.substr(gh.find("[{"));
            t.Check(ParseFeed(noMf, true, r, err) && r.sha256 == std::wstring(64, L'a'),
                    L"update: an older release without the manifest uses GitHub's own SHA-256");
            std::string other = gh;
            other.replace(other.find("https://github.com/hamadddds1/MacClone/releases/download/"), 20, "https://evil.example/");
            t.Check(!ParseFeed(other, true, r, err), L"update: an installer from anywhere but MacClone's releases is refused");
            t.Check(!ParseFeed("{\"version\":\"0.0.0.9\",\"url\":\"https://x/y.exe\"}", false, r, err),
                    L"update: an update without a checksum is refused");

            // SHA-256 (Windows' own CNG) and a download from a local test feed.
            wchar_t tmp[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring src = std::wstring(tmp) + L"mc-update-test.bin";
            HANDLE f = CreateFileW(src.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD w = 0;
            if (f != INVALID_HANDLE_VALUE) {
                WriteFile(f, "abc", 3, &w, nullptr);
                CloseHandle(f);
            }
            const std::wstring abc = L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
            t.Check(Sha256OfFile(src) == abc, L"update: SHA-256 of a file is right");
            Release lr;
            lr.version = L"0.0.0.99";
            lr.url = src;
            lr.size = 3;
            lr.sha256 = abc;
            std::wstring file;
            const bool got = Updater::Get().DownloadNow(lr, file, err);
            t.Check(got && Sha256OfFile(file) == abc, L"update: download, size and checksum check pass" + (got ? L"" : L" (" + err + L")"));
            if (got) DeleteFileW(file.c_str());
            lr.sha256 = std::wstring(64, L'0');
            const bool wrong = Updater::Get().DownloadNow(lr, file, err);
            t.Check(!wrong && GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW((file + L".part").c_str()) == INVALID_FILE_ATTRIBUTES,
                    L"update: a download with the wrong checksum is thrown away");
            DeleteFileW(src.c_str());
        }
        // 2. The dock's Apps icon: a click must open the launcher.
        POINT p{};
        std::wstring name;
        const bool have = dock_ && dock_->TestPoint(0, &p, &name);
        t.Check(have, L"dock has an Apps icon to click");
        if (have) ClickAt(dock_->Hwnd(), p);
        SetTimer(hwnd_, kTimerSelfTest, 1500, nullptr);
        break;
    }
    case 1: {
        t.Check(launcher_ && launcher_->Visible(), L"dock click on Apps opens the launcher");
        if (launcher_ && launcher_->Visible()) ToggleLauncher(false);
        // 3. A pinned app: a click must launch it.
        POINT p{};
        std::wstring name;
        const bool have = dock_ && dock_->TestPoint(1, &p, &name);
        t.Check(have, L"dock has a pinned app to click (" + name + L")");
        t.launchesBefore = dock_ ? dock_->LaunchCount() : 0;
        if (have) ClickAt(dock_->Hwnd(), p);
        // 4. A notification from another app goes into the list and onto a banner.
        notify::Toast toast;
        toast.aumid = L"com.squirrel.Discord.Discord";
        toast.app = L"Discord";
        toast.title = L"Rina";
        toast.body = L"Test message";
        notify::Feed::Get().Start(hwnd_);
        notify::Feed::Get().InjectForTest(toast);
        SetTimer(hwnd_, kTimerSelfTest, 2500, nullptr);
        break;
    }
    case 2: {
        t.Check(dock_ && dock_->LaunchCount() == t.launchesBefore + 1, L"dock click on a pinned app launches it");
        t.Check(!notices_.empty() && notices_.back().title == L"Rina" && notices_.back().app == L"Discord", L"other app's notification reaches the list");
        t.Check(banner_ && banner_->Visible(), L"other app's notification shows a banner");
        t.lines.push_back(L"INFO  notification reader: " + notify::Feed::Get().Status());
        // 5. Settings toggles: the knob moves over several frames, with no big first jump.
        {
            float x = 0, v = 0;
            int frames = 0;
            float first = 0, peak = 0;
            while (mc::SpringStep(x, v, 1.0f, 26.0f, 0.82f, 1.0f / 60) && frames < 600) {
                if (++frames == 1) first = x;
                peak = std::max(peak, x);
            }
            t.Check(frames >= 8 && frames <= 40 && first < 0.15f && peak < 1.06f,
                    L"toggle knob slides over " + std::to_wstring(frames) + L" frames at 60 Hz (first step " +
                        std::to_wstring(static_cast<int>(first * 100)) + L"%, overshoot " +
                        std::to_wstring(static_cast<int>(std::max(0.0f, peak - 1) * 100)) + L"%)");
        }
        // 6. Banners: four arrive at once, three stay on screen as separate cards stacked downward.
        if (banner_) {
            banner_->Show(false);
            for (int i = 0; i < 4; ++i) banner_->Push(L"Test " + std::to_wstring(i), L"Banner stack test");
            std::vector<RECT> rs = banner_->CardRects();
            bool stacked = rs.size() == 3;
            for (size_t i = 1; stacked && i < rs.size(); ++i) stacked = rs[i].top > rs[i - 1].top;
            t.Check(stacked, L"banners: newest three shown, stacked top to bottom (" + std::to_wstring(rs.size()) + L" shown)");
        }
        // 7. App list: built like Start's, tools and uninstallers left out, search finds Chrome.
        AppListTest(t);
        // 8. Menus hang right under their menu bar item, with no gap.
        if (bar_ && bar_->Visible()) {
            bar_->OpenAppMenuForTest();
            const RECT p = Menu().PanelRect(), b = bar_->ScreenRect();
            const POINT a = bar_->AppMenuAnchorForTest();
            const bool under = std::abs(p.top - b.bottom) <= 1 && std::abs(p.left - a.x) <= 1;
            t.Check(under && Menu().IsOpen(), L"app menu opens right under its menu bar item (gap " + std::to_wstring(p.top - b.bottom) +
                                                  L" px, offset " + std::to_wstring(p.left - a.x) + L" px)");
            Menu().Close();
        }
        // 9. Icons: a square icon gets rounded corners; every dock tile has its own icon.
        {
            IconPixels sq;
            sq.w = sq.h = 64;
            sq.px.assign(64 * 64 * 4, 255);
            apps::RoundSquareCorners(sq);
            auto alphaAt = [&](int x, int y) { return sq.px[(static_cast<size_t>(y) * 64 + x) * 4 + 3]; };
            t.Check(alphaAt(0, 0) == 0 && alphaAt(63, 63) == 0 && alphaAt(32, 32) == 255 && alphaAt(32, 0) == 255,
                    L"square app icons get rounded corners");
            const auto [have, total] = dock_ ? dock_->IconsLoadedForTest() : std::pair<int, int>{0, 0};
            t.Check(total > 0 && have == total, L"every dock tile shows its own icon (" + std::to_wstring(have) + L" of " +
                                                    std::to_wstring(total) + L")");
        }
        // 10. Battery: a power event from Windows is handled (Wine reports no battery, so nothing changes).
        SendMessageW(hwnd_, WM_POWERBROADCAST, PBT_APMPOWERSTATUSCHANGE, 0);
        t.Check(batteryNotify_ != nullptr && sourceNotify_ != nullptr, L"battery level and charger events registered with Windows");
        // 11. MacChat: the demo reply shows every kind of activity, and a sent message gets a reply
        // through the worker thread.
        OpenChat();
        if (chat_) {
            chat_->TestReplay(L"Find why my windows show square corners", -1, false);
            const auto st = chat_->LastReplyStats();
            t.Check(st.thinking >= 1 && st.tools >= 3 && st.edits >= 1 && st.todos == 1 && st.textChars > 200 && st.done,
                    L"MacChat demo reply: thinking " + std::to_wstring(st.thinking) + L", tools " + std::to_wstring(st.tools) +
                        L", edits " + std::to_wstring(st.edits) + L", plan " + std::to_wstring(st.todos) + L", " +
                        std::to_wstring(st.textChars) + L" characters of answer");
            t.Check(chat_->Demo() == !macchat::Configured(),
                    macchat::Configured() ? L"MacChat uses the API in macchat_api.cpp (not the demo)"
                                          : L"MacChat runs in Demo mode while macchat_api.cpp is empty");
            {
                const std::wstring why = chat_->TestSaveLoad(mc::DataDir() + L"\\selftest-chats");
                t.Check(why.empty(), L"MacChat keeps chats: a saved chat (with its activity, pin and an odd name) reads back the same" +
                                         (why.empty() ? std::wstring() : L" (" + why + L")"));
                const int before = chat_->ChatCount();
                chat_->TestFillList();
                t.Check(chat_->ChatCount() == before + 6, L"MacChat chat list: pinned and older chats sort into their sections");
                t.Check(chat_->TestRename(L"Renamed chat"), L"MacChat chat list: a chat can be renamed in place");
            }
            chat_->TestSend(L"Hi");
            t.Check(chat_->LastReplyStats().streaming, L"MacChat: a sent message starts a reply");
        } else {
            t.Check(false, L"MacChat window opens");
        }
        // 14. Other apps' tray icons: Windows' message format is read right, a hidden icon leaves the
        // bar, and a click reaches the app the way Explorer sends it.
        {
            tray::ClearForTest();
            const DWORD me = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(hwnd_));
            const UINT cb = WM_APP + 77;
            HICON ic = LoadIconW(nullptr, IDI_APPLICATION);
            auto add = tray::Pack(NIM_ADD, me, 7, NIF_MESSAGE | NIF_ICON | NIF_TIP, cb, L"Test app\nsecond line");
            reinterpret_cast<DWORD*>(add.data())[2 + 5] = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(ic)); // nid.hIcon
            tray::Parsed p;
            t.Check(tray::Parse(add.data(), add.size(), p) && p.message == NIM_ADD && p.id == 7 && p.callback == cb && p.tip.size() > 8,
                    L"tray: Windows' icon message is read field by field");
            tray::FeedForTest(add);
            tray::FeedForTest(tray::Pack(NIM_SETVERSION, me, 7, 0, 0, L"", 0, 0, NOTIFYICON_VERSION_4));
            auto items = tray::Items();
            t.Check(items.size() == 1 && items[0].tip == L"Test app" && !items[0].icon.Empty() && items[0].version == NOTIFYICON_VERSION_4,
                    L"tray: an app's icon shows with its tooltip's first line");
            if (!items.empty()) {
                t.trayMsgs.clear();
                tray::Click(items[0], tray::Mouse::Left, POINT{100, 20});
                tray::Click(items[0], tray::Mouse::Right, POINT{100, 20});
                const std::vector<UINT> want = {WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, NIN_SELECT,
                                                WM_MOUSEMOVE, WM_RBUTTONDOWN, WM_RBUTTONUP, WM_CONTEXTMENU};
                t.Check(t.trayMsgs == want, L"tray: left and right clicks reach the app as Explorer sends them");
            }
            tray::FeedForTest(tray::Pack(NIM_MODIFY, me, 7, NIF_STATE, 0, L"", NIS_HIDDEN, NIS_HIDDEN));
            const bool hid = tray::Items().empty();
            tray::FeedForTest(tray::Pack(NIM_MODIFY, me, 7, NIF_STATE, 0, L"", 0, NIS_HIDDEN));
            const bool back = tray::Items().size() == 1;
            tray::FeedForTest(tray::Pack(NIM_DELETE, me, 7, 0, 0, L""));
            t.Check(hid && back && tray::Items().empty(), L"tray: icons hide, come back and go away when their app says");
            t.Check(!taskbar::IsTaskbarWindow(nullptr) && taskbar::ExplorerTray() != hwnd_, L"tray: MacClone never mistakes itself for the taskbar");
        }
        // 29. Live Text: the picture helpers, the frozen-screen picker (a drag gives the right pixels,
        //     a click in colour mode the right colour), reading fails politely where Windows can't
        //     read text, and a result lands on the clipboard.
        {
            const bool scale = ocr::ScaleFor(300, 40, 4000) == 3 && ocr::ScaleFor(1200, 800, 4000) == 2 &&
                               ocr::ScaleFor(3000, 100, 4000) == 1 && ocr::ScaleFor(5000, 10, 4000) == 0 && ocr::ScaleFor(0, 5, 4000) == 0;
            IconPixels two;
            two.w = two.h = 2;
            two.px = {0, 0, 0, 255, 200, 200, 200, 255, 200, 200, 200, 255, 0, 0, 0, 255};
            const IconPixels big = ocr::Enlarge(two, 2);
            const bool enlarge = big.w == 4 && big.h == 4 && big.px[0] == 0 && big.px[(3 * 4 + 3) * 4] == 0 &&
                                 big.px[3 * 4] == 200 && big.px[(1 * 4 + 1) * 4] > 0 && big.px[(1 * 4 + 1) * 4] < 200;
            const bool join = ocr::JoinLines({L"  Hello world ", L"", L"   ", L"second"}) == L"Hello world\nsecond";
            t.Check(scale && enlarge && join, L"Live Text: small areas are enlarged smoothly and lines are joined");

            IconPixels shot;
            shot.w = 200;
            shot.h = 100;
            shot.px.resize(200 * 100 * 4);
            for (int y = 0; y < 100; ++y)
                for (int x = 0; x < 200; ++x) {
                    uint8_t* q = &shot.px[(static_cast<size_t>(y) * 200 + x) * 4];
                    q[0] = static_cast<uint8_t>(x), q[1] = static_cast<uint8_t>(y), q[2] = 7, q[3] = 255;
                }
            const RECT mon = {1000, 50, 1200, 150};
            ScreenPicker* pk = Picker();
            ScreenPicker::Pick got;
            int calls = 0;
            bool region = false, color = false, cancel = false;
            if (pk) {
                pk->StartForTest(shot, mon, ScreenPicker::Mode::Region, L"test", [&](const ScreenPicker::Pick& p) { got = p, ++calls; });
                const float s = pk->Scale();
                pk->DragForTest(POINT{static_cast<LONG>(150 * s), static_cast<LONG>(80 * s)}, POINT{static_cast<LONG>(10 * s), static_cast<LONG>(20 * s)});
                region = calls == 1 && got.ok && !pk->IsOpen() && got.img.w == static_cast<int>(std::lround(150 * s)) - static_cast<int>(std::lround(10 * s)) &&
                         got.screen.left == mon.left + std::lround(10 * s) && got.img.px[0] == static_cast<uint8_t>(std::lround(10 * s));
                pk->StartForTest(shot, mon, ScreenPicker::Mode::Color, L"", [&](const ScreenPicker::Pick& p) { got = p, ++calls; });
                pk->PointForTest(POINT{37, 64});
                color = calls == 2 && got.ok && got.color == RGB(7, 64, 37);
                pk->StartForTest(shot, mon, ScreenPicker::Mode::Region, L"", [&](const ScreenPicker::Pick& p) { got = p, ++calls; });
                pk->Cancel();
                cancel = calls == 3 && !got.ok && !pk->IsOpen();
            }
            const RECT sp = capture::Span(POINT{5, 9}, POINT{2, 1});
            const IconPixels edge = capture::Crop(shot, RECT{190, 90, 260, 140});
            const bool helpers = sp.left == 2 && sp.top == 1 && sp.right == 5 && sp.bottom == 9 && edge.w == 10 && edge.h == 10;
            t.Check(region && color && cancel && helpers, L"Live Text: the screen picker returns the dragged area, the clicked colour, or nothing on Esc");

            const ocr::Result r = ocr::Read(two);
            const bool polite = r.ok || !r.error.empty();
            auto* fake = new ocr::Result();
            fake->ok = true;
            fake->text = L"MacClone Live Text \u2713";
            fake->tag = ocr::kTagLiveText;
            OnLiveTextRead(fake);
            std::wstring clip;
            if (OpenClipboard(hwnd_)) {
                if (HANDLE hd = GetClipboardData(CF_UNICODETEXT))
                    if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(hd))) {
                        clip = p;
                        GlobalUnlock(hd);
                    }
                CloseClipboard();
            }
            t.Check(polite && clip == L"MacClone Live Text \u2713",
                    L"Live Text: reading says why when Windows can't, and read text is copied to the clipboard");
        }

        // 30. Screenshot thumbnail: Mac-style names, clipboard bitmaps read the right way up, PNGs
        //     saved and read back, the folder watcher reports new pictures (but not MacClone's own),
        //     a clipboard picture after a screenshot key is picked up, and the thumbnail leaves by itself.
        {
            SYSTEMTIME st = {};
            st.wYear = 2026, st.wMonth = 12, st.wDay = 9, st.wHour = 7, st.wMinute = 5, st.wSecond = 3;
            const bool name = shot::FileName(st) == L"Screenshot 2026-12-09 at 07.05.03.png";
            // A 3x2 bottom-up 24-bit DIB: bottom row blue, top row red.
            std::vector<uint8_t> dib(sizeof(BITMAPINFOHEADER) + 2 * 12, 0);
            auto* bh = reinterpret_cast<BITMAPINFOHEADER*>(dib.data());
            *bh = {sizeof(BITMAPINFOHEADER), 3, 2, 1, 24, BI_RGB};
            uint8_t* rows = dib.data() + sizeof(BITMAPINFOHEADER);
            for (int x = 0; x < 3; ++x) rows[x * 3 + 0] = 255, rows[12 + x * 3 + 2] = 255;
            IconPixels fromDib;
            const bool dibOk = shot::PixelsFromDib(dib.data(), dib.size(), fromDib) && fromDib.w == 3 && fromDib.h == 2 &&
                               fromDib.px[2] == 255 && fromDib.px[0] == 0 && fromDib.px[3] == 255 && fromDib.px[12] == 255 &&
                               fromDib.px[14] == 0 && !shot::PixelsFromDib(dib.data(), 20, fromDib);

            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring dir = std::wstring(tmp) + L"mc-shot-test";
            CreateDirectoryW(dir.c_str(), nullptr);
            IconPixels pic;
            pic.w = 64, pic.h = 40;
            pic.px.resize(64 * 40 * 4);
            for (int i = 0; i < 64 * 40; ++i) pic.px[i * 4 + 0] = 30, pic.px[i * 4 + 1] = 140, pic.px[i * 4 + 2] = 220, pic.px[i * 4 + 3] = 255;
            const std::wstring own = dir + L"\\own.png";
            DeleteFileW(own.c_str());
            ql::Preview back;
            const bool png = shot::SavePng(pic, own) && ql::Load(own, 640, back) && back.kind == ql::Preview::Image &&
                             back.px.w == 64 && back.px.h == 40 && back.px.px[1] == 140;
            t.Check(name && dibOk && png, L"Screenshots: Mac-style names, clipboard bitmaps read upright, PNGs saved and read back");

            // The watcher: a new picture is reported once it's written; one MacClone saved itself is not.
            auto waitShot = [&](double secs) {
                std::wstring got;
                const double end = mc::Now() + secs;
                MSG msg;
                while (got.empty() && mc::Now() < end) {
                    if (PeekMessageW(&msg, hwnd_, WM_MC_SHOT, WM_MC_SHOT, PM_REMOVE)) {
                        std::unique_ptr<shot::Ready> r(reinterpret_cast<shot::Ready*>(msg.lParam));
                        if (!r->px.Empty()) got = r->path;
                    } else {
                        Sleep(20);
                    }
                }
                return got;
            };
            bool watch = false, skipsOwn = false;
            {
                shot::Watcher w;
                if (w.Start(dir, hwnd_, WM_MC_SHOT)) {
                    const std::wstring mine = dir + L"\\mine.png", theirs = dir + L"\\theirs.png";
                    DeleteFileW(mine.c_str());
                    DeleteFileW(theirs.c_str());
                    shot::MarkOwn(mine);
                    shot::SavePng(pic, mine);
                    skipsOwn = waitShot(1.2).empty();
                    shot::SavePng(pic, theirs);
                    watch = !lstrcmpiW(waitShot(4.0).c_str(), theirs.c_str());
                    DeleteFileW(mine.c_str());
                    DeleteFileW(theirs.c_str());
                }
            }
            DeleteFileW(own.c_str());
            RemoveDirectoryW(dir.c_str());
            t.Check(watch && skipsOwn, L"Screenshots: the folder watcher reports a new picture, not one MacClone saved");

            // A picture copied right after a screenshot key is kept for the thumbnail; one copied
            // without a key is ignored.
            bool clip = false, noKey = false, leaves = false;
            if (thumb_) {
                auto putDib = [&] {
                    if (!OpenClipboard(hwnd_)) return false;
                    EmptyClipboard();
                    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, dib.size());
                    bool ok = false;
                    if (g) {
                        memcpy(GlobalLock(g), dib.data(), dib.size());
                        GlobalUnlock(g);
                        ok = SetClipboardData(CF_DIB, g) != nullptr;
                        if (!ok) GlobalFree(g);
                    }
                    CloseClipboard();
                    return ok;
                };
                shotKeyAt_ = -1000;
                shotPending_ = IconPixels();
                noKey = putDib() && (OnClipboardChanged(), shotPending_.Empty());
                shotKeyAt_ = mc::Now();
                clip = putDib() && (OnClipboardChanged(), shotPending_.w == 3 && shotPending_.h == 2);
                KillTimer(hwnd_, kTimerShotSave);
                shotPending_ = IconPixels();
                thumb_->Present(L"", pic);
                const bool open = thumb_->IsOpen();
                thumb_->TickForTest(2.0);
                const bool stays = thumb_->IsOpen();
                thumb_->TickForTest(6.0);
                leaves = open && stays && !thumb_->IsOpen();
                thumb_->Show(false);
            }
            t.Check(clip && noKey && leaves, L"Screenshots: a picture copied after a screenshot key shows a thumbnail that slides away after 5 s");
        }

        // 31. Clipboard history: the same thing copied again moves up, pins survive Clear and the
        //     limits, search needs every word, private copies (password managers) are never kept,
        //     text, files and pictures go back on the clipboard as they came, and pasting moves
        //     the item to the top.
        {
            clip::History h;
            auto text = [](const std::wstring& t, double at) {
                clip::Item it;
                it.text = t;
                it.hash = clip::Hash(t.data(), t.size() * sizeof(wchar_t));
                it.at = at;
                return it;
            };
            h.Add(text(L"alpha one", 1));
            h.Add(text(L"beta two", 2));
            h.Add(text(L"alpha one", 3));
            const bool dedupe = h.Items().size() == 2 && h.Items()[0].text == L"alpha one" && h.Items()[0].at == 3;
            h.TogglePin(1); // "beta two"
            for (int i = 0; i < 80; ++i) h.Add(text(L"item " + std::to_wstring(i), 10 + i));
            bool pinKept = false;
            for (const auto& it : h.Items()) pinKept |= it.pinned && it.text == L"beta two";
            const bool limit = h.Items().size() == clip::History::kMax + 1 && pinKept && h.Items()[0].text == L"item 79";
            const auto f = h.Filter(L"ITEM 7");
            const auto f2 = h.Filter(L"beta  two");
            const bool filter = f.size() == 15 /* every word: "item" and "7" */ && f2.size() == 1 && h.Items()[f2[0]].pinned && h.Filter(L"").size() == h.Items().size();
            h.Clear();
            const bool cleared = h.Items().size() == 1 && h.Items()[0].pinned;
            clip::Item files;
            files.kind = clip::Item::Files;
            files.text = L"C:\\a\\report.pdf\nC:\\b\\photo.jpg";
            const bool lines = text(L"  hello\r\n\tworld  ", 0).Line() == L"hello world" && files.Line() == L"report.pdf, photo.jpg" &&
                               clip::Age(5) == mc::T(L"baru", L"now") && clip::Age(300) == L"5m";
            t.Check(dedupe && limit && filter && cleared && lines,
                    L"Clipboard history: repeats move up, pins survive Clear and the limit, search matches every word");

            IconPixels pic;
            pic.w = 40, pic.h = 30;
            pic.px.resize(40 * 30 * 4);
            for (size_t i = 0; i < pic.px.size(); i += 4) pic.px[i] = 10, pic.px[i + 1] = 200, pic.px[i + 2] = 90, pic.px[i + 3] = 255;
            std::vector<uint8_t> png;
            IconPixels back;
            const bool pngOk = clip::EncodePng(pic, png) && png.size() < pic.px.size() && clip::DecodePng(png, back) && back.w == 40 &&
                               back.h == 30 && back.px[1] == 200 && clip::Shrink(pic, 10).w == 10 && clip::Shrink(pic, 10).h == 7;

            // Round trips through the real clipboard.
            bool privSkipped = false, textRt = false, filesRt = false, imageRt = false;
            HWND owner = hwnd_;
            if (OpenClipboard(owner)) {
                EmptyClipboard();
                const std::wstring secret = L"hunter2";
                HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (secret.size() + 1) * sizeof(wchar_t));
                memcpy(GlobalLock(g), secret.c_str(), (secret.size() + 1) * sizeof(wchar_t));
                GlobalUnlock(g);
                SetClipboardData(CF_UNICODETEXT, g);
                HGLOBAL mark = GlobalAlloc(GMEM_MOVEABLE, 4);
                SetClipboardData(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), mark);
                CloseClipboard();
                clip::Item it;
                privSkipped = !clip::Read(owner, it);
            }
            {
                clip::Item in = text(L"MacClone clip \u2713", 0), out;
                textRt = clip::Write(owner, in) && clip::Read(owner, out) && out.kind == clip::Item::Text && out.text == in.text && out.hash == in.hash;
                clip::Item fout;
                filesRt = clip::Write(owner, files) && clip::Read(owner, fout) && fout.kind == clip::Item::Files && fout.text == files.text;
                clip::Item img;
                img.kind = clip::Item::Image;
                img.png = png;
                img.w = 40, img.h = 30;
                clip::Item iout;
                imageRt = clip::Write(owner, img) && clip::Read(owner, iout) && iout.kind == clip::Item::Image && iout.w == 40 && iout.h == 30 &&
                          !iout.png.empty() && iout.hash == clip::Hash(pic.px.data(), pic.px.size());
            }
            t.Check(pngOk && privSkipped && textRt && filesRt && imageRt,
                    L"Clipboard history: password-manager copies are skipped; text, files and pictures go back on the clipboard intact");

            bool paste = false;
            if (clip_) {
                clip::History& ch = clip_->History();
                ch.Clear();
                ch.Add(text(L"first copied", mc::Now() - 100));
                ch.Add(text(L"second copied", mc::Now() - 50));
                clip_->SetQueryForTest(L"");
                clip_->Paste(1, false); // "first copied"
                std::wstring got;
                if (OpenClipboard(hwnd_)) {
                    if (HANDLE hd = GetClipboardData(CF_UNICODETEXT))
                        if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(hd))) {
                            got = p;
                            GlobalUnlock(hd);
                        }
                    CloseClipboard();
                }
                clip_->SetQueryForTest(L"copied");
                paste = got == L"first copied" && ch.Items().size() == 2 && ch.Items()[0].text == L"first copied" &&
                        clip_->ShownForTest().size() == 2 && !clip_->IsOpen();
                ch.Clear();
            }
            t.Check(paste, L"Clipboard history: choosing an item puts it on the clipboard and moves it to the top");
        }

        // 32. Focus: when "an hour", "this evening" and "tomorrow morning" end, the Sleep schedule's
        //     window across midnight, banners held while a Focus is on and counted in one banner
        //     when it ends, and a Focus whose time is up turns itself off.
        {
            tm base = {};
            base.tm_year = 2026 - 1900, base.tm_mon = 11, base.tm_mday = 11, base.tm_hour = 10, base.tm_isdst = -1;
            const time_t ten = mktime(&base);
            base.tm_hour = 3;
            const time_t three = mktime(&base);
            base.tm_hour = 18, base.tm_min = 50;
            const time_t late = mktime(&base);
            auto hourOf = [](time_t v, int* day = nullptr) {
                tm t = {};
                localtime_s(&t, &v);
                if (day) *day = t.tm_mday;
                return t.tm_hour * 60 + t.tm_min;
            };
            int d1 = 0, d2 = 0;
            const bool spans = focus::Until(focus::kHour, ten) == ten + 3600 && hourOf(focus::Until(focus::kEvening, ten)) == 19 * 60 &&
                               hourOf(focus::Until(focus::kMorning, ten), &d1) == 8 * 60 && d1 == 12 &&
                               hourOf(focus::Until(focus::kMorning, three), &d2) == 8 * 60 && d2 == 11 &&
                               focus::Until(focus::kEvening, late) == late + 3600 && focus::Until(focus::kForever, ten) == 0 &&
                               focus::EveningLeft(ten) && !focus::EveningLeft(late);
            const bool window = focus::InWindow(23 * 60, 7 * 60, 30) && focus::InWindow(23 * 60, 7 * 60, 23 * 60 + 5) &&
                                !focus::InWindow(23 * 60, 7 * 60, 12 * 60) && !focus::InWindow(23 * 60, 7 * 60, 7 * 60) &&
                                focus::InWindow(60, 120, 90) && !focus::InWindow(60, 60, 60) && focus::SecondsUntil(11 * 60, ten) == 3600 &&
                                focus::SecondsUntil(10 * 60, ten) == 86400;
            const bool text = focus::UntilText(0, ten) == mc::T(L"Nyala", L"On") &&
                              focus::UntilText(focus::Until(focus::kEvening, ten), ten) == std::wstring(mc::T(L"Sampai ", L"Until ")) + L"19:00";
            t.Check(spans && window && text, L"Focus: an hour, this evening and tomorrow morning end at the right time; Sleep spans midnight");

            bool held = false, summary = false, expired = false;
            if (banner_) {
                banner_->Show(false);
                SetFocusMode(focus::kWork, focus::kHour);
                const time_t now = time(nullptr);
                const bool on = FocusMode() == focus::kWork && Quiet() && FocusUntil() >= now + 3590 && FocusUntil() <= now + 3610;
                Notify(L"Test notice", L"Should stay quiet");
                Notify(L"Test notice 2", L"Should stay quiet too");
                held = on && HeldNoticesForTest() == 2 && !banner_->Visible();
                SetFocusMode(focus::kOff, focus::kForever);
                summary = FocusMode() == focus::kOff && HeldNoticesForTest() == 0 && banner_->Visible();
                banner_->Show(false);
                cfg_.focusMode = focus::kDnd;
                cfg_.focusUntil = static_cast<int>(time(nullptr)) - 5;
                CheckFocus();
                expired = FocusMode() == focus::kOff && cfg_.focusUntil == 0;
                banner_->Show(false);
            }
            t.Check(held && summary && expired, L"Focus: banners stay quiet and are counted in one banner at the end; time's up turns it off");
        }

        // 33. Dynamic wallpaper: the sky's colors through the day, which folder picture shows when,
        //     when the next one comes, and a painted sky saved as a JPEG that loads back.
        {
            auto lum = [](COLORREF c) { return GetRValue(c) + GetGValue(c) + GetBValue(c); };
            const wall::Colors noon = wall::SkyAt(12 * 60), night = wall::SkyAt(0), dusk = wall::SkyAt(18 * 60 + 20);
            const bool colors = GetBValue(noon.top) > GetRValue(noon.top) && lum(noon.horizon) > lum(night.horizon) + 200 &&
                                night.night > 0.95f && noon.night < 0.01f && GetRValue(dusk.horizon) > GetBValue(dusk.horizon) &&
                                wall::SkyAt(1440 + 30).top == wall::SkyAt(30).top;
            const bool pick = wall::PickIndex(2, 7 * 60) == 0 && wall::PickIndex(2, 19 * 60) == 1 && wall::PickIndex(2, 3 * 60) == 1 &&
                              wall::PickIndex(4, 6 * 60) == 0 && wall::PickIndex(4, 12 * 60) == 1 && wall::PickIndex(4, 5 * 60 + 59) == 3 &&
                              wall::PickIndex(0, 0) == -1 && wall::SecondsToNext(2, 17 * 60) == 3600 && wall::SecondsToNext(2, 5 * 60) == 3600 &&
                              wall::SecondsToNext(1, 0) == 0 && wall::SecondsToNext(0, 61) == 19 * 60 && wall::SecondsToNext(3, 6 * 60) == 480 * 60;
            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring dir = std::wstring(tmp) + L"macclone-wall-test";
            CreateDirectoryW(dir.c_str(), nullptr);
            for (const wchar_t* n : {L"10 dusk.jpg", L"2 noon.png", L"1 dawn.JPG", L"notes.txt"}) {
                HANDLE f = CreateFileW((dir + L"\\" + n).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            }
            const auto pics = wall::FolderPictures(dir);
            const bool folder = pics.size() == 3 && mc::EndsWithI(pics[0], L"1 dawn.JPG") && mc::EndsWithI(pics[1], L"2 noon.png") &&
                                mc::EndsWithI(pics[2], L"10 dusk.jpg");
            const IconPixels a = wall::RenderSky(320, 180, 12 * 60), b = wall::RenderSky(320, 180, 0);
            auto avg = [](const IconPixels& im) {
                double sum = 0;
                for (size_t i = 0; i < im.px.size(); i += 4) sum += im.px[i] + im.px[i + 1] + im.px[i + 2];
                return sum / (im.px.size() / 4);
            };
            const std::wstring jpg = dir + L"\\sky.jpg";
            const bool saved = wall::SaveJpeg(a, jpg);
            ql::Preview back;
            const bool loaded = ql::Load(jpg, 400, back) && back.kind == ql::Preview::Image && back.imgW == 320;
            const bool paint = a.w == 320 && a.h == 180 && avg(a) > avg(b) + 120 && saved && loaded;
            for (const wchar_t* n : {L"10 dusk.jpg", L"2 noon.png", L"1 dawn.JPG", L"notes.txt", L"sky.jpg"}) DeleteFileW((dir + L"\\" + n).c_str());
            RemoveDirectoryW(dir.c_str());
            t.Check(colors && pick, L"Dynamic wallpaper: the sky's colors through the day, and which picture shows when");
            t.Check(folder && paint, L"Dynamic wallpaper: a folder's pictures in name order; a painted sky saves and loads back");
        }

        // 34. Hot corners: the new actions run (Do Not Disturb on and off, clipboard history), and a
        //     corner that wants a key held runs only with that key.
        {
            const bool keys = HotCornerKeysOk(0, false, false, false) && HotCornerKeysOk(1, true, false, false) &&
                              !HotCornerKeysOk(1, false, true, true) && HotCornerKeysOk(2, false, true, false) &&
                              !HotCornerKeysOk(3, true, true, false) && HotCornerKeysOk(3, false, false, true);
            const int keep = cfg_.hotCorner[0];
            const bool g = game_, f = fullscreen_;
            game_ = fullscreen_ = false;
            cfg_.hotCorner[0] = 10;
            RunHotCorner(0);
            const bool dndOn = FocusMode() == focus::kDnd && FocusUntil() == 0;
            RunHotCorner(0);
            const bool dndOff = FocusMode() == focus::kOff;
            if (banner_) banner_->Show(false);
            bool clipOk = true;
            if (clip_) {
                cfg_.hotCorner[0] = 9;
                RunHotCorner(0);
                clipOk = clip_->Visible();
                RunHotCorner(0);
                clipOk = clipOk && (!clip_->Visible() || clip_->Closing());
            }
            cfg_.hotCorner[0] = keep;
            game_ = g, fullscreen_ = f;
            t.Check(keys && dndOn && dndOff && clipOk, L"Hot corners: Do Not Disturb and clipboard history from a corner; a corner's key is needed");
        }

        // 35. Dynamic Island: news opens it, it goes back by itself, it opens into a player while a
        //     song plays, and it stays away during full-screen apps.
        if (island_) {
            Island::Activity a;
            a.kind = Island::kPower;
            a.on = true;
            a.level = 0.5f;
            a.title = L"Charging";
            island_->News(a);
            const bool news = island_->StateForTest() == Island::kNews && island_->Visible();
            island_->EndNewsForTest();
            const bool playing = media::Current().playing;
            const bool back = island_->StateForTest() == (playing ? Island::kCompact : Island::kHidden);
            bool player = true;
            if (playing) {
                island_->HoverForTest(true);
                player = island_->StateForTest() == Island::kPlayer;
                island_->HoverForTest(false);
            }
            island_->SetQuiet(true);
            const bool quiet = island_->StateForTest() == Island::kHidden;
            island_->News(a);
            const bool stillQuiet = island_->StateForTest() == Island::kHidden;
            island_->EndNewsForTest();
            island_->SetQuiet(false);
            t.Check(news && back && player && quiet && stillQuiet,
                    L"Dynamic Island: news opens it and it goes back; a song opens into a player; full screen keeps it away");
        }

        // 36. Menu bar stats: processor use from two reads, memory and readable speeds.
        {
            const bool cpu = std::fabs(stats::CpuFrom(100, 200, 100, 150, 300, 200) - 0.75f) < 0.001f &&
                             stats::CpuFrom(0, 100, 0, 100, 200, 0) == 0.0f && stats::CpuFrom(5, 5, 5, 5, 5, 5) == 0.0f;
            stats::Poll();
            const stats::Sample s = stats::Poll();
            const bool mem = s.valid && s.ramTotal > 0 && s.ram > 0 && s.ram <= 1 && s.cpu >= 0 && s.cpu <= 1;
            const bool text = stats::Rate(500) == L"0 KB/s" && stats::Rate(2048) == L"2.0 KB/s" &&
                              stats::Rate(25.0 * 1024 * 1024) == L"25 MB/s" && stats::Size(8ull << 30) == L"8.0 GB";
            t.Check(cpu && mem && text && !stats::TopMemory(3).empty(),
                    L"Menu bar stats: CPU from two reads, memory in use, speeds and sizes read well, the heaviest apps");
        }

        // 37. Camera and microphone: Windows' entries read as app names, in use means started and
        //     not stopped, and a new user of the camera opens the island.
        {
            const bool names = privacy::FriendlyName(L"C:#Program Files#Zoom#bin#Zoom.exe") == L"Zoom" &&
                               privacy::FriendlyName(L"Microsoft.WindowsCamera_8wekyb3d8bbwe") == L"Camera" &&
                               privacy::FriendlyName(L"C:#Users#me#AppData#Local#Discord#app-1.0#discord.exe") == L"Discord";
            const bool use = privacy::InUse(133500000000000000ull, 0) && !privacy::InUse(133500000000000000ull, 133500000100000000ull) &&
                             !privacy::InUse(0, 0);
            std::vector<privacy::User> users = {{L"Zoom", true, true}};
            privacy::SetTestUsers(&users);
            privacyWas_.clear();
            const bool keepGame = game_;
            game_ = false;
            OnPrivacy();
            const bool dots = privacy::CameraOn() && privacy::MicOn();
            const bool news = !island_ || (island_->StateForTest() == Island::kNews && island_->NewsForTest().kind == Island::kPrivacy &&
                                           island_->NewsForTest().on);
            if (island_) island_->EndNewsForTest();
            privacy::SetTestUsers(nullptr);
            OnPrivacy();
            game_ = keepGame;
            t.Check(names && use && dots && news && !privacy::CameraOn(),
                    L"Camera and microphone: app names, in use or not, the dot and the island");
        }

        // 38. Calendar links: events read from iCal text (UTC, all-day, weekly on two days, yearly,
        //     a skipped date, folded lines), and the calendar lists the chosen day's events.
        {
            const std::string ics =
                "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nDTSTART:20270104T020000Z\r\nDTEND:20270104T030000Z\r\nSUMMARY:Design re\r\n view\r\nEND:VEVENT\r\n"
                "BEGIN:VEVENT\r\nDTSTART;VALUE=DATE:20270117\r\nDTEND;VALUE=DATE:20270118\r\nSUMMARY:Isra Mi'raj\r\nEND:VEVENT\r\n"
                "BEGIN:VEVENT\r\nDTSTART;TZID=Asia/Jakarta:20270104T090000\r\nDTEND;TZID=Asia/Jakarta:20270104T093000\r\n"
                "RRULE:FREQ=WEEKLY;BYDAY=MO,WE;COUNT=4\r\nEXDATE;TZID=Asia/Jakarta:20270106T090000\r\nSUMMARY:Gym\r\n"
                "BEGIN:VALARM\r\nSUMMARY:not this\r\nEND:VALARM\r\nEND:VEVENT\r\n"
                "BEGIN:VEVENT\r\nDTSTART;VALUE=DATE:20200214\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Anniversary\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
            tm a = {}, b = {};
            a.tm_year = 126, a.tm_mon = 11, a.tm_mday = 1, a.tm_isdst = -1;
            b.tm_year = 127, b.tm_mon = 2, b.tm_mday = 1, b.tm_isdst = -1;
            const auto evs = ical::Parse(ics, mktime(&a), mktime(&b));
            int review = 0, holiday = 0, gym = 0, anniv = 0;
            for (const auto& e : evs) {
                if (e.title == L"Design review" && e.end - e.start == 3600) ++review;
                if (e.title == L"Isra Mi'raj" && e.allDay) ++holiday;
                if (e.title == L"Gym") ++gym;
                if (e.title == L"Anniversary") ++anniv;
            }
            bool panel = true;
            if (cal_) {
                const bool keep = cfg_.calHolidays;
                cfg_.calHolidays = true;
                calFeed_.SetForTest(TestEvents());
                SYSTEMTIME s;
                GetLocalTime(&s);
                cal_->SelectDayForTest(s.wYear, s.wMonth, s.wDay);
                panel = cal_->EventsShownForTest() == 4;
                calFeed_.SetForTest({});
                cfg_.calHolidays = keep;
            }
            // Gym: Mon 4, Wed 6 (skipped), Mon 11, Wed 13 = 3 shown of COUNT 4.
            t.Check(review == 1 && holiday == 1 && gym == 3 && anniv == 1 && panel,
                    L"Calendar links: iCal events read (time zones, all-day, repeats, skipped days) and the day's events listed");
        }

        // 39. Accent from the wallpaper: a sunset picture gives an orange accent, a gray one none,
        //     and the theme follows it.
        {
            std::vector<uint8_t> px(64 * 36 * 4);
            for (int y = 0; y < 36; ++y)
                for (int x = 0; x < 64; ++x) {
                    uint8_t* p = &px[(y * 64 + x) * 4];
                    const bool sun = y < 14;
                    p[0] = sun ? 40 : 90, p[1] = sun ? 120 : 92, p[2] = sun ? 240 : 95, p[3] = 255; // BGRA: orange sky, gray sea
                }
            const int rgb = wall::PickAccent(px.data(), 64, 36, 64 * 4);
            const int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
            const bool orange = rgb >= 0 && r > 180 && g > 70 && g < 170 && b < 80;
            for (size_t i = 0; i < px.size(); i += 4) px[i] = px[i + 1] = px[i + 2] = 128;
            const bool gray = wall::PickAccent(px.data(), 64, 36, 64 * 4) == -1;
            const int keepAccent = cfg_.accent;
            ui::SetWallpaperAccent(0x30C060);
            ui::SetAccent(8);
            const D2D1_COLOR_F a = ui::Th().accent;
            const bool follows = a.g > a.r && a.g > a.b;
            ui::SetAccent(keepAccent);
            t.Check(orange && gray && follows, L"Accent from the wallpaper: a sunset gives orange, gray gives none, and the theme follows it");
        }

        // 28. Window tiling: halves, quarters and fill leave an even margin; Center keeps the size;
        //     a window tiled and then sent back gets its own size again.
        {
            const RECT work = {0, 30, 1920, 1030};
            const RECT cur = {100, 100, 900, 700};
            const RECT l = tile::Target(tile::Where::Left, work, cur, 8), r = tile::Target(tile::Where::Right, work, cur, 8);
            const RECT f = tile::Target(tile::Where::Fill, work, cur, 8), c = tile::Target(tile::Where::Center, work, cur, 8);
            const RECT tl = tile::Target(tile::Where::TopLeft, work, cur, 8), br = tile::Target(tile::Where::BottomRight, work, cur, 8);
            const bool math = l.left == 8 && l.top == 38 && l.bottom == 1022 && r.right == 1912 && r.left - l.right == 8 &&
                              f.left == 8 && f.right == 1912 && f.top == 38 && f.bottom == 1022 && c.right - c.left == 800 &&
                              c.bottom - c.top == 600 && c.left == 560 && c.top == 230 && tl.bottom == br.top - 8 && br.right == 1912 &&
                              br.bottom == 1022;
            t.Check(math, L"Tiling: halves, quarters, fill and center land where they should, 8 px apart");
            HWND w = CreateWindowExW(0, L"STATIC", L"Tile test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 640, 420, nullptr, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
            RECT before = {}, tiled = {}, back = {};
            GetWindowRect(w, &before);
            // MacClone's own windows are never moved, so this one is borrowed for a moment.
            tile::AllowOwnForTest(true);
            const bool a = tile::Apply(w, tile::Where::Left);
            GetWindowRect(w, &tiled);
            const RECT area = tile::WorkArea(w);
            const bool b = tile::Apply(w, tile::Where::Restore);
            GetWindowRect(w, &back);
            tile::AllowOwnForTest(false);
            DestroyWindow(w);
            const bool moved = a && tiled.top <= area.top + 40 && tiled.left <= area.left + 40 &&
                               (tiled.right - tiled.left) < (area.right - area.left) * 0.6;
            const bool restored = b && EqualRect(&before, &back);
            t.Check(moved && restored, L"Tiling: a window moves to the left half and back to its own size");
        }
        // 27. Desktop widgets: the grid and the month pages are right, and all four show.
        {
            const auto g = widgets::Grid(4, 2, 10, 20, 100, 8);
            const bool grid = g.size() == 4 && g[1].left == 118 && g[2].top == 128 && g[3].right == 218;
            const auto dec = widgets::MonthCells(2026, 12, true);  // 1 Dec 2026 is a Tuesday
            const auto decSun = widgets::MonthCells(2026, 12, false);
            const auto feb = widgets::MonthCells(2026, 2, false);  // 1 Feb 2026 is a Sunday
            const auto leap = widgets::MonthCells(2028, 2, true);
            const bool month = dec.size() == 35 && dec[0] == 0 && dec[1] == 1 && dec[31] == 31 && decSun.size() == 35 && decSun[2] == 1 &&
                               feb.size() == 28 && feb[0] == 1 && leap.size() % 7 == 0 &&
                               std::count_if(leap.begin(), leap.end(), [](int d) { return d > 0; }) == 29;
            t.Check(grid && month, L"Widgets: two to a row, and each month starts on the right weekday");
            DesktopWidgets dw;
            bool shown = false;
            if (dw.Create()) {
                dw.Configure();
                shown = dw.ShownForTest() == (cfg_.widgetClock + cfg_.widgetCalendar + cfg_.widgetBatteries + cfg_.widgetMusic) &&
                        dw.Visible() == (dw.ShownForTest() > 0);
            }
            t.Check(shown, L"Widgets: the ones turned on show on the desktop");
        }
        // 26. Stage Manager: turning it on keeps the front app and sends the others to the strip;
        //     a click on a card swaps; another app coming to the front swaps; off brings all back.
        {
            std::vector<std::wstring> order = {L"a", L"b", L"c"};
            stage::Touch(order, L"c");
            stage::Touch(order, L"new");
            const bool touch = order == std::vector<std::wstring>{L"new", L"c", L"a", L"b"};
            std::vector<AppWindow> list;
            const wchar_t* keys[3] = {L"stage-a", L"stage-b", L"stage-c"};
            for (int i = 0; i < 3; ++i) {
                AppWindow w;
                w.hwnd = CreateWindowExW(0, L"STATIC", keys[i], WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200 + i * 60, 160 + i * 40, 520, 340, nullptr,
                                         nullptr, GetModuleHandleW(nullptr), nullptr);
                w.key = keys[i];
                list.push_back(w);
            }
            auto iconic = [&](int i) { return IsIconic(list[i].hwnd) != FALSE; };
            bool on = false, swap = false, follow = false, off = false;
            {
                StageManager sm;
                if (sm.Create()) {
                    sm.SetSourceForTest([&] { return list; });
                    // Nothing of ours is in front, so the first visible app stays.
                    SetForegroundWindow(hwnd_);
                    sm.SetOn(true);
                    on = sm.FrontForTest() == L"stage-a" && !iconic(0) && iconic(1) && iconic(2) && sm.CardsForTest() == 2 &&
                         sm.CardKeyForTest(0) == L"stage-b" && sm.CardKeyForTest(1) == L"stage-c";
                    sm.ClickForTest(0);
                    swap = sm.FrontForTest() == L"stage-b" && iconic(0) && !iconic(1) && iconic(2) && sm.CardKeyForTest(0) == L"stage-a";
                    ShowWindow(list[2].hwnd, SW_RESTORE);
                    sm.ForegroundChanged(list[2].hwnd);
                    follow = sm.FrontForTest() == L"stage-c" && iconic(1) && !iconic(2) && sm.CardKeyForTest(0) == L"stage-b" &&
                             sm.CardsForTest() == 2;
                    sm.SetOn(false);
                    off = !iconic(0) && !iconic(1) && !iconic(2) && !sm.Visible();
                }
            }
            for (auto& w : list) DestroyWindow(w.hwnd);
            t.Check(touch && on, L"Stage Manager: turning it on keeps the front app and puts the others in the strip");
            t.Check(swap && follow, L"Stage Manager: a click on the strip, or another app in front, swaps them");
            t.Check(off, L"Stage Manager: turning it off brings every window back");
        }
        // 25. Quick Look: Space only in Explorer's file list; pictures, text and folders read right.
        {
            using switcher::QlAction;
            bool held = false;
            std::vector<QlAction> got;
            got.push_back(switcher::QuickLookKey(held, false, VK_SPACE, true, false, false)); // Space elsewhere: not ours
            got.push_back(switcher::QuickLookKey(held, false, VK_SPACE, true, false, true));  // in Explorer: open
            got.push_back(switcher::QuickLookKey(held, true, VK_SPACE, true, false, false));  // held down: swallowed
            got.push_back(switcher::QuickLookKey(held, true, VK_SPACE, false, false, false)); // its key-up too
            got.push_back(switcher::QuickLookKey(held, true, VK_DOWN, true, false, false));   // arrows: Explorer moves, preview follows
            got.push_back(switcher::QuickLookKey(held, true, 'A', true, false, false));       // typing goes to Explorer
            got.push_back(switcher::QuickLookKey(held, true, VK_SPACE, true, true, false));   // Ctrl+Space: Explorer's own
            got.push_back(switcher::QuickLookKey(held, true, VK_ESCAPE, true, false, false)); // Esc: close
            const std::vector<QlAction> want = {QlAction::Pass, QlAction::Toggle, QlAction::Swallow, QlAction::Swallow,
                                                QlAction::Nav,  QlAction::Pass,   QlAction::Pass,    QlAction::Close};
            t.Check(got == want, L"Quick Look: Space opens and closes only in File Explorer, arrows follow, Esc closes");
            wchar_t tmp[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring dir = std::wstring(tmp) + L"MacCloneQuickLookTest";
            DeleteTree(dir);
            CreateDirectoryW(dir.c_str(), nullptr);
            const std::wstring bmp = dir + L"\\photo.bmp", txt = dir + L"\\notes.txt", bin = dir + L"\\data.bin";
            WriteTestBmp(bmp, 64, 40);
            WriteTestText(txt, "\xEF\xBB\xBFhello\r\nworld\tx\r\ncaf\xC3\xA9");
            WriteTestText(bin, std::string("MZ\0\0\x90\0binary", 12));
            ql::Preview a, b, c, d;
            const bool img = ql::Load(bmp, 1800, a) && a.kind == ql::Preview::Image && a.imgW == 64 && a.imgH == 40 && a.px.w == 64;
            const bool text = ql::Load(txt, 1800, b) && b.kind == ql::Preview::Text && b.lines.size() == 3 && b.lines[0] == L"hello" &&
                              b.lines[1] == L"world    x" && b.lines[2] == L"caf\u00e9";
            const bool notText = ql::Load(bin, 1800, c) && c.kind != ql::Preview::Text;
            const bool folder = ql::Load(dir, 1800, d) && d.kind == ql::Preview::Folder && d.info.rfind(L"3 ", 0) == 0;
            t.Check(img && text && notText && folder, L"Quick Look: reads pictures, text (UTF-8, tabs), other files and folders");
            QuickLook q;
            bool shown = false;
            if (q.Create()) {
                shown = q.OpenNowForTest(txt) && q.IsOpen() && q.KindForTest() == ql::Preview::Text;
                q.Close();
            }
            t.Check(shown, L"Quick Look: the window opens with the preview");
            DeleteTree(dir);
        }
        // 24. App switcher: the keys Alt+Tab sends, and where the choice lands.
        {
            using switcher::Action;
            bool on = false;
            std::vector<Action> got;
            const struct {
                DWORD vk;
                bool down, alt, shift;
            } keys[] = {{VK_TAB, true, false, false},  // Tab alone: not ours
                        {VK_TAB, true, true, false},   // Alt+Tab: starts, next
                        {VK_TAB, false, true, false},  // its key-up is swallowed
                        {VK_TAB, true, true, true},    // Shift+Tab: back
                        {VK_RIGHT, true, true, false}, // arrows move too
                        {'A', true, true, false},      // other keys pass
                        {VK_LMENU, false, false, false}, // Alt up: commit
                        {VK_LMENU, false, false, false}, // and then nothing
                        {VK_TAB, true, true, false}, {VK_ESCAPE, true, true, false}, {VK_ESCAPE, false, true, false}};
            for (const auto& k : keys) got.push_back(switcher::KeyAction(on, k.vk, k.down, k.alt, k.shift, false));
            const std::vector<Action> want = {Action::Pass, Action::Next, Action::Swallow, Action::Back, Action::Next, Action::Pass,
                                              Action::Commit, Action::Pass, Action::Next, Action::Cancel, Action::Pass};
            bool ctrlOn = false;
            const bool ctrl = switcher::KeyAction(ctrlOn, VK_TAB, true, true, false, true) == Action::Pass;
            t.Check(got == want && !on && ctrl, L"App switcher: Alt+Tab, Shift+Tab, arrows, Esc and letting go of Alt");
            AppSwitcher sw;
            if (sw.Create()) {
                HWND fake[3] = {reinterpret_cast<HWND>(0x10), reinterpret_cast<HWND>(0x20), reinterpret_cast<HWND>(0x30)};
                std::vector<AppSwitcher::Entry> es;
                for (int i = 0; i < 3; ++i) es.push_back(AppSwitcher::Entry{fake[i], L"", L"App " + std::to_wstring(i)});
                sw.StartForTest(es);
                const bool quick = sw.CommitForTest() == fake[1]; // a quick tap goes back to the last app
                sw.StartForTest(es);
                sw.StepForTest(false);
                const int afterNext = sw.SelectedForTest();
                sw.StepForTest(false);
                const int wrapped = sw.SelectedForTest();
                sw.StepForTest(true);
                const HWND chosen = sw.CommitForTest();
                sw.StartForTest(es, true);
                const int backStart = sw.SelectedForTest();
                sw.CommitForTest();
                t.Check(quick && afterNext == 2 && wrapped == 0 && chosen == fake[2] && backStart == 2,
                        L"App switcher: starts on the last app, wraps around, picks the right one");
            }
        }
        // 23. Mission Control: the grid fits every window without overlaps or stretching, and a
        //     click picks the window it was on.
        {
            const std::vector<D2D1_SIZE_F> sizes = {D2D1::SizeF(1200, 800), D2D1::SizeF(600, 900), D2D1::SizeF(300, 200),
                                                    D2D1::SizeF(1920, 1040), D2D1::SizeF(800, 600)};
            const D2D1_RECT_F area = D2D1::RectF(60, 70, 1860, 950);
            const auto g = MissionGrid(sizes, area, 34, 44);
            bool inside = g.size() == sizes.size(), apart = true, aspect = true, notBigger = true;
            for (size_t i = 0; i < g.size(); ++i) {
                const float w = g[i].right - g[i].left, h = g[i].bottom - g[i].top;
                if (g[i].left < area.left - 0.5f || g[i].right > area.right + 0.5f || g[i].top < area.top - 0.5f || g[i].bottom > area.bottom + 0.5f)
                    inside = false;
                if (std::fabs(w / h - sizes[i].width / sizes[i].height) > 0.01f) aspect = false;
                if (w > sizes[i].width + 0.5f) notBigger = false;
                for (size_t j = 0; j < i; ++j)
                    if (g[i].left < g[j].right && g[j].left < g[i].right && g[i].top < g[j].bottom && g[j].top < g[i].bottom) apart = false;
            }
            const auto one = MissionGrid({D2D1::SizeF(400, 300)}, area, 34, 44);
            const bool small = one.size() == 1 && std::fabs(one[0].right - one[0].left - 400) < 0.5f;
            t.Check(inside && apart && aspect && notBigger && small, L"Mission Control: windows fit side by side, never stretched or overlapping");
            MissionControl mc;
            if (mc.Create()) {
                std::vector<HWND> wins;
                const wchar_t* titles[3] = {L"Mission A", L"Mission B", L"Mission C"};
                for (int i = 0; i < 3; ++i)
                    wins.push_back(CreateWindowExW(0, L"STATIC", titles[i], WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100 + i * 120, 120 + i * 60,
                                                   500 + i * 80, 360, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
                mc.OpenForTest(wins);
                const int n = mc.CountForTest();
                mc.ClickForTest(1);
                const bool picked = mc.ChosenForTest() == wins[1] && !mc.IsOpen();
                mc.FinishForTest(); // the glide back, without waiting for its frames
                t.Check(n == 3 && picked && !mc.Visible() && GetForegroundWindow() == wins[1],
                        L"Mission Control: shows each window and a click brings that one to the front (" + std::to_wstring(n) + L")");
                for (HWND h : wins) DestroyWindow(h);
            } else {
                t.Check(false, L"Mission Control: window created");
            }
        }
        // 22. Spotlight: unit conversions, settings and commands, files in the user's folders.
        {
            std::wstring a, b, c, d, e;
            const bool conv = spot::Convert(L"10 km", a) && a == L"6.21 mi" && spot::Convert(L"5 kg to lb", b) && b == L"11.02 lb" &&
                              spot::Convert(L"30 c in f", c) && c == L"86°F" && spot::Convert(L"100 F", d) && d == L"37.78°C" &&
                              !spot::Convert(L"10 km to kg", e) && !spot::Convert(L"hello", e) && !spot::Convert(L"12", e);
            t.Check(conv, L"Spotlight: unit conversions (" + a + L", " + b + L", " + c + L", " + d + L")");
            auto firstPlace = [](const wchar_t* q) {
                const auto p = spot::Places(q, 2);
                return p.empty() ? std::wstring() : p[0].target;
            };
            t.Check(firstPlace(L"blue") == L"ms-settings:bluetooth" && firstPlace(L"wifi") == L"ms-settings:network-wifi" &&
                        firstPlace(L"lock") == L"cmd:lock" && firstPlace(L"restart") == L"cmd:restart" && firstPlace(L"x").empty(),
                    L"Spotlight: Windows settings pages and commands by name");
            wchar_t tmp[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring root = std::wstring(tmp) + L"MacCloneSpotTest";
            const std::wstring deep = root + L"\\Kerja\\2026";
            CreateDirectoryW(root.c_str(), nullptr);
            CreateDirectoryW((root + L"\\Kerja").c_str(), nullptr);
            CreateDirectoryW(deep.c_str(), nullptr);
            CreateDirectoryW((root + L"\\node_modules").c_str(), nullptr);
            for (const std::wstring& f : {deep + L"\\Laporan Keuangan.xlsx", root + L"\\laporan-lama.docx", root + L"\\foto liburan.jpg",
                                          root + L"\\node_modules\\laporan.js"}) {
                HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            }
            spot::FileSearch fs;
            const auto hits = fs.RunForTest({root}, L"laporan");
            bool sawXlsx = false, sawDocx = false, sawModules = false;
            for (const auto& h : hits) {
                if (h.name == L"Laporan Keuangan.xlsx") sawXlsx = true;
                if (h.name == L"laporan-lama.docx") sawDocx = true;
                if (h.path.find(L"node_modules") != std::wstring::npos) sawModules = true;
            }
            t.Check(sawXlsx && sawDocx && !sawModules && fs.RunForTest({root}, L"zzzz").empty(),
                    L"Spotlight: finds files by name in folders, skips node_modules (" + std::to_wstring(hits.size()) + L" found)");
            DeleteTree(root);
            if (launcher_) {
                const auto rows = launcher_->RowsForTest(L"10 km");
                const auto rows2 = launcher_->RowsForTest(L"bluetooth");
                const bool ok = !rows.empty() && rows[0] == L"convert:= 6.21 mi" &&
                                std::find(rows2.begin(), rows2.end(), mc::T(L"place:Bluetooth & perangkat", L"place:Bluetooth & devices")) != rows2.end() &&
                                rows2.back().rfind(L"web:", 0) == 0;
                t.Check(ok, L"Spotlight: the search lists conversions and settings with the apps");
                launcher_->RowsForTest(L"");
            }
        }
        // 21. Memory: a closed panel gives its buffers back and gets them again when it opens;
        //     the trim runs and never grows the working set.
        if (cc_) {
            ToggleControlCenter();
            cc_->Render(mc::Now(), 1.0f / 60);
            const bool had = cc_->HoldsGraphics();
            cc_->Show(false);
            cc_->ReleaseWhileHidden();
            const bool freed = !cc_->HoldsGraphics();
            ToggleControlCenter();
            cc_->Render(mc::Now(), 1.0f / 60);
            const bool back = cc_->HoldsGraphics() && cc_->Visible();
            cc_->Show(false);
            const auto mem = TrimMemory(L"self-test", true);
            t.Check(had && freed && back, L"memory: a closed panel lets go of its buffers and opens again normally");
            t.Check(mem.second <= mem.first + 1.0, L"memory: idle trim (" + std::to_wstring(static_cast<int>(mem.first)) + L" MB -> " +
                                                     std::to_wstring(static_cast<int>(mem.second)) + L" MB)");
        }
        // 20. Dock badges: notices count on the right app's icon and clear when it comes to the
        //     front; an app opened outside the dock hops once as it arrives.
        {
            Notice d;
            d.app = L"Discord";
            d.aumid = L"com.squirrel.Discord.Discord";
            Notice calc;
            calc.app = L"Calculator";
            calc.aumid = L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
            const std::wstring dkey = L"c:\\users\\ham\\appdata\\local\\discord\\app-1.0.9\\discord.exe";
            t.Check(NoticeIsFor(d, dkey, L"") && NoticeIsFor(d, L"c:\\x\\update.exe", L"Discord") &&
                        NoticeIsFor(calc, L"aumid:microsoft.windowscalculator_8wekyb3d8bbwe!app", L"") &&
                        !NoticeIsFor(calc, dkey, L"Discord") && !NoticeIsFor(d, L"c:\\x\\chrome.exe", L"Google Chrome") &&
                        !NoticeIsFor(d, L"", L""),
                    L"dock badges: a notice finds its app by id, name or exe");
            if (dock_) {
                const auto keep = notices_;
                notices_.clear();
                AddTestNotice(L"Discord", L"com.squirrel.Discord.Discord", L"Rina", L"one", 0x5865F2);
                AddTestNotice(L"Discord", L"com.squirrel.Discord.Discord", L"Dimas", L"two", 0x5865F2);
                AddTestNotice(L"Mail", L"mail", L"Bank", L"three", 0x1E88E5);
                const std::wstring exe = L"C:\\MacCloneTest\\Discord.exe";
                bool hopped = false;
                const bool added = dock_->AddRunningForTest(exe, &hopped);
                const int before = dock_->BadgeForTest(L"Discord");
                const int read = MarkRead(apps::KeyForEntry(exe), L"Discord");
                const int after = dock_->BadgeForTest(L"Discord");
                const bool hopOk = hopped || !cfg_.bounce || cfg_.reduceMotion;
                t.Check(added && before == 2 && read == 2 && after == 0 && UnreadFor(L"aumid:mail", L"Mail") == 1 && hopOk,
                        L"dock badges: 2 on Discord, gone once it is in front; a new app hops once" +
                            (added && before == 2 && read == 2 && after == 0 && hopOk
                                 ? std::wstring()
                                 : L" (" + std::to_wstring(added) + L" " + std::to_wstring(before) + L" " + std::to_wstring(read) + L" " +
                                       std::to_wstring(after) + L" " + std::to_wstring(hopOk) + L" " +
                                       std::to_wstring(UnreadFor(L"aumid:mail", L"Mail")) + L")"));
                notices_ = keep;
                dock_->UpdateBadges();
            }
        }
        // 19. Notifications: grouped by app, newest app first; a stack opens and one app clears alone.
        {
            const auto keep = notices_;
            notices_.clear();
            AddTestNotice(L"Discord", L"discord", L"Rina", L"one", 0x5865F2);
            Notify(L"MacClone", L"own notice");
            AddTestNotice(L"Discord", L"discord", L"Dimas", L"two", 0x5865F2);
            AddTestNotice(L"Mail", L"mail", L"Bank", L"three", 0x1E88E5);
            const auto g = GroupNotices(notices_);
            const bool grouped = g.size() == 3 && g[0].key == L"mail" && g[1].key == L"discord" && g[1].items.size() == 2 &&
                                 g[1].items[0]->title == L"Dimas" && g[2].app == L"MacClone";
            ToggleCalendar();
            bool opened = false;
            if (cal_) {
                cal_->ClickGroupForTest(1);
                opened = cal_->ExpandedForTest() == L"discord";
            }
            ClearNotices(L"discord");
            const auto after = GroupNotices(notices_);
            t.Check(grouped && opened && after.size() == 2 && notices_.size() == 2 && (!cal_ || cal_->ExpandedForTest().empty() ||
                                                                                       cal_->GroupsShownForTest() == 2),
                    L"notifications: grouped per app, a stack opens, one app clears alone");
            if (cal_) cal_->Close();
            notices_ = keep;
        }
        // 18. Control Center: sound output picker and the Night Light switch.
        {
            const std::vector<sys::AudioOut> outs = {{L"a", L"Speakers", true}, {L"b", L"Headphones (AirPods Pro)", false},
                                                     {L"c", L"Monitor", false}};
            sys::SetTestAudioOutputs(&outs);
            ToggleControlCenter();
            if (cc_) {
                cc_->OpenPageForTest(3);
                const size_t rows = cc_->OutRowsForTest();
                cc_->ClickForTest(300 + 1); // the second output's row
                const auto now = sys::AudioOutputs();
                t.Check(rows == 3 && now.size() == 3 && now[1].isDefault && !now[0].isDefault,
                        L"Control Center: picking a sound output makes it the one Windows plays to");
                cc_->Close();
            }
            sys::SetTestAudioOutputs(nullptr);
            // A Night Light setting as Windows writes it (off), flipped on and back off.
            std::vector<unsigned char> d(41, 0x00);
            const unsigned char head[] = {0x43, 0x42, 0x01, 0x00, 0x0a, 0x02, 0x01, 0x00, 0x2a, 0x06,
                                          0xc0, 0x8a, 0x91, 0xb4, 0x06, 0x2a, 0x2b, 0x0e, 0x13, 0x43, 0x42, 0x01, 0x00};
            std::copy(std::begin(head), std::end(head), d.begin());
            std::vector<unsigned char> on = d;
            const bool flippedOn = sys::FlipNightLightData(on, true);
            std::vector<unsigned char> off = on;
            const bool flippedOff = sys::FlipNightLightData(off, false);
            std::vector<unsigned char> odd = d;
            odd[18] = 0x99;
            t.Check(flippedOn && on.size() == 43 && on[18] == 0x15 && on[23] == 0x10 && on[24] == 0x00 && on[10] == 0xc1 &&
                        flippedOff && off.size() == 41 && off[18] == 0x13 && off[10] == 0xc2 &&
                        std::equal(off.begin() + 19, off.end(), d.begin() + 19) && !sys::FlipNightLightData(odd, true),
                    L"Night Light: the setting flips on and off, and an unknown layout is left alone");
        }
        // 17. Lock screen: menus close and animations pause while locked; unlocking refreshes once.
        {
            ToggleControlCenter();
            const bool openBefore = cc_ && cc_->IsOpen();
            SendMessageW(hwnd_, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
            const bool paused = Locked() && !(cc_ && cc_->IsOpen());
            lastWoke_ = 0;
            const int before = wokeCount_;
            SendMessageW(hwnd_, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, 0);
            SendMessageW(hwnd_, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0); // right after: no second refresh
            t.Check(openBefore && paused && !Locked() && wokeCount_ == before + 1,
                    L"lock screen: menus close while locked, one refresh after");
        }
        // 16. Settings file: saved whole, a damaged file comes back from the backup, line breaks can't
        // split a value.
        {
            const std::wstring dir = mc::DataDir() + L"\\selftest-ini";
            CreateDirectoryW(dir.c_str(), nullptr);
            Config c = cfg_;
            c.path = dir + L"\\macclone.ini";
            DeleteFileW(c.path.c_str());
            DeleteFileW((c.path + L".bak").c_str());
            c.uiFont = L"Inter";
            const bool first = c.Save();
            c.uiFont = L"Bad\r\nName=1";
            c.pinned = {L"C:\\one.exe", L"C:\\two.exe"};
            const bool second = c.Save();
            wchar_t font[64] = {};
            GetPrivateProfileStringW(L"Look", L"Font", L"", font, 64, c.path.c_str());
            const int count = static_cast<int>(GetPrivateProfileIntW(L"Pinned", L"Count", 0, c.path.c_str()));
            const bool bak = GetFileAttributesW((c.path + L".bak").c_str()) != INVALID_FILE_ATTRIBUTES;
            const bool noTmp = GetFileAttributesW((c.path + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES;
            t.Check(first && second && wcscmp(font, L"Bad  Name=1") == 0 && count == 2 && bak && noTmp,
                    L"settings: saved in one piece with a backup");
            // Cut the file short, as a power cut mid-write would.
            HANDLE f = CreateFileW(c.path.c_str(), GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            const bool restored = Config::Recover(c.path);
            wchar_t fontAfter[64] = {};
            GetPrivateProfileStringW(L"Look", L"Font", L"", fontAfter, 64, c.path.c_str());
            t.Check(restored && wcscmp(fontAfter, L"Inter") == 0 && !Config::Recover(c.path),
                    L"settings: a damaged file comes back from the backup");
            DeleteFileW(c.path.c_str());
            DeleteFileW((c.path + L".bak").c_str());
            RemoveDirectoryW(dir.c_str());
        }
        // 15. Screens: a screen picked in Settings that is not plugged in leaves MacClone on the main one.
        {
            const std::wstring keep = cfg_.display;
            cfg_.display = L"\\\\.\\DISPLAY9";
            ScreenChanged();
            MONITORINFO mi = {sizeof(mi)};
            GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
            t.Check(EqualRect(&monRect_, &mi.rcMonitor) && mc::HomeMonitor() == monitor_ && !mc::Screens().empty(),
                    L"screens: a missing screen falls back to the main one");
            cfg_.display = keep;
            ScreenChanged();
        }
        // 13. Bluetooth: device kinds from their class numbers, the Control Center list, and a
        // connect that shows the device card.
        {
            using bt::Kind;
            t.Check(bt::KindFromClass(0x240404) == Kind::Headphones && bt::KindFromClass(0x240414) == Kind::Speaker &&
                        bt::KindFromClass(0x002580) == Kind::Mouse && bt::KindFromClass(0x002540) == Kind::Keyboard &&
                        bt::KindFromClass(0x002508) == Kind::Gamepad && bt::KindFromClass(0x5a020c) == Kind::Phone &&
                        bt::KindFromClass(0x10010c) == Kind::Computer,
                    L"Bluetooth: headphones, speakers, mice, keyboards, controllers, phones and PCs are told apart");
            bt::SetTestDevices(TestDevices());
            ToggleControlCenter();
            if (cc_) {
                cc_->OpenPageForTest(2);
                t.Check(cc_->PageForTest() == 2 && cc_->BtRowsForTest() == 4, L"Bluetooth: Control Center lists the paired devices");
                cc_->Close();
            }
            bt::Device jbl = TestDevices()[2];
            t.Check(bt::Toggle(jbl), L"Bluetooth: a speaker can be connected from the list");
        }
        // 12. Music: the menu bar's music popup opens with the song, and play/pause flips at once.
        t.lines.push_back(std::wstring(L"INFO  media sessions: ") +
                          (media::Available() ? L"Windows reports what is playing" : L"not available on this PC (Wine or old Windows)"));
        media::SetTestSong(true);
        if (bar_) bar_->OnMedia();
        if (!MusicOpen()) ToggleMusic(false);
        t.Check(MusicOpen(), L"music popup opens under the menu bar");
        t.Check(mediaui::FriendlyApp(L"Spotify.exe") == L"Spotify" &&
                    mediaui::FriendlyApp(L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic") == L"Media Player" &&
                    mediaui::FriendlyApp(L"Acme.CoolTunes_1abc!App") == L"CoolTunes",
                L"music: the app's name reads like people know it");
        const bool was = media::Current().playing;
        media::Send(media::Command::PlayPause);
        const bool flipped = media::Current().playing != was;
        media::Send(media::Command::PlayPause);
        t.Check(flipped && media::Current().playing == was, L"music: play/pause shows the new state at once");

        // 40. Music control: the playing app wins over a paused one, a picked app wins over both,
        //     the popup's chips pick and unpick it, and the shortcut reaches the player.
        {
            using S = media::Source;
            const std::vector<S> two = {{L"chrome", false}, {L"Spotify.exe", true}};
            const std::vector<S> tabs = {{L"chrome", false}, {L"Spotify.exe", false}, {L"chrome", true}};
            const bool logic = media::PickSession(two, 0, L"") == 1 && media::PickSession(two, 0, L"chrome") == 0 &&
                               media::PickSession(two, 0, L"gone.exe") == 1 &&
                               media::PickSession({{L"a", false}, {L"b", false}}, 1, L"") == 1 &&
                               media::PickSession(tabs, 1, L"chrome") == 2 && media::PickSession({}, -1, L"") == -1;
            media::SetTestSources({{L"Spotify.exe", true}, {L"chrome", false}});
            bool chips = false;
            if (music_) {
                music_->OnMedia();
                music_->ClickForTest(MusicPanel::kSourceChip0 + 2);
                const bool picked = media::Chosen() == L"chrome" && media::Current().app == L"chrome";
                music_->ClickForTest(MusicPanel::kSourceChip0 + 2); // the same chip again: back to automatic
                const bool unpicked = media::Chosen().empty();
                music_->ClickForTest(MusicPanel::kSourceChip0 + 1);
                music_->ClickForTest(MusicPanel::kSourceChip0); // Auto
                chips = picked && unpicked && media::Chosen().empty();
            }
            const bool before = media::Current().playing;
            MusicKey(0);
            const bool keyFlips = media::Current().playing != before;
            MusicKey(0);
            media::SetTestSources({});
            if (music_) music_->OnMedia();
            t.Check(logic && chips && keyFlips && media::Current().playing == before,
                    L"Music control: follows the app that plays, a picked app wins, chips pick it, the shortcut plays and pauses");
        }

        // 41. Scrolling screenshot: frames of a page scrolled in steps join into the whole page, a
        //     bar that stays at the bottom is kept once, plain areas and the moving scroll bar don't
        //     confuse it, and the end of the page stops it.
        {
            const int W = 200, PH = 1200, VH = 300, FH = 20;
            auto page = [&](int x, int y, uint8_t* p) {
                if (y >= 400 && y < 470) { p[0] = p[1] = p[2] = 250; return; } // a plain gap
                const uint32_t v = static_cast<uint32_t>(y * 2654435761u) ^ static_cast<uint32_t>((x / 7) * 40503u);
                p[0] = static_cast<uint8_t>(v), p[1] = static_cast<uint8_t>(v >> 8), p[2] = static_cast<uint8_t>(v >> 16);
            };
            auto frame = [&](int o) {
                IconPixels f;
                f.w = W;
                f.h = VH;
                f.px.assign(static_cast<size_t>(W) * VH * 4, 255);
                for (int y = 0; y < VH; ++y)
                    for (int x = 0; x < W; ++x) {
                        uint8_t* p = &f.px[(static_cast<size_t>(y) * W + x) * 4];
                        if (x >= W - 12) { p[0] = p[1] = p[2] = (y >= o / 5 && y < o / 5 + 40) ? 90 : 200; continue; } // scroll bar
                        if (y >= VH - FH) { p[0] = 30, p[1] = 120, p[2] = 200; continue; } // a bar that stays put
                        page(x, o + y, p);
                    }
                return f;
            };
            scrollshot::Stitcher s;
            int same = 0, lost = 0;
            const int maxO = PH - (VH - FH);
            for (int o = 0;; o = std::min(o + 95, maxO)) {
                const auto st = s.Add(frame(o));
                if (st == scrollshot::Stitcher::kLost) ++lost;
                if (st == scrollshot::Stitcher::kSame && ++same >= 2) break;
                if (lost > 0 || s.Frames() > 40) break;
            }
            const IconPixels all = s.Result();
            bool body = all.w == W && all.h == PH + FH;
            for (int y = 0; body && y < PH; ++y)
                for (int x = 0; body && x < W - 12; ++x) {
                    uint8_t want[4];
                    page(x, y, want);
                    const uint8_t* got = &all.px[(static_cast<size_t>(y) * W + x) * 4];
                    if (got[0] != want[0] || got[1] != want[1] || got[2] != want[2]) body = false;
                }
            const bool footerOnce = body && all.px[(static_cast<size_t>(PH + 5) * W + 10) * 4 + 2] == 200 &&
                                    all.px[(static_cast<size_t>(PH - 5) * W + 10) * 4 + 2] != 200;
            const bool unrelated = scrollshot::Offset(frame(0), frame(200), 0) == 200 && scrollshot::Offset(frame(0), frame(0), 0) == 0;
            t.lines.push_back(L"INFO  scroll stitch: lost " + std::to_wstring(lost) + L", frames " + std::to_wstring(s.Frames()) + L", " +
                              std::to_wstring(all.w) + L"x" + std::to_wstring(all.h) + L", body " + std::to_wstring(body) + L", footer " +
                              std::to_wstring(footerOnce) + L", offsets " + std::to_wstring(scrollshot::Offset(frame(0), frame(200), 0)) + L"/" +
                              std::to_wstring(scrollshot::Offset(frame(0), frame(0), 0)));
            t.Check(lost == 0 && body && footerOnce && unrelated,
                    L"Scrolling screenshot: scrolled frames join into the whole page, a bar that stays put is kept once, the end stops it");
        }

        // 42. Screenshot markup: a blurred part can't be read and the rest is untouched; Undo brings it
        //     back; Done saves; the thumbnail's pencil opens it; and the colour picker copies HEX.
        {
            IconPixels img;
            img.w = 240;
            img.h = 120;
            img.px.resize(static_cast<size_t>(img.w) * img.h * 4);
            for (int y = 0; y < img.h; ++y)
                for (int x = 0; x < img.w; ++x) {
                    uint8_t* p = &img.px[(static_cast<size_t>(y) * img.w + x) * 4];
                    const uint8_t v = ((x / 2 + y / 2) & 1) ? 20 : 235; // fine black-and-white detail, like small text
                    p[0] = p[1] = p[2] = v, p[3] = 255;
                }
            const IconPixels orig = img;
            const RECT area = {60, 30, 180, 90};
            markup::Blur(img, area);
            auto spread = [](const IconPixels& im, RECT r) {
                int lo = 255, hi = 0;
                for (int y = r.top; y < r.bottom; ++y)
                    for (int x = r.left; x < r.right; ++x) {
                        const int v = im.px[(static_cast<size_t>(y) * im.w + x) * 4];
                        lo = std::min(lo, v), hi = std::max(hi, v);
                    }
                return hi - lo;
            };
            bool outside = true;
            for (int y = 0; y < img.h && outside; ++y)
                for (int x = 0; x < img.w && outside; ++x)
                    if ((x < area.left || x >= area.right || y < area.top || y >= area.bottom) &&
                        memcmp(&img.px[(static_cast<size_t>(y) * img.w + x) * 4], &orig.px[(static_cast<size_t>(y) * img.w + x) * 4], 4) != 0)
                        outside = false;
            const bool hidden = spread(img, RECT{70, 40, 170, 80}) < 40 && spread(orig, RECT{70, 40, 170, 80}) > 200;
            const bool names = markup::SavePath(L"C:\\a\\Shot.PNG") == L"C:\\a\\Shot.PNG" &&
                               markup::SavePath(L"C:\\a\\photo.jpg") == L"C:\\a\\photo.png";

            wchar_t tmp[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tmp);
            const std::wstring file = std::wstring(tmp) + L"MacClone markup test.png";
            shot::MarkOwn(file);
            bool flow = false, pencil = false;
            if (shot::SavePng(orig, file)) {
                if (!markup_) {
                    markup_ = std::make_unique<Markup>();
                    if (!markup_->Create()) markup_.reset();
                }
                if (markup_ && markup_->OpenForTest(file, orig)) {
                    markup_->BlurForTest(area);
                    const bool one = markup_->UndoCountForTest() == 1 && markup_->PictureForTest().px != orig.px;
                    markup_->ClickForTest(Markup::kIdUndo);
                    const bool back = markup_->UndoCountForTest() == 0 && markup_->PictureForTest().px == orig.px;
                    markup_->BlurForTest(area);
                    markup_->ClickForTest(Markup::kIdDone);
                    ql::Preview saved;
                    const bool wrote = ql::Load(file, 4096, saved) && saved.px.w == orig.w && saved.px.h == orig.h &&
                                       spread(saved.px, RECT{70, 40, 170, 80}) < 40;
                    flow = one && back && wrote;
                }
                if (thumb_ && markup_) {
                    thumb_->Present(file, orig);
                    thumb_->ClickForTest(ShotThumb::kIdEdit);
                    pencil = markup_->IsOpen() && !thumb_->IsOpen();
                    markup_->Close();
                }
                DeleteFileW(file.c_str());
            }
            bool color = OnColorPicked(RGB(26, 43, 60));
            std::wstring copied;
            if (color && OpenClipboard(hwnd_)) {
                if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                    if (const wchar_t* s = static_cast<const wchar_t*>(GlobalLock(h))) copied = s;
                    GlobalUnlock(h);
                }
                CloseClipboard();
            }
            color = copied == L"#1A2B3C" && RgbColor(RGB(26, 43, 60)) == L"rgb(26, 43, 60)";
            t.Check(hidden && outside && names && flow && pencil && color,
                    L"Screenshot markup and colour picker: blurred parts can't be read, Undo, Done saves, the pencil opens it, HEX is copied");
        }
        SetTimer(hwnd_, kTimerSelfTest, 6500, nullptr);
        break;
    }
    default: {
        if (MusicOpen()) {
            ToggleMusic(false);
            t.Check(!MusicOpen(), L"music popup closes from the menu bar icon");
        }
        media::SetTestSong(false);
        if (chat_) {
            const auto st = chat_->LastReplyStats();
            // With a real API on a PC without it (like this test machine), the reply ends with an
            // error card instead of text; either way it must finish and not hang.
            t.Check(!st.streaming && ((st.done && st.textChars > 0) || st.errors > 0),
                    L"MacChat: the reply arrives from the worker thread and finishes (" +
                        std::to_wstring(st.textChars) + L" characters, " + std::to_wstring(st.errors) + L" error)");
            chat_->Close();
        }
        KillTimer(hwnd_, kTimerSelfTest);
        t.Check(banner_ && !banner_->Visible(), L"banners leave by themselves after 5 seconds");
        {
            const auto devs = bt::Devices();
            t.Check(devs.size() == 4 && devs[2].connected, L"Bluetooth: the speaker shows as connected after the connect");
            t.Check(island_ ? island_->DeviceNewsForTest() == 1 && island_->StateForTest() != Island::kNews
                            : deviceHud_ && deviceHud_->ShownCount() == 1 && !deviceHud_->Visible(),
                    L"Bluetooth: connecting shows the device card (or the island), and it leaves by itself");
        }
        if (!t.reportPath.empty()) {
            FILE* f = _wfopen(t.reportPath.c_str(), L"w, ccs=UTF-8");
            if (f) {
                fwprintf(f, L"MacClone self-test: %d failed\n", t.failed);
                for (const auto& l : t.lines) fwprintf(f, L"%ls\n", l.c_str());
                fclose(f);
            }
        }
        Quit(t.failed ? 1 : 0);
        break;
    }
    }
}

// ---- software update --------------------------------------------------------------------------------

void App::ShowUpdateCard() {
    if (!updateCard_) {
        updateCard_ = std::make_unique<UpdateCard>();
        if (!updateCard_->Create()) {
            mc::Log(L"Update card: window could not be made");
            updateCard_.reset();
            return;
        }
    }
    updateCard_->OnUpdater(update::Updater::Get().State());
    updateCard_->Present();
}

void App::CheckForUpdates() {
    update::Updater::Get().Check(true);
    ShowUpdateCard();
}

void App::OnUpdate() {
    auto& u = update::Updater::Get();
    const update::Status s = u.State();
    const bool open = updateCard_ && updateCard_->IsOpen();
    if (updateCard_) updateCard_->OnUpdater(s);
    if (open || s.phase == update::Phase::Idle) return;
    if (s.manual) {
        ShowUpdateCard();
        return;
    }
    if (s.phase == update::Phase::Available) {
        // Found by the regular check: say so, unless the user skipped this version or is playing.
        if (!cfg_.updateSkip.empty() && update::Compare(s.rel.version, cfg_.updateSkip) == 0) {
            u.Dismiss();
            return;
        }
        if (fullscreen_ || game_) {
            if (!updateWaiting_) mc::Log(L"Update %ls waits until the full-screen app closes", s.rel.version.c_str());
            updateWaiting_ = true;
            SetTimer(hwnd_, kTimerUpdateShow, 60000, nullptr);
            return;
        }
        ShowUpdateCard();
        return;
    }
    // A regular check that found nothing new, or couldn't reach GitHub, stays quiet.
    if (s.phase == update::Phase::UpToDate || s.phase == update::Phase::Failed) u.Dismiss();
}

// A day of made-up events around today, for the self-test and the snapshots.
std::vector<ical::Event> App::TestEvents() {
    SYSTEMTIME s;
    GetLocalTime(&s);
    tm d = {};
    d.tm_year = s.wYear - 1900, d.tm_mon = s.wMonth - 1, d.tm_mday = s.wDay, d.tm_isdst = -1;
    const time_t midnight = mktime(&d);
    auto ev = [&](int dayOffset, int hour, int minutes, int length, const wchar_t* title, bool allDay = false, bool holiday = false) {
        ical::Event e;
        e.start = midnight + dayOffset * 86400 + (hour * 60 + minutes) * 60;
        e.end = allDay ? e.start + 86400 : e.start + length * 60;
        e.allDay = allDay;
        e.holiday = holiday;
        e.title = title;
        return e;
    };
    return {ev(0, 9, 30, 30, L"Stand-up"), ev(0, 13, 0, 60, L"Lunch with Rina"), ev(0, 16, 0, 45, L"Review MacClone build"),
            ev(0, 0, 0, 0, L"Mom's birthday", true), ev(3, 0, 0, 0, L"Public holiday", true, true), ev(5, 19, 0, 120, L"Futsal")};
}

void App::UpdateWallpaperAccent() {
    if (cfg_.accent != 8 || wallAccentBusy_) return;
    wallAccentBusy_ = true;
    HWND h = hwnd_;
    std::thread([h] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const int rgb = wall::WallpaperAccent();
        CoUninitialize();
        PostMessageW(h, WM_MC_ACCENT, static_cast<WPARAM>(rgb), 0);
    }).detach();
}

void App::OnPrivacy() {
    const std::vector<privacy::User> now = privacy::Users();
    if (bar_) bar_->Invalidate();
    // The island says so when an app starts using the camera or the microphone.
    if (island_ && !game_) {
        for (const privacy::User& u : now) {
            auto was = std::find_if(privacyWas_.begin(), privacyWas_.end(), [&](const privacy::User& p) { return p.app == u.app; });
            const bool camNew = u.camera && (was == privacyWas_.end() || !was->camera);
            const bool micNew = u.mic && (was == privacyWas_.end() || !was->mic);
            if (!camNew && !micNew) continue;
            Island::Activity a;
            a.kind = Island::kPrivacy;
            a.on = camNew;
            a.title = camNew ? (u.mic ? mc::T(L"Kamera dan mikrofon dipakai", L"Camera and microphone in use") : mc::T(L"Kamera dipakai", L"Camera in use"))
                             : mc::T(L"Mikrofon dipakai", L"Microphone in use");
            a.sub = u.app;
            island_->News(a);
            break;
        }
    }
    privacyWas_ = now;
}

void App::OnBluetooth() {
    if (cc_) cc_->OnBluetooth();
    if (bar_) bar_->OnStatus(); // headphones in place of the speaker
    if (widgets_) widgets_->OnBluetooth();
    for (const bt::Change& c : bt::TakeChanges()) {
        mc::Log(L"Bluetooth: %ls %ls", c.dev.name.c_str(), c.connected ? L"connected" : L"disconnected");
        if (game_ || (fullscreen_ && !g_test.on && !g_snap.on)) continue;
        if (island_) {
            // The island tells it in place of the card.
            Island::Activity a;
            a.kind = Island::kDevice;
            a.title = c.dev.name;
            a.sub = c.connected ? mc::T(L"Tersambung", L"Connected") : mc::T(L"Terputus", L"Disconnected");
            a.device = static_cast<int>(c.dev.kind);
            a.on = c.connected;
            a.level = c.connected && c.dev.battery >= 0 ? c.dev.battery / 100.0f : -1;
            island_->News(a);
            continue;
        }
        if (!cfg_.deviceHud) continue;
        if (!deviceHud_) {
            deviceHud_ = std::make_unique<DeviceHud>();
            if (!deviceHud_->Create()) {
                deviceHud_.reset();
                continue;
            }
        }
        deviceHud_->Present(c);
    }
}

void App::AddTestNotice(const std::wstring& app, const std::wstring& aumid, const std::wstring& title,
                        const std::wstring& body, unsigned rgb) {
    Notice n;
    n.app = app;
    n.aumid = aumid;
    n.title = title;
    n.body = body;
    GetLocalTime(&n.when);
    // A plain rounded square in the app's colour stands in for its icon.
    n.icon.w = n.icon.h = 32;
    n.icon.px.assign(32 * 32 * 4, 0);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const int dx = std::max(0, std::max(7 - x, x - 24)), dy = std::max(0, std::max(7 - y, y - 24));
            if (dx * dx + dy * dy > 49) continue;
            uint8_t* p = &n.icon.px[(y * 32 + x) * 4];
            p[0] = rgb & 0xff;
            p[1] = (rgb >> 8) & 0xff;
            p[2] = (rgb >> 16) & 0xff;
            p[3] = 255;
        }
    notices_.push_back(std::move(n));
    if (cal_) cal_->Refresh();
    if (dock_) dock_->UpdateBadges();
}

std::vector<NoticeGroup> GroupNotices(const std::vector<Notice>& notes) {
    std::vector<NoticeGroup> out;
    for (auto it = notes.rbegin(); it != notes.rend(); ++it) {
        const std::wstring key = !it->aumid.empty() ? it->aumid : !it->app.empty() ? it->app : L"MacClone";
        auto g = std::find_if(out.begin(), out.end(), [&](const NoticeGroup& x) { return x.key == key; });
        if (g == out.end()) {
            out.push_back({key, it->app.empty() ? L"MacClone" : it->app, {}});
            g = out.end() - 1;
        }
        g->items.push_back(&*it);
    }
    return out;
}

void App::ClearNotices() {
    notices_.clear();
    if (dock_) dock_->UpdateBadges();
}

namespace {
std::wstring LowerW(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return s;
}
} // namespace

bool NoticeIsFor(const Notice& n, const std::wstring& key, const std::wstring& name) {
    if (key.empty() && name.empty()) return false;
    const std::wstring aumid = LowerW(n.aumid), app = LowerW(n.app);
    if (!aumid.empty() && LowerW(key) == L"aumid:" + aumid) return true;
    if (!app.empty() && !name.empty() && app == LowerW(name)) return true;
    // A desktop app: its exe's name ("discord") against the notice's app name or the last part of
    // its id ("com.squirrel.Discord.Discord").
    if (key.rfind(L"aumid:", 0) == 0) return false;
    std::wstring stem = LowerW(key.substr(key.find_last_of(L"\\/") + 1));
    if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, L".exe") == 0) stem.resize(stem.size() - 4);
    if (stem.size() < 3) return false;
    if (stem == app) return true;
    const size_t dot = aumid.find_last_of(L'.');
    return dot != std::wstring::npos && aumid.substr(dot + 1) == stem;
}

int App::UnreadFor(const std::wstring& key, const std::wstring& name) const {
    int n = 0;
    for (const Notice& x : notices_)
        if (x.unread && NoticeIsFor(x, key, name)) ++n;
    return n;
}

int App::MarkRead(const std::wstring& key, const std::wstring& name) {
    int changed = 0;
    for (Notice& x : notices_)
        if (x.unread && NoticeIsFor(x, key, name)) x.unread = false, ++changed;
    if (changed && dock_) dock_->UpdateBadges();
    return changed;
}

void App::ClearNotices(const std::wstring& groupKey) {
    notices_.erase(std::remove_if(notices_.begin(), notices_.end(),
                                  [&](const Notice& n) {
                                      const std::wstring key = !n.aumid.empty() ? n.aumid : !n.app.empty() ? n.app : L"MacClone";
                                      return key == groupKey;
                                  }),
                   notices_.end());
    if (cal_) cal_->Refresh();
    if (dock_) dock_->UpdateBadges();
}

void App::Notify(const std::wstring& title, const std::wstring& body) {
    Notice n;
    n.title = title;
    n.body = body;
    GetLocalTime(&n.when);
    notices_.push_back(n);
    if (notices_.size() > 50) notices_.erase(notices_.begin());
    if (cal_) cal_->Refresh();
    // Do Not Disturb and Focus keep the list but show no banner.
    if (Quiet()) {
        if (cfg_.focusMode) ++heldNotices_;
    } else if (banner_ && !game_) {
        banner_->Push(title, body);
    }
}

bool App::Quiet() const { return cfg_.focusMode != focus::kOff || (!(g_test.on || g_snap.on) && sys::DoNotDisturb()); }

void App::SetFocusMode(int mode, int span, bool automatic) {
    const int prev = cfg_.focusMode;
    const time_t now = time(nullptr);
    if (mode != focus::kOff) {
        if (prev == focus::kOff) {
            // Pause Windows' own banners too, and remember how Do Not Disturb was before.
            cfg_.focusPrevDnd = !(g_test.on || g_snap.on) && sys::DoNotDisturb();
            if (!(g_test.on || g_snap.on)) sys::SetDoNotDisturb(true);
            heldNotices_ = 0;
        }
        cfg_.focusMode = mode;
        cfg_.focusUntil = static_cast<int>(focus::Until(span, now));
        cfg_.focusAuto = automatic;
        mc::Log(L"Focus: %s on (%s)", focus::Name(mode).c_str(), focus::UntilText(focus::Until(span, now), now).c_str());
    } else if (prev != focus::kOff) {
        if (!(g_test.on || g_snap.on) && !cfg_.focusPrevDnd) sys::SetDoNotDisturb(false);
        cfg_.focusMode = focus::kOff;
        cfg_.focusUntil = 0;
        cfg_.focusAuto = false;
        mc::Log(L"Focus: off, %d notices came in meanwhile", heldNotices_);
        // As on the Mac: one line about what came in while it was quiet.
        if (heldNotices_ > 0 && banner_ && !game_ && ((g_test.on || g_snap.on) || !sys::DoNotDisturb()))
            banner_->Push(focus::Name(prev) + mc::T(L" selesai", L" ended"),
                          heldNotices_ == 1 ? mc::T(L"1 notifikasi masuk selama Focus. Ada di Pusat Notifikasi.",
                                                    L"1 notification came in during Focus. It's in Notification Center.")
                                            : std::to_wstring(heldNotices_) +
                                                  mc::T(L" notifikasi masuk selama Focus. Ada di Pusat Notifikasi.",
                                                        L" notifications came in during Focus. They're in Notification Center."));
        heldNotices_ = 0;
    }
    if (!(g_test.on || g_snap.on)) cfg_.Save();
    if (island_ && cfg_.focusMode != prev && (mode != focus::kOff || prev != focus::kOff) && !game_) {
        Island::Activity a;
        a.kind = Island::kFocus;
        a.on = cfg_.focusMode != focus::kOff;
        a.focus = a.on ? cfg_.focusMode : prev;
        a.title = focus::Name(a.focus);
        a.sub = a.on ? focus::UntilText(cfg_.focusUntil, now) : mc::T(L"Notifikasi muncul lagi", L"Notifications are back");
        island_->News(a);
    }
    if (bar_) bar_->Invalidate();
    if (cc_ && cc_->IsOpen()) cc_->Invalidate();
    CheckFocus();
}

void App::OpenFocusPanel() {
    if (!cc_) return;
    if (cc_->IsOpen()) {
        cc_->Close();
        return;
    }
    CloseTransientPanels(cc_.get());
    cc_->OpenFocus(bar_ ? bar_->PanelAnchor(0) : POINT{monRect_.right - 8, monRect_.top});
}

void App::SetSleepSchedule(bool on) {
    cfg_.sleepSchedule = on;
    if (!(g_test.on || g_snap.on)) cfg_.Save();
    // Turning the schedule off ends a Sleep it started.
    if (!on && cfg_.focusAuto && cfg_.focusMode) SetFocusMode(focus::kOff, focus::kForever);
    else CheckFocus();
}

void App::CheckFocus() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kTimerFocus);
    const time_t now = time(nullptr);
    tm lt = {};
    localtime_s(&lt, &now);
    const int minute = lt.tm_hour * 60 + lt.tm_min;
    // Time's up.
    if (cfg_.focusMode && cfg_.focusUntil && now >= cfg_.focusUntil) {
        SetFocusMode(focus::kOff, focus::kForever);
        return;
    }
    // The Sleep schedule: on at its start (unless another Focus is on), off at its end if it turned it on.
    if (cfg_.sleepSchedule && !(g_test.on || g_snap.on)) {
        const bool inside = focus::InWindow(cfg_.sleepFrom, cfg_.sleepTo, minute);
        if (inside && !cfg_.focusMode) {
            SetFocusMode(focus::kSleep, focus::kForever, true);
            return;
        }
        if (!inside && cfg_.focusAuto && cfg_.focusMode) {
            SetFocusMode(focus::kOff, focus::kForever);
            return;
        }
    }
    // Sleep until the next change (at most 15 minutes, so a sleeping PC or a changed clock is caught).
    int wait = 15 * 60;
    if (cfg_.focusMode && cfg_.focusUntil) wait = std::min<int>(wait, static_cast<int>(cfg_.focusUntil - now) + 1);
    if (cfg_.sleepSchedule) {
        wait = std::min(wait, focus::SecondsUntil(cfg_.sleepFrom, now));
        wait = std::min(wait, focus::SecondsUntil(cfg_.sleepTo, now));
    }
    if (cfg_.focusMode || cfg_.sleepSchedule) SetTimer(hwnd_, kTimerFocus, static_cast<UINT>(std::max(1, wait)) * 1000, nullptr);
}

void App::ApplyDynamicWallpaper() {
    if (!hwnd_ || g_test.on || g_snap.on) return;
    KillTimer(hwnd_, kTimerWall);
    if (!wall_) wall_ = std::make_unique<wall::Dynamic>();
    const int mode = cfg_.dynWall;
    const std::wstring ours = mc::ToLower(mc::DataDir() + L"\\wallpaper\\");
    auto isOurs = [&](const std::wstring& p) { return !p.empty() && mc::ToLower(p).rfind(ours, 0) == 0; };
    if (mode == wall::kOff) {
        // Put back the wallpaper from before, unless the user has picked another one since.
        if (!cfg_.dynWallBefore.empty()) {
            const std::wstring cur = wall::Current();
            const std::wstring dir = mc::ToLower(cfg_.dynWallFolder + L"\\");
            const bool shownByUs = isOurs(cur) || (!cfg_.dynWallFolder.empty() && mc::ToLower(cur).rfind(dir, 0) == 0);
            if (shownByUs) {
                const std::wstring before = cfg_.dynWallBefore == L"none" ? std::wstring() : cfg_.dynWallBefore;
                if (before.empty() || GetFileAttributesW(before.c_str()) != INVALID_FILE_ATTRIBUTES) wall::Set(before);
                mc::Log(L"Wallpaper: dynamic off, the old wallpaper is back");
            }
            cfg_.dynWallBefore.clear();
            cfg_.Save();
        }
        wall_->Reset();
        wallMode_ = mode, wallFolder_.clear();
        return;
    }
    if (cfg_.dynWallBefore.empty()) {
        // Remember what was up, to put it back later. Our own sky is never "the old wallpaper".
        const std::wstring cur = wall::Current();
        cfg_.dynWallBefore = isOurs(cur) ? L"none" : (cur.empty() ? std::wstring(L"none") : cur);
        cfg_.Save();
    }
    const bool changed = mode != wallMode_ || lstrcmpiW(cfg_.dynWallFolder.c_str(), wallFolder_.c_str());
    wallMode_ = mode, wallFolder_ = cfg_.dynWallFolder;
    if (!wall_->Update(mode, cfg_.dynWallFolder, changed)) {
        SetTimer(hwnd_, kTimerWall, 20 * 1000, nullptr); // still painting the last one
        return;
    }
    const int next = wall_->NextIn(mode, cfg_.dynWallFolder);
    if (next > 0) SetTimer(hwnd_, kTimerWall, static_cast<UINT>(std::min(next + 2, 3600)) * 1000, nullptr);
}

void App::Toast(const std::wstring& title, const std::wstring& body) {
    if (banner_ && !game_) banner_->Push(title, body);
}

ScreenPicker* App::Picker() {
    if (!picker_) {
        picker_ = std::make_unique<ScreenPicker>();
        if (!picker_->Create()) picker_.reset();
    }
    return picker_.get();
}

void App::StartLiveText() {
    ScreenPicker* p = Picker();
    if (!p || p->IsOpen()) return;
    CloseTransientPanels();
    p->Start(ScreenPicker::Mode::Region,
             mc::T(L"Tarik kotak di atas teks untuk menyalinnya  \u00B7  Esc untuk batal", L"Drag over text to copy it  \u00B7  Esc to cancel"),
             [this](const ScreenPicker::Pick& pick) {
                 if (pick.ok) ocr::ReadAsync(pick.img, hwnd_, WM_MC_OCR, ocr::kTagLiveText);
             });
}

void App::OnLiveTextRead(ocr::Result* r) {
    std::unique_ptr<ocr::Result> own(r);
    if (!r) return;
    if (r->tag == ocr::kTagQuickLook) {
        if (quicklook_) quicklook_->OnTextRead(*r);
        return;
    }
    if (!r->ok) {
        Toast(L"Live Text", r->error);
        return;
    }
    if (r->text.empty()) {
        Toast(L"Live Text", mc::T(L"Tidak ada teks di area itu. Coba area yang lebih besar.", L"No text in that area. Try a larger one."));
        return;
    }
    if (!mc::CopyToClipboard(hwnd_, r->text)) {
        Toast(L"Live Text", mc::T(L"Clipboard sedang dipakai app lain. Coba lagi.", L"Another app is holding the clipboard. Try again."));
        return;
    }
    std::wstring preview = r->text;
    for (auto& c : preview)
        if (c == L'\n') c = L' ';
    if (preview.size() > 120) preview = preview.substr(0, 117) + L"\u2026";
    Toast(mc::T(L"Teks Disalin", L"Text Copied"), preview);
}

void App::ShowAlert(const std::wstring& title, const std::wstring& body, std::vector<std::wstring> buttons,
                    std::function<void(int)> onDone, bool warning) {
    alerts_.erase(std::remove_if(alerts_.begin(), alerts_.end(), [](const std::unique_ptr<Alert>& a) { return a->Done(); }), alerts_.end());
    auto a = std::make_unique<Alert>();
    if (a->Create(title, body, std::move(buttons), std::move(onDone), warning)) alerts_.push_back(std::move(a));
}

void App::ReindexApps() {
    if (launcher_) launcher_->Reindex();
}

void App::RunHotCorner(int corner) {
    if (corner < 0 || corner > 3 || game_ || fullscreen_) return;
    if (!g_test.on) mc::Log(L"Hot corner %d: action %d", corner, cfg_.hotCorner[corner]);
    switch (cfg_.hotCorner[corner]) {
    case 1: ToggleLauncher(true); break;
    case 2: ToggleControlCenter(); break;
    case 3: { // show the desktop (Win+D)
        INPUT in[4] = {};
        for (auto& i : in) i.type = INPUT_KEYBOARD;
        in[0].ki.wVk = VK_LWIN;
        in[1].ki.wVk = 'D';
        in[2].ki.wVk = 'D';
        in[2].ki.dwFlags = KEYEVENTF_KEYUP;
        in[3].ki.wVk = VK_LWIN;
        in[3].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(4, in, sizeof(INPUT));
        break;
    }
    case 4: sys::Lock(); break;
    case 5: ToggleCalendar(); break;
    case 6: ToggleMission(); break;
    case 7: DefWindowProcW(hwnd_, WM_SYSCOMMAND, SC_MONITORPOWER, 2); break; // screen off
    case 8: ToggleLauncher(false); break;
    case 9: ToggleClip(); break;
    case 10: SetFocusMode(cfg_.focusMode ? focus::kOff : focus::kDnd, focus::kForever); break;
    case 11: { // Windows' screenshot tool (Win+Shift+S)
        INPUT in[6] = {};
        for (auto& i : in) i.type = INPUT_KEYBOARD;
        const WORD keys[3] = {VK_LWIN, VK_SHIFT, 'S'};
        for (int k = 0; k < 3; ++k) {
            in[k].ki.wVk = keys[k];
            in[5 - k].ki.wVk = keys[k];
            in[5 - k].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        SendInput(6, in, sizeof(INPUT));
        break;
    }
    case 12: StartLiveText(); break;
    case 13: SetStageManager(!cfg_.stageManager); break;
    case 14: DefWindowProcW(hwnd_, WM_SYSCOMMAND, SC_SCREENSAVE, 0); break;
    default: break;
    }
}

void App::PokeHotCorner(int corner) {
    if (g_corners) g_corners->Poke(corner);
}

bool App::HotCornerKeyHeld(int corner) const {
    if (corner < 0 || corner > 3) return false;
    auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    return HotCornerKeysOk(cfg_.hotCornerMod[corner], down(VK_CONTROL), down(VK_MENU), down(VK_SHIFT));
}

bool App::HotCornerKeysOk(int need, bool ctrl, bool alt, bool shift) {
    switch (need) {
    case 1: return ctrl;
    case 2: return alt;
    case 3: return shift;
    default: return true;
    }
}

// ---- events ----------------------------------------------------------------------------------

void App::MusicKey(int which) {
    const media::Command cmds[3] = {media::Command::PlayPause, media::Command::Prev, media::Command::Next};
    if (which < 0 || which > 2) return;
    if (!media::Available()) {
        // No media sessions on this PC: the plain media keys still reach most players.
        const sys::MediaKey keys[3] = {sys::MediaKey::PlayPause, sys::MediaKey::Prev, sys::MediaKey::Next};
        sys::Media(keys[which]);
        return;
    }
    media::Send(cmds[which]);
}

void App::RegisterHotkeys() {
    UnregisterHotKey(hwnd_, kHotkeyLauncher);
    if (launcher_)
        if (!RegisterHotKey(hwnd_, kHotkeyLauncher, (cfg_.launcherHotkey == 1 ? MOD_CONTROL : MOD_ALT) | MOD_NOREPEAT, VK_SPACE))
            mc::Log(L"Launcher shortcut is taken by another app");
    UnregisterHotKey(hwnd_, kHotkeyMission);
    if (cfg_.missionHotkey > 0) {
        const UINT mods[4] = {0, MOD_CONTROL | MOD_ALT, 0, MOD_CONTROL};
        const UINT keys[4] = {0, VK_UP, VK_F3, VK_UP};
        if (!RegisterHotKey(hwnd_, kHotkeyMission, mods[cfg_.missionHotkey] | MOD_NOREPEAT, keys[cfg_.missionHotkey]))
            mc::Log(L"Mission Control shortcut is taken by another app");
    }
    const UINT tileKeys[4] = {VK_LEFT, VK_RIGHT, VK_RETURN, VK_DOWN};
    for (int i = 0; i < 4; ++i) {
        UnregisterHotKey(hwnd_, kHotkeyTile0 + i);
        if (cfg_.tileKeys && !RegisterHotKey(hwnd_, kHotkeyTile0 + i, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, tileKeys[i]))
            mc::Log(L"A window tiling shortcut is taken by another app");
    }
    UnregisterHotKey(hwnd_, kHotkeyLiveText);
    if (cfg_.liveText && !RegisterHotKey(hwnd_, kHotkeyLiveText, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, 'T'))
        mc::Log(L"The Live Text shortcut (Win+Shift+T) is taken by another app");
    UnregisterHotKey(hwnd_, kHotkeyClip);
    if (cfg_.clipHistory && !RegisterHotKey(hwnd_, kHotkeyClip, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'V'))
        mc::Log(L"The clipboard history shortcut (Win+Alt+V) is taken by another app");
    const UINT musicKeys[3] = {VK_SPACE, VK_OEM_COMMA, VK_OEM_PERIOD};
    for (int i = 0; i < 3; ++i) {
        UnregisterHotKey(hwnd_, kHotkeyMusic0 + i);
        if (cfg_.musicKeys && !RegisterHotKey(hwnd_, kHotkeyMusic0 + i, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, musicKeys[i]))
            mc::Log(L"A music shortcut (Ctrl+Alt+Space, comma or period) is taken by another app");
    }
    UnregisterHotKey(hwnd_, kHotkeyScrollShot);
    if (cfg_.scrollShot && !RegisterHotKey(hwnd_, kHotkeyScrollShot, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'S'))
        mc::Log(L"The scrolling screenshot shortcut (Win+Alt+S) is taken by another app");
    UnregisterHotKey(hwnd_, kHotkeyColor);
    if (cfg_.colorPicker && !RegisterHotKey(hwnd_, kHotkeyColor, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, 'C'))
        mc::Log(L"The color picker shortcut (Win+Shift+C) is taken by another app");
}

std::wstring App::HexColor(COLORREF c) {
    wchar_t b[16];
    swprintf(b, 16, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return b;
}

std::wstring App::RgbColor(COLORREF c) {
    wchar_t b[32];
    swprintf(b, 32, L"rgb(%d, %d, %d)", GetRValue(c), GetGValue(c), GetBValue(c));
    return b;
}

void App::StartColorPicker() {
    ScreenPicker* p = Picker();
    if (!p || p->IsOpen()) return;
    CloseTransientPanels();
    p->Start(ScreenPicker::Mode::Color, mc::T(L"Klik untuk salin warnanya  \u00B7  Esc untuk batal", L"Click to copy a color  \u00B7  Esc to cancel"),
             [this](const ScreenPicker::Pick& pick) {
                 if (pick.ok) OnColorPicked(pick.color);
             });
}

bool App::OnColorPicked(COLORREF c) {
    const std::wstring hex = HexColor(c);
    if (!mc::CopyToClipboard(hwnd_, hex)) {
        Toast(mc::T(L"Ambil Warna", L"Color Picker"), mc::T(L"Clipboard sedang dipakai app lain. Coba lagi.", L"Another app is holding the clipboard. Try again."));
        return false;
    }
    Toast(mc::T(L"Warna Disalin", L"Color Copied"), hex + L"  \u00B7  " + RgbColor(c));
    return true;
}

void App::StartScrollShot() {
    ScreenPicker* p = Picker();
    if (!p || p->IsOpen() || scrollshot::Busy()) return;
    CloseTransientPanels();
    p->Start(ScreenPicker::Mode::Region,
             mc::T(L"Tarik kotak di atas bagian yang mau di-scroll  \u00B7  Esc atau gerakkan mouse untuk berhenti",
                   L"Drag over the part to scroll and capture  \u00B7  Esc or move the mouse to stop"),
             [this](const ScreenPicker::Pick& pick) {
                 if (pick.ok) scrollshot::Start(pick.screen, hwnd_, WM_MC_SCROLLSHOT);
             });
}

void App::OnScrollShot(IconPixels* px) {
    std::unique_ptr<IconPixels> own(px);
    if (!px || px->Empty()) {
        Toast(mc::T(L"Screenshot", L"Screenshot"), mc::T(L"Gagal mengambil layar.", L"Couldn't capture the screen."));
        return;
    }
    const std::wstring folder = shot::Folder();
    if (folder.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    const std::wstring path = shot::FreePath(folder, t);
    shot::MarkOwn(path);
    if (!shot::SavePng(*px, path)) {
        Toast(mc::T(L"Screenshot", L"Screenshot"), mc::T(L"Gagal menyimpan screenshot.", L"Couldn't save the screenshot."));
        return;
    }
    mc::Log(L"Scrolling screenshot saved as %s", path.c_str());
    // The thumbnail shows the top of a tall shot, so it stays a picture and not a thin line.
    IconPixels top = px->h > px->w * 3 / 2 ? capture::Crop(*px, RECT{0, 0, px->w, px->w * 6 / 5}) : *px;
    if (thumb_ && !game_) thumb_->Present(path, clip::Shrink(top, 640));
    else Toast(mc::T(L"Screenshot Disimpan", L"Screenshot Saved"), path);
}

void App::OpenMarkup(const std::wstring& path) {
    if (!markup_) {
        markup_ = std::make_unique<Markup>();
        if (!markup_->Create()) {
            markup_.reset();
            return;
        }
    }
    if (!markup_->Open(path))
        Toast(L"Markup", mc::T(L"Gambar ini tidak bisa dibuka.", L"This picture can't be opened."));
}

void App::SetStageManager(bool on) {
    if (cfg_.stageManager == on) return;
    cfg_.stageManager = on;
    cfg_.Save();
    ApplyModules();
}

void App::ToggleMission() {
    if (!mission_) {
        mission_ = std::make_unique<MissionControl>();
        if (!mission_->Create()) {
            mission_.reset();
            return;
        }
    }
    if (mission_->IsOpen()) {
        mission_->Close();
        return;
    }
    CloseTransientPanels(mission_.get());
    mission_->Open();
}

void CALLBACK App::WinEventProc(HWINEVENTHOOK hook, DWORD ev, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    App& a = Get();
    if (ev == EVENT_SYSTEM_FOREGROUND) {
        a.OnForeground(h);
    } else if (ev == EVENT_OBJECT_SHOW && hook == a.showHook_ && obj == OBJID_WINDOW && child == CHILDID_SELF) {
        if (a.cfg_.hideTaskbar && taskbar::IsTaskbarWindow(h)) PostMessageW(a.hwnd_, WM_MC_TASKBAR, 0, 0);
    }
}

void App::OnForeground(HWND h) {
    if (!h || apps::IsOwnWindow(h)) return;
    if (quicklook_) quicklook_->ForegroundChanged(h);
    if (stage_) stage_->ForegroundChanged(h);
    if (widgets_) widgets_->KeepDown();
    tray::KeepOnTop();
    lastApp_ = h;
    if (bar_) bar_->OnForeground(h);
    if (dock_) {
        dock_->RequestRefresh();
        dock_->ForegroundSeen(GetAncestor(h, GA_ROOTOWNER)); // clears that app's badge
    }
    CheckFullscreen();
}

static bool LooksLikeGame(HWND h) {
    QUERY_USER_NOTIFICATION_STATE st;
    if (SUCCEEDED(SHQueryUserNotificationState(&st)) && st == QUNS_RUNNING_D3D_FULL_SCREEN) return true;
    wchar_t cls[96] = {};
    GetClassNameW(h, cls, 96);
    const wchar_t* engines[] = {L"UnrealWindow", L"UnityWndClass", L"SDL_app", L"GLFW30", L"CryENGINE", L"Valve001", L"SDL_Window",
                                L"LaunchUnrealUWindowsClient", L"RiotWindowClass", L"Godot_Engine", L"TankWindowClass"};
    for (const wchar_t* e : engines)
        if (!lstrcmpiW(cls, e)) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        std::wstring s;
        if (QueryFullProcessImageNameW(p, 0, path, &n)) s = mc::ToLower(std::wstring(path, n));
        CloseHandle(p);
        const wchar_t* dirs[] = {L"\\steamapps\\", L"\\epic games\\", L"\\riot games\\", L"\\xboxgames\\", L"\\gog galaxy\\games\\",
                                 L"\\ubisoft game launcher\\games\\", L"\\ea games\\", L"\\battle.net\\", L"\\hoyoplay\\games\\"};
        for (const wchar_t* d : dirs)
            if (s.find(d) != std::wstring::npos) return true;
    }
    return false;
}

void App::CheckFullscreen() {
    HWND fg = GetForegroundWindow();
    const bool fs = fg && !apps::IsOwnWindow(fg) && apps::IsFullscreen(fg);
    const bool game = fs && LooksLikeGame(fg);
    const bool changed = fs != fullscreen_ || game != game_;
    fullscreen_ = fs;
    game_ = game;
    switcher::SetBlocked(game);
    if (stage_) stage_->SetBlocked(game);
    // By default the dock and menu bar stay on top of full-screen apps, like the Windows taskbar.
    const bool hide = fs && (cfg_.hideInFullscreen || (cfg_.hideInGames && game));
    if (bar_) bar_->SetSuppressed(hide);
    if (dock_) dock_->SetSuppressed(hide);
    if (g_corners) g_corners->SetShown(!game);
    if (island_) island_->SetQuiet(fs);
    if (changed) {
        if (dock_) dock_->ConfigureBackground(); // pauses or resumes its animation
        UpdateReservedSpace();
        if (hide) CloseTransientPanels();
        GlassChanged();
    }
}

// ---------------------------------------------------------------------------------------------
// Screen captures

int App::EffectiveGlass() const {
    return cfg_.glass == glass::kLive && cfg_.showInRecordings ? glass::kWallpaper : cfg_.glass;
}

bool App::VisibleToCapture() const { return !Gfx::Get().ExcludingFromCapture(); }

// Live glass copies the screen, so MacClone keeps itself out of screen captures (it would blur
// itself otherwise). Screenshot keys make it visible for a moment; see OnScreenshotKey.
void App::UpdateCaptureVisibility() {
    const bool live = glass::Glass::Get().Mode() == glass::kLive;
    Gfx::Get().SetExcludeFromCapture(live && !shotVisible_);
    // The keyboard hook holds the screenshot keys back until MacClone shows in captures.
    static const bool testHook = GetEnvironmentVariableW(L"MACCLONE_TEST_SHOT_HOOK", nullptr, 0) > 0; // tests (Wine has no live glass)
    if (!g_test.on) switcher::SetShotTarget(live || testHook ? hwnd_ : nullptr);
    // Listen for the screenshot keys only while MacClone hides from captures. Raw input only
    // reports keys (it never delays or changes them) and costs nothing between key presses.
    const bool want = live || (thumb_ && clipListen_);
    if (want != rawKeys_) {
        RAWINPUTDEVICE d = {};
        d.usUsagePage = 0x01; // generic desktop
        d.usUsage = 0x06;     // keyboard
        d.dwFlags = want ? RIDEV_INPUTSINK : RIDEV_REMOVE;
        d.hwndTarget = want ? hwnd_ : nullptr;
        if (RegisterRawInputDevices(&d, 1, sizeof(d)) || !want) rawKeys_ = want;
    }
}

void App::OnRawInput(LPARAM l) {
    RAWINPUT ri = {};
    UINT size = sizeof(ri);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
        return;
    if (ri.header.dwType != RIM_TYPEKEYBOARD || (ri.data.keyboard.Flags & RI_KEY_BREAK)) return;
    const USHORT vk = ri.data.keyboard.VKey;
    const bool win = (GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000;
    const bool shift = GetAsyncKeyState(VK_SHIFT) & 0x8000;
    // Print Screen (alone, with Alt, with Win, Win+Alt for the Game Bar) and Win+Shift+S.
    if (vk == VK_SNAPSHOT || (vk == 'S' && win && shift)) {
        shotKeyAt_ = mc::Now();
        OnScreenshotKey();
    }
}

void App::ToggleClip() {
    if (!clip_) return;
    if (clip_->IsOpen()) clip_->Close();
    else {
        CloseTransientPanels(clip_.get());
        clip_->Open();
    }
}

void App::OnShotReady(shot::Ready* r) {
    std::unique_ptr<shot::Ready> own(r);
    // The tool saved the shot itself: show that file, not the clipboard copy.
    if (!shotPending_.Empty()) {
        KillTimer(hwnd_, kTimerShotSave);
        shotPending_ = IconPixels();
    }
    shotKeyAt_ = -1000;
    if (thumb_ && !game_) thumb_->Present(r->path, r->px);
}

void App::OnClipboardChanged() {
    if (!thumb_ || mc::Now() - shotKeyAt_ > kShotKeyWindow) return;
    IconPixels px;
    if (!shot::ClipboardImage(hwnd_, px)) return;
    shotPending_ = std::move(px);
    shotKeyAt_ = -1000;
    // Give the screenshot tool a moment to save its own file first (Snipping Tool, Win+Print Screen).
    SetTimer(hwnd_, kTimerShotSave, 2500, nullptr);
}

void App::SavePendingShot() {
    KillTimer(hwnd_, kTimerShotSave);
    if (shotPending_.Empty() || !thumb_) return;
    IconPixels px = std::move(shotPending_);
    shotPending_ = IconPixels();
    const std::wstring folder = shot::Folder();
    if (folder.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    const std::wstring path = shot::FreePath(folder, t);
    shot::MarkOwn(path);
    if (!shot::SavePng(px, path)) {
        mc::Log(L"Screenshot: couldn't save %s", path.c_str());
        return;
    }
    mc::Log(L"Screenshot: saved the clipboard picture as %s", path.c_str());
    if (!game_) thumb_->Present(path, px);
}

void App::UpdateWallGlassTimer() {
    if (glass::Glass::Get().WallpaperIsLive()) SetTimer(hwnd_, kTimerWallGlass, kWallGlassMs, nullptr);
    else KillTimer(hwnd_, kTimerWallGlass);
}

// Snipping Tool's area picker (or its window) is in front.
bool App::ScreenshotToolOpen() const {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (!fg || !GetWindowThreadProcessId(fg, &pid) || !pid) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t path[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(p, 0, path, &n) != FALSE;
    CloseHandle(p);
    if (!ok) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"ScreenClippingHost.exe") == 0 || _wcsicmp(name, L"SnippingTool.exe") == 0 ||
           _wcsicmp(name, L"ScreenSketch.exe") == 0;
}

void App::OnShotKeyHeld() {
    // The hook holds the key: show MacClone to captures first (glass frozen, so it never blurs a
    // picture of itself), wait until Windows has drawn the screen that way, then let the key go on.
    shotKeyAt_ = mc::Now();
    OnScreenshotKey();
    // Windows applies the change at its next screen refresh; a few refreshes later the key goes
    // on. (A timer, not DwmFlush: that can wait for ever where nothing is composed.)
    SetTimer(hwnd_, kTimerShotReplay, kShotReplayMs, nullptr);
}

void App::OnScreenshotKey() {
    if (glass::Glass::Get().Mode() != glass::kLive) return; // already visible to captures
    glass::Glass::Get().SetFrozen(true); // first, so the glass never copies a picture of MacClone
    KillTimer(hwnd_, kTimerShotThaw);
    shotVisible_ = true;
    UpdateCaptureVisibility();
    SetTimer(hwnd_, kTimerShotHide, kShotVisibleMs, nullptr);
    mc::Log(L"Screenshot key: MacClone is visible to screen captures for %u s", kShotVisibleMs / 1000);
}

LRESULT CALLBACK App::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    App& a = Get();
    if (!a.hwnd_ && m == WM_NCCREATE) a.hwnd_ = h; // messages arrive before CreateWindowEx returns
    if (a.hwnd_ == h) return a.Handle(m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT App::Handle(UINT m, WPARAM w, LPARAM l) {
    if (m == shellHookMsg_ && shellHookMsg_) {
        switch (w & 0x7FFF) {
        case HSHELL_WINDOWCREATED:
        case HSHELL_WINDOWDESTROYED:
        case HSHELL_REDRAW:
        case HSHELL_WINDOWREPLACED:
        case HSHELL_GETMINRECT:
            if (dock_) dock_->RequestRefresh();
            break;
        case HSHELL_WINDOWACTIVATED:
            OnForeground(reinterpret_cast<HWND>(l));
            break;
        case HSHELL_FLASH:
            if (dock_) dock_->BounceFor(apps::DescribeWindow(reinterpret_cast<HWND>(l)).key);
            break;
        }
        return 0;
    }
    if (m == taskbarCreated_ && taskbarCreated_ && tray::OwnBroadcast()) return 0; // MacClone asked apps for their icons
    if (m == taskbarCreated_ && taskbarCreated_) {
        tray::ExplorerRestarted();
        // Explorer restarted: hide its new taskbar again and re-register with the shell.
        mc::Log(L"Explorer restarted");
        if (cfg_.hideTaskbar) HideTaskbar();
        RegisterShellHookWindow(hwnd_);
        if (topSlot_) {
            topSlot_->Remove();
            bottomSlot_->Remove();
            topSlot_->Create(ABE_TOP);
            bottomSlot_->Create(ABE_BOTTOM);
            topSlot_->Listen(true);
        }
        UpdateReservedSpace();
        return 0;
    }
    switch (m) {
    case WM_MC_GLASS:
        if (glass::Glass::Get().OnCaptureMessage())
            for (Surface* s : Gfx::Get().Surfaces())
                if (dynamic_cast<GlassSource*>(s) || s->Visible()) s->Invalidate();
        if (rawKeys_ && glass::Glass::Get().Mode() != glass::kLive) { // live fell back
            UpdateCaptureVisibility();
            UpdateWallGlassTimer();
        }
        return 0;
    case switcher::kMsgShotKey:
        OnShotKeyHeld();
        return 0;
    case WM_MC_TURNEDOFF:
        for (const std::wstring& name : crash::TakeNewlyOff())
            if (!g_test.on)
                Notify(name + mc::T(L" dimatikan", L" turned off"),
                       mc::T(L"Bagian ini error di PC ini; MacClone tetap jalan. Settings > About menyalakannya lagi.",
                             L"It hit an error on this PC; MacClone kept running. Settings > About turns it back on."));
        return 0;
    case WM_MC_STATUS:
        if (bar_) bar_->OnStatus();
        if (cc_) cc_->OnStatus();
        if (widgets_) widgets_->OnStatus();
        return 0;
    case WM_MC_NETWORKS:
        if (bar_) bar_->OnNetworks();
        if (cc_) cc_->OnNetworks();
        return 0;
    case WM_MC_ICONS:
        if (dock_) dock_->OnIconsLoaded();
        return 0;
    case WM_MC_STACK:
        if (dock_) dock_->OnFolderLoaded();
        return 0;
    case WM_MC_APPINDEX:
        if (launcher_) launcher_->OnIndexReady();
        return 0;
    case WM_MC_FOREGROUND:
        OnForeground(reinterpret_cast<HWND>(l));
        return 0;
    case WM_MC_TASKBAR:
        if (cfg_.hideTaskbar) taskbar::KeepHidden();
        return 0;
    case WM_MC_TOASTS:
        OnToasts();
        return 0;
    case WM_MC_UPDATE:
        OnUpdate();
        return 0;
    case WM_MC_BT:
        OnBluetooth();
        return 0;
    case WM_APP + 77:
        // The self-test's pretend tray icon.
        if (g_test.on) g_test.trayMsgs.push_back(LOWORD(l));
        return 0;
    case WM_MC_TRAY:
        if (bar_) bar_->OnTray();
        return 0;
    case WM_MC_PRIVACY:
        OnPrivacy();
        return 0;
    case WM_MC_CALENDAR:
        if (cal_) cal_->Refresh();
        return 0;
    case WM_MC_ACCENT:
        wallAccentBusy_ = false;
        mc::Log(L"Accent from the wallpaper: %06x", static_cast<int>(w));
        ui::SetWallpaperAccent(static_cast<int>(w));
        for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
        return 0;
    case WM_DEVICECHANGE:
        // A device came or went (headphones connecting are one): read the Bluetooth list again.
        if (w == DBT_DEVNODES_CHANGED || w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) bt::Refresh();
        return TRUE;
    case WM_MC_MEDIA:
        if (cc_) cc_->OnMedia();
        if (music_) music_->OnMedia();
        if (bar_) bar_->OnMedia();
        if (widgets_) widgets_->OnMedia();
        if (island_) island_->OnMedia();
        return 0;
    case WM_MC_COMMAND:
        switch (w) {
        case MC_CMD_QUIT: Quit(0); break;
        case MC_CMD_SETTINGS: OpenSettings(); break;
        case MC_CMD_LAUNCHER: ToggleLauncher(false); break;
        case MC_CMD_INTRO: ShowIntro(); break;
        }
        return 0;
    case kMsgRestoreDone:
        WinAnimRestoreDone(w);
        return 0;
    case WM_HOTKEY:
        if (w == kHotkeyLauncher) ToggleLauncher(false);
        else if (w == kHotkeyMission && !game_) ToggleMission();
        else if (w >= static_cast<WPARAM>(kHotkeyTile0) && w < static_cast<WPARAM>(kHotkeyTile0 + 4) && !game_) {
            const tile::Where where[4] = {tile::Where::Left, tile::Where::Right, tile::Where::Fill, tile::Where::Restore};
            HWND fg = GetForegroundWindow();
            if (!fg || apps::IsOwnWindow(fg)) fg = lastApp_;
            tile::Apply(fg, where[w - kHotkeyTile0]);
        } else if (w == kHotkeyClip && !game_) {
            ToggleClip();
        } else if (w == kHotkeyLiveText && !game_)
            StartLiveText();
        else if (w >= static_cast<WPARAM>(kHotkeyMusic0) && w < static_cast<WPARAM>(kHotkeyMusic0 + 3))
            MusicKey(static_cast<int>(w - kHotkeyMusic0));
        else if (w == kHotkeyScrollShot && !game_)
            StartScrollShot();
        else if (w == kHotkeyColor && !game_)
            StartColorPicker();
        return 0;
    case WM_MC_SHOT:
        OnShotReady(reinterpret_cast<shot::Ready*>(l));
        return 0;
    case WM_MC_SCROLLSHOT:
        OnScrollShot(reinterpret_cast<IconPixels*>(l));
        return 0;
    case WM_CLIPBOARDUPDATE:
        OnClipboardChanged();
        if (clip_) clip_->OnClipboard();
        return 0;
    case WM_MC_OCR:
        OnLiveTextRead(reinterpret_cast<ocr::Result*>(l));
        return 0;
    case WM_INPUT:
        OnRawInput(l);
        return DefWindowProcW(hwnd_, m, w, l);
    case WM_TIMER:
        if (w == kTimerPeek) {
            KillTimer(hwnd_, kTimerPeek);
            if (cfg_.hideTaskbar) taskbar::KeepHidden();
        } else if (w == kTimerFocus) {
            CheckFocus();
        } else if (w == kTimerWall) {
            ApplyDynamicWallpaper();
        } else if (w == kTimerCal) {
            calFeed_.Refresh();
        } else if (w == kTimerShotSave) {
            SavePendingShot();
        } else if (w == kTimerTrim) {
            KillTimer(hwnd_, kTimerTrim);
            // Not while something moves: the pages would only fault back in mid-animation.
            bool busy = false;
            for (Surface* sf : Gfx::Get().Surfaces())
                if (sf->NeedsFrame()) busy = true;
            if (busy) TrimSoon(5000);
            else TrimMemory(L"idle");
        } else if (w == kTimerStartBench) {
            KillTimer(hwnd_, kTimerStartBench);
            RunBenchmark();
        } else if (w == kTimerBench) {
            BenchStep();
        } else if (w == kTimerIdleTest) {
            IdleTestStep();
        } else if (w == kTimerSnapshot) {
            SnapshotStep();
        } else if (w == kTimerSelfTest) {
            SelfTestStep();
        } else if (w == kTimerWallGlass) {
            if (!glass::Glass::Get().WallpaperIsLive()) {
                KillTimer(hwnd_, kTimerWallGlass);
            } else if (!game_ && !locked_) {
                glass::Glass::Get().ReloadWallpaper();
                for (Surface* s : Gfx::Get().Surfaces())
                    if (s->Visible()) s->Invalidate();
            }
        } else if (w == kTimerShotReplay) {
            KillTimer(hwnd_, kTimerShotReplay);
            switcher::ReplayShotKey();
        } else if (w == kTimerShotHide) {
            KillTimer(hwnd_, kTimerShotHide);
            if (ScreenshotToolOpen()) { // still choosing an area: stay visible
                SetTimer(hwnd_, kTimerShotHide, 1000, nullptr);
                return 0;
            }
            shotVisible_ = false;
            UpdateCaptureVisibility();
            SetTimer(hwnd_, kTimerShotThaw, kShotThawMs, nullptr);
        } else if (w == kTimerUpdate) {
            KillTimer(hwnd_, kTimerUpdate);
            const update::Phase ph = update::Updater::Get().State().phase;
            const bool busy = ph != update::Phase::Idle && ph != update::Phase::UpToDate && ph != update::Phase::Failed;
            if (cfg_.updateAutoCheck && !busy && !(updateCard_ && updateCard_->IsOpen())) {
                update::CleanUp();
                update::Updater::Get().Check(false);
            }
            SetTimer(hwnd_, kTimerUpdate, kUpdateEveryMs, nullptr);
        } else if (w == kTimerUpdateShow) {
            if (!fullscreen_ && !game_) {
                KillTimer(hwnd_, kTimerUpdateShow);
                updateWaiting_ = false;
                if (update::Updater::Get().State().phase == update::Phase::Available) ShowUpdateCard();
            }
        } else if (w == kTimerShotThaw) {
            KillTimer(hwnd_, kTimerShotThaw);
            if (!shotVisible_) glass::Glass::Get().SetFrozen(false);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE && l) {
            const auto* ps = reinterpret_cast<const POWERBROADCAST_SETTING*>(l);
            if (IsEqualGUID(ps->PowerSetting, kPowerSaving) && dock_) dock_->ConfigureBackground();
            if (IsEqualGUID(ps->PowerSetting, kBatteryPercent) || IsEqualGUID(ps->PowerSetting, kPowerSource)) OnPowerChanged();
        } else if (w == PBT_APMPOWERSTATUSCHANGE) {
            OnPowerChanged();
        } else if (w == PBT_APMSUSPEND) {
            // Going to sleep: close menus now, so none is left open over the desktop on wake.
            CloseTransientPanels();
        } else if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) {
            OnPowerChanged();
            CheckFocus(); // a Focus may have ended, or the night begun, while the PC slept
            ApplyDynamicWallpaper();
            calFeed_.Refresh();
            Woke(L"sleep");
        }
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        switch (w) {
        case WTS_SESSION_LOCK:
        case WTS_CONSOLE_DISCONNECT:
        case WTS_REMOTE_DISCONNECT:
            if (!locked_) {
                locked_ = true;
                mc::Log(L"Session locked: pausing");
                CloseTransientPanels();
                if (dock_) dock_->UpdateBackgroundTimer();
                TrimSoon(kReleaseSoonAfterLockMs);
            }
            break;
        case WTS_SESSION_UNLOCK:
        case WTS_CONSOLE_CONNECT:
        case WTS_REMOTE_CONNECT:
            if (locked_) {
                locked_ = false;
                Woke(L"unlock");
            }
            break;
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (l && !lstrcmpW(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet")) UpdateTheme();
        if (w == SPI_SETDESKWALLPAPER) {
            glass::Glass::Get().ReloadWallpaper();
            UpdateWallpaperAccent();
            UpdateWallGlassTimer();
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        // A screen was plugged in or out, or its size changed: MacClone moves to (or back to) its screen.
        ScreenChanged();
        if (m == WM_DISPLAYCHANGE) ApplyDynamicWallpaper(); // the sky is painted at the screen's size
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (w) {
            // Logging off or shutting down: put the taskbar back before Windows saves its state.
            endingSession_ = true;
            recovery::RestoreSystem();
        }
        return 0;
    case WM_CLOSE:
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

// ---- frame loop ------------------------------------------------------------------------------
//
// Nothing runs while nothing changes: the loop sleeps in MsgWaitForMultipleObjects with no
// timeout until a message arrives. While something animates, each frame waits for the swap
// chains' "ready for the next frame" signal, so drawing follows the display's refresh rate.

static const wchar_t* ModuleName(Surface* s) {
    wchar_t cls[48] = {};
    GetClassNameW(s->Hwnd(), cls, 48);
    // Names are static strings so the overlay's per-module table never allocates per frame.
    static const wchar_t* names[] = {L"dock", L"menubar", L"controlcenter", L"calendar", L"launcher", L"settings", L"menu",
                                     L"banner", L"alert", L"intro", L"perf", L"macchat", L"widgets", L"picker", L"shot", L"clip", L"other"};
    const wchar_t* classes[] = {L"MacClone.Dock",     L"MacClone.MenuBar", L"MacClone.ControlCenter", L"MacClone.Calendar",
                                L"MacClone.Launcher", L"MacClone.Settings", L"MacClone.Menu",         L"MacClone.Banner",
                                L"MacClone.Alert",    L"MacClone.Intro",   L"MacClone.Perf",          L"MacClone.MacChat", L"MacClone.Widgets",
                                L"MacClone.Picker",   L"MacClone.ShotThumb", L"MacClone.Clip"};
    for (size_t i = 0; i < std::size(classes); ++i)
        if (!wcsncmp(cls, classes[i], wcslen(classes[i]))) return names[i];
    return names[std::size(classes)];
}

void App::Loop() {
    lastFrame_ = mc::Now();
    std::vector<Surface*> due;
    due.reserve(32);
    while (!quit_) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            ++g_bench.messages;
            if (msg.message == WM_TIMER) ++g_bench.timers;
            if (msg.message == WM_QUIT) quit_ = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit_) break;

        if (Gfx::Get().Lost()) {
            if (!Gfx::Get().Recover()) {
                // The GPU went away (driver update). Try again shortly; the watchdog restarts us if it never comes back.
                static int fails = 0;
                if (++fails > 40) Quit(4);
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
                continue;
            }
        }
        {
            // Panels opening, closing or being dragged change what the live glass must watch.
            uint64_t sig = 1469598103934665603ull;
            for (Surface* s : Gfx::Get().Surfaces())
                if (s->Visible() && !dynamic_cast<GlassSource*>(s)) {
                    const RECT r = s->ScreenRect();
                    const LONG v[4] = {r.left, r.top, r.right, r.bottom};
                    for (LONG x : v) sig = (sig ^ static_cast<uint64_t>(static_cast<uint32_t>(x))) * 1099511628211ull;
                }
            if (sig != glassSig_) {
                glassSig_ = sig;
                glassDirty_ = true;
            }
        }
        if (glassDirty_) UpdateGlassInterest();
        if (g_bench.on && g_bench.phase == 4)
            for (Surface* s : Gfx::Get().Surfaces())
                if (s->Visible()) s->Invalidate(); // stress: every visible window redraws every frame

        due.clear();
        for (Surface* s : Gfx::Get().Surfaces())
            if (s->NeedsFrame()) due.push_back(s);
        Gfx& gx = Gfx::Get();
        if (due.empty()) {
            // Idle: sleep until something happens. No timeout, no timer, and the frame clock sleeps too.
            if (!gx.Layered()) gx.WantFrames(false);
            ++g_bench.wakeups;
            MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            continue;
        }
        // Wait for the next refresh of the screen, but stay responsive to input. Every window that
        // has something new draws in the same refresh, so they move together.
        HANDLE tick = gx.Layered() ? gx.FrameTimer() : gx.FrameEvent();
        if (!gx.Layered()) gx.WantFrames(true);
        if (tick) {
            const DWORD r = MsgWaitForMultipleObjectsEx(1, &tick, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (r == WAIT_OBJECT_0 + 1) continue; // input first, then draw
        }
        // Animations are timed by when this frame reaches the screen, so each frame steps by exactly
        // one refresh even if this thread woke a little late.
        const double now = gx.Layered() ? mc::Now() : gx.FrameTime();
        double step = now - lastFrame_;
        if (step > 0.1 || step <= 0) step = gx.Layered() ? 1.0 / 60.0 : gx.RefreshInterval(); // first frame after idle
        const float dt = static_cast<float>(std::min(0.05, step));
        lastFrame_ = now;
        gx.SetFrameNow(now);
        perf::BeginFrame();
        for (Surface* s : due) {
            const double t0 = mc::Now();
            s->Render(now, dt);
            perf::RecordRender(ModuleName(s), (mc::Now() - t0) * 1000.0);
        }
        perf::EndFrame(true);
        ++g_bench.frames;
        if (g_bench.on) BenchFrame();
    }
}

// ---- benchmark -------------------------------------------------------------------------------

void App::RunBenchmark() {
    if (g_bench.on) return;
    g_bench.on = true;
    g_bench.saved = cfg_;
    g_bench.start = mc::Now();
    g_bench.phase = -1;
    for (auto& v : g_bench.phaseFrames) v.clear();
    for (auto& v : g_bench.intervals) v.clear();
    g_bench.memSamples.clear();
    double cpu;
    perf::ProcessUsage(cpu, g_bench.wsStart, g_bench.privStart);
    g_bench.wsPeak = g_bench.wsStart;
    g_bench.privPeak = g_bench.privStart;
    FILETIME c, e;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &g_bench.k0, &g_bench.u0);
    perf::StartRecording();
    CloseTransientPanels();
    SetTimer(hwnd_, kTimerBench, 15, nullptr);
    BenchStep();
}

void App::BenchFrame() {
    const double now = mc::Now();
    const int ph = g_bench.phase;
    if (ph < 0 || ph > 5) return;
    const perf::Stats dummy;
    (void)dummy;
    // perf keeps the frame's CPU time; take the last one recorded.
    static std::vector<double> tmp;
    if (g_bench.lastFrameAt > 0) g_bench.intervals[ph].push_back((now - g_bench.lastFrameAt) * 1000.0);
    g_bench.lastFrameAt = now;
}

void App::BenchStep() {
    const double now = mc::Now();
    const double el = now - g_bench.start;
    const double phaseLen = g_bench.seconds / 5.0;
    int want = std::min(5, static_cast<int>(el / phaseLen));
    const double total = g_bench.soak ? g_bench.seconds + 0 : g_bench.seconds;
    if (el >= total) want = 6;
    if (g_bench.soak && el >= g_bench.seconds * 0.2 * 4 && el < g_bench.seconds) want = 4; // soak keeps stressing

    // Memory samples every 2 s.
    static double lastMem = 0;
    if (now - lastMem > 2.0) {
        lastMem = now;
        double cpu, ws, pv;
        perf::ProcessUsage(cpu, ws, pv);
        g_bench.wsPeak = std::max(g_bench.wsPeak, ws);
        g_bench.privPeak = std::max(g_bench.privPeak, pv);
        g_bench.memSamples.emplace_back(el, pv > 0.05 ? pv : -ws); // Wine reports no private bytes: keep the working set (negative = working set)
    }

    if (want != g_bench.phase) {
        // Store the frames of the phase that ended.
        if (g_bench.phase >= 0) {
            auto rec = perf::StopRecording();
            g_bench.phaseFrames[g_bench.phase].insert(g_bench.phaseFrames[g_bench.phase].end(), rec.begin(), rec.end());
            perf::StartRecording();
            const Gfx::Timing& now = Gfx::Get().Times();
            Gfx::Timing& pt = g_bench.phaseTimes[g_bench.phase];
            pt.build += now.build - g_bench.timesAtStart.build;
            pt.finish += now.finish - g_bench.timesAtStart.finish;
            pt.present += now.present - g_bench.timesAtStart.present;
            pt.draws += now.draws - g_bench.timesAtStart.draws;
        }
        g_bench.timesAtStart = Gfx::Get().Times();
        // Leave the old phase.
        CloseTransientPanels();
        if (settings_ && settings_->IsOpen()) settings_->Close();
        if (g_bench.phase == 4) {
            cfg_.dockBg = g_bench.saved.dockBg;
            cfg_.dockAnim = g_bench.saved.dockAnim;
            if (dock_) dock_->ConfigureBackground();
        }
        if (dock_) PostMessageW(dock_->Hwnd(), WM_MOUSELEAVE, 0, 0);
        g_bench.phase = want;
        g_bench.phaseStart = now;
        g_bench.lastToggle = 0;
        g_bench.lastFrameAt = 0;
        if (want == 4) {
            cfg_.dockBg = 2;
            cfg_.dockAnim = 0;
            if (dock_) dock_->ConfigureBackground();
        }
        if (want >= 6) {
            BenchFinish();
            return;
        }
    }
    const double pt = now - g_bench.phaseStart;
    switch (g_bench.phase) {
    case 0:
        if (dock_) {
            // The pointer sweeps back and forth over the dock, like a person browsing it.
            const float k = 0.5f + 0.5f * static_cast<float>(std::sin(pt * 2.2));
            const int x = static_cast<int>(dock_->W() * (0.08f + 0.84f * k));
            const int y = dock_->H() - static_cast<int>(20 * monScale_);
            PostMessageW(dock_->Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
        }
        break;
    case 1:
        if (now - g_bench.lastToggle > 0.7) {
            g_bench.lastToggle = now;
            static int n = 0;
            if (++n % 2) ToggleControlCenter();
            else ToggleCalendar();
        }
        break;
    case 2:
        if (launcher_) {
            if (!launcher_->IsOpen()) {
                launcher_->Open(true);
                g_bench.lastToggle = now;
            } else if (now - g_bench.lastToggle > 0.6) {
                g_bench.lastToggle = now;
                static int dir = 0;
                PostMessageW(launcher_->Hwnd(), WM_KEYDOWN, (dir++ / 2) % 2 ? VK_LEFT : VK_RIGHT, 0);
            }
        }
        break;
    case 3:
        if (!settings_ || !settings_->IsOpen()) {
            OpenSettings(SettingsWindow::kModules);
            g_bench.lastToggle = now;
        } else if (now - g_bench.lastToggle > 0.45) {
            g_bench.lastToggle = now;
            PostMessageW(settings_->Hwnd(), WM_KEYDOWN, VK_DOWN, 0); // next page, with its slide-in
        }
        break;
    case 4:
    case 5:
        if (dock_) {
            const float k = 0.5f + 0.5f * static_cast<float>(std::sin(pt * 3.0));
            PostMessageW(dock_->Hwnd(), WM_MOUSEMOVE, 0,
                         MAKELPARAM(static_cast<int>(dock_->W() * (0.1f + 0.8f * k)), dock_->H() - static_cast<int>(20 * monScale_)));
        }
        if (now - g_bench.lastToggle > 1.2) {
            g_bench.lastToggle = now;
            ToggleControlCenter();
        }
        break;
    }
}

void App::BenchFinish() {
    KillTimer(hwnd_, kTimerBench);
    auto rec = perf::StopRecording();
    (void)rec;
    g_bench.on = false;
    CloseTransientPanels();
    if (settings_ && settings_->IsOpen()) settings_->Close();
    const Config keep = g_bench.saved;
    cfg_ = keep;
    if (dock_) dock_->ConfigureBackground();

    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const double cpuSec = static_cast<double>((Ft(k) - Ft(g_bench.k0)) + (Ft(u) - Ft(g_bench.u0))) / 1e7;
    const double wall = mc::Now() - g_bench.start;
    double cpuNow, wsEnd, privEnd;
    perf::ProcessUsage(cpuNow, wsEnd, privEnd);

    std::wstring path = g_bench.reportPath;
    if (path.empty()) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t name[96];
        swprintf(name, 96, L"\\benchmark-%04d%02d%02d-%02d%02d%02d.txt", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        path = mc::DataDir() + name;
    }
    FILE* f = _wfopen(path.c_str(), L"w, ccs=UTF-8");
    if (f) {
        fwprintf(f, L"MacClone %ls benchmark\n", MACCLONE_VERSION);
        fwprintf(f, L"Duration %.1f s, monitor scale %.2f, glass mode %d\n\n", wall, monScale_, glass::Glass::Get().Mode());
        fwprintf(f, L"Frame CPU time = time MacClone spends drawing all windows for one frame (budget at 60 Hz: 16.7 ms).\n");
        fwprintf(f, L"Frame interval = time between frames while animating (60 Hz = 16.7 ms).\n\n");
        int totalFrames = 0, over8 = 0, over16 = 0;
        double worst = 0;
        for (int p = 0; p < 5; ++p) {
            const auto& v = g_bench.phaseFrames[p];
            const auto& iv = g_bench.intervals[p];
            int o8 = 0, o16 = 0;
            for (double x : v) {
                if (x > 8) ++o8;
                if (x > 16.7) ++o16;
            }
            int late = 0;
            for (double x : iv)
                if (x > 25) ++late;
            double sum = 0;
            for (double x : v) sum += x;
            const double mx = v.empty() ? 0 : *std::max_element(v.begin(), v.end());
            fwprintf(f, L"[%d] %ls\n", p + 1, kPhaseNames[p]);
            fwprintf(f, L"    frames %zu | CPU per frame avg %.2f ms, p50 %.2f, p95 %.2f, p99 %.2f, max %.2f ms | >8 ms: %d, >16.7 ms: %d\n",
                     v.size(), v.empty() ? 0 : sum / v.size(), Percentile(v, 0.5), Percentile(v, 0.95), Percentile(v, 0.99), mx, o8, o16);
            {
                const Gfx::Timing& pt = g_bench.phaseTimes[p];
                const double n = static_cast<double>(std::max<size_t>(1, v.size()));
                fwprintf(f, L"    split per frame: build %.2f ms (MacClone's drawing code) | finish %.2f ms (Direct2D EndDraw) | present %.2f ms (%ls)\n",
                         pt.build / n, pt.finish / n, pt.present / n,
                         Gfx::Get().Layered() ? L"layered fallback: GPU-to-CPU copy + UpdateLayeredWindow" : L"swap chain Present");
            }
            fwprintf(f, L"    interval p50 %.2f ms, p95 %.2f, p99 %.2f, max %.2f | gaps >25 ms (would be a visible hitch): %d\n\n",
                     Percentile(iv, 0.5), Percentile(iv, 0.95), Percentile(iv, 0.99), iv.empty() ? 0 : *std::max_element(iv.begin(), iv.end()),
                     late);
            totalFrames += static_cast<int>(v.size());
            over8 += o8;
            over16 += o16;
            worst = std::max(worst, mx);
        }
        fwprintf(f, L"All phases: %d frames, worst frame CPU %.2f ms, frames over 8 ms: %d, over 16.7 ms: %d\n", totalFrames, worst, over8, over16);
        fwprintf(f, L"Process CPU during the run: %.2f s of %.1f s (%.1f%% of one core)\n", cpuSec, wall, 100.0 * cpuSec / wall);
        fwprintf(f, L"Memory: start %.1f MB working set / %.1f MB private; end %.1f / %.1f; peak %.1f / %.1f\n", g_bench.wsStart,
                 g_bench.privStart, wsEnd, privEnd, g_bench.wsPeak, g_bench.privPeak);
        fwprintf(f, L"Private memory samples (s: MB):");
        for (const auto& s : g_bench.memSamples) fwprintf(f, L" %.0f:%.1f%ls", s.first, std::fabs(s.second), s.second < 0 ? L"ws" : L"");
        fwprintf(f, L"\n");
        fclose(f);
    }
    mc::Log(L"Benchmark written to %ls", path.c_str());
    if (g_bench.headless) {
        Quit(0);
    } else {
        Notify(mc::T(L"Uji performa selesai", L"Benchmark finished"), mc::T(L"Hasilnya dibuka di Notepad.", L"The result opens in Notepad."));
        apps::OpenAsync(path);
    }
}

void App::IdleTestStep() {
    KillTimer(hwnd_, kTimerIdleTest);
    FILETIME c, e;
    if (!g_bench.idle) {
        // Start: close everything and measure how much MacClone does while nobody touches it.
        g_bench.idle = true;
        CloseTransientPanels();
        g_bench.idleStart = mc::Now();
        g_bench.wakeups = g_bench.messages = g_bench.timers = g_bench.frames = 0;
        GetProcessTimes(GetCurrentProcess(), &c, &e, &g_bench.k0, &g_bench.u0);
        SetTimer(hwnd_, kTimerIdleTest, static_cast<UINT>(g_bench.idleSeconds * 1000), nullptr);
        return;
    }
    FILETIME k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const double wall = mc::Now() - g_bench.idleStart;
    const double cpuSec = static_cast<double>((Ft(k) - Ft(g_bench.k0)) + (Ft(u) - Ft(g_bench.u0))) / 1e7;
    double cpu, ws, pv;
    perf::ProcessUsage(cpu, ws, pv);
    std::wstring path = g_bench.reportPath.empty() ? mc::DataDir() + L"\\idle-test.txt" : g_bench.reportPath;
    if (FILE* f = _wfopen(path.c_str(), L"w, ccs=UTF-8")) {
        fwprintf(f, L"MacClone %ls idle test\n", MACCLONE_VERSION);
        fwprintf(f, L"Measured %.1f s with nothing happening on screen.\n", wall);
        fwprintf(f, L"Process CPU time: %.4f s (%.3f%% of one core)\n", cpuSec, 100.0 * cpuSec / wall);
        // The one expected wake-up: this test's own end timer.
        fwprintf(f, L"Main loop wake-ups: %llu (%.3f per second), messages: %llu, timer messages: %llu, frames drawn: %llu\n",
                 static_cast<unsigned long long>(g_bench.wakeups), g_bench.wakeups / wall, static_cast<unsigned long long>(g_bench.messages),
                 static_cast<unsigned long long>(g_bench.timers), static_cast<unsigned long long>(g_bench.frames));
        fwprintf(f, L"Memory: %.1f MB working set, %.1f MB private\n", ws, pv);
        fclose(f);
    }
    Quit(0);
}

// ---- snapshot ------------------------------------------------------------------------------------

void App::SnapshotStep() {
    // Save what the previous stage shows.
    if (g_snap.stage >= 0) {
        if (!g_snap.list) g_snap.list = _wfopen((g_snap.dir + L"\\snapshots.txt").c_str(), L"w");
        std::vector<std::wstring> seen; // several windows of one kind get _2, _3 … instead of overwriting each other
        for (Surface* s : Gfx::Get().Surfaces()) {
            if (!s->Visible()) continue;
            std::wstring base = std::wstring(kSnapStages[g_snap.stage]) + L"_" + ModuleName(s);
            const int dup = static_cast<int>(std::count(seen.begin(), seen.end(), base));
            seen.push_back(base);
            if (dup > 0) base += L"_" + std::to_wstring(dup + 1);
            const std::wstring name = base + L".png";
            if (s->SaveFramePng(g_snap.dir + L"\\" + name) && g_snap.list) {
                RECT r = s->ScreenRect();
                fwprintf(g_snap.list, L"%ls %ls %d %d %d %d %ls\n", kSnapStages[g_snap.stage], ModuleName(s), r.left, r.top,
                         r.right - r.left, r.bottom - r.top, name.c_str());
            }
        }
        if (g_snap.list) fflush(g_snap.list);
    }
    // Clear the stage.
    CloseTransientPanels();
    if (settings_ && settings_->IsOpen()) settings_->Show(false);
    if (intro_ && intro_->Visible()) intro_->Show(false);
    for (auto& a : alerts_)
        if (a->Visible()) a->Show(false);
    if (banner_ && banner_->Visible()) banner_->Show(false);
    if (chat_ && chat_->Visible()) chat_->Show(false);
    if (MusicOpen()) music_->Close();
    if (updateCard_ && updateCard_->Visible()) updateCard_->Show(false);
    if (deviceHud_ && deviceHud_->Visible()) deviceHud_->Show(false);
    if (picker_ && picker_->IsOpen()) picker_->Cancel();
    if (thumb_ && thumb_->Visible()) thumb_->Show(false);
    if (clip_ && clip_->Visible()) clip_->Show(false);

    ++g_snap.stage;
    while (!g_snap.only.empty() && g_snap.stage < static_cast<int>(std::size(kSnapStages)) &&
           wcsncmp(kSnapStages[g_snap.stage], g_snap.only.c_str(), g_snap.only.size()) != 0)
        ++g_snap.stage;
    if (g_snap.stage >= static_cast<int>(std::size(kSnapStages))) {
        KillTimer(hwnd_, kTimerSnapshot);
        if (g_snap.list) fclose(g_snap.list);
        g_snap.list = nullptr;
        Quit(0);
        return;
    }
    const std::wstring st = kSnapStages[g_snap.stage];
    auto click = [](Surface* s, float dipX, float dipY) {
        const LPARAM at = MAKELPARAM(static_cast<int>(dipX * s->Scale()), static_cast<int>(dipY * s->Scale()));
        PostMessageW(s->Hwnd(), WM_MOUSEMOVE, 0, at);
        PostMessageW(s->Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, at);
        PostMessageW(s->Hwnd(), WM_LBUTTONUP, 0, at);
    };
    if (st == L"light-desktop") {
        cfg_.theme = 1;
        ApplyConfig();
    }
    if (st == L"controlcenter" || st == L"light-controlcenter") ToggleControlCenter();
    if (st == L"calendar-events") {
        cfg_.calHolidays = true;
        calFeed_.SetForTest(TestEvents());
        ToggleCalendar();
    }
    if (st == L"calendar" || st == L"calendar-open") {
        notices_.clear();
        Notify(L"Design review", L"Starts in 10 minutes in room 3.");
        const wchar_t* msgs[3][2] = {{L"Rina", L"Udah sampe belum?"}, {L"Dimas", L"Gas main malem ini"}, {L"Rina", L"Oke aku tunggu di depan"}};
        for (auto& m : msgs) AddTestNotice(L"Discord", L"com.squirrel.Discord.Discord", m[0], m[1], 0x5865F2);
        Notify(L"Download finished", L"final-report.pdf was saved.");
        AddTestNotice(L"Mail", L"microsoft.windowslive.mail", L"Bank statement", L"Your December statement is ready.", 0x1E88E5);
        if (banner_) banner_->Show(false);
        ToggleCalendar();
        if (st == L"calendar-open" && cal_) cal_->ClickGroupForTest(1);
    }
    if (st == L"dock-badges" && dock_) {
        notices_.clear();
        const auto names = dock_->AppNamesForTest();
        const int counts[3] = {3, 1, 12};
        for (size_t i = 0; i < names.size() && i < 3; ++i)
            for (int k = 0; k < counts[i]; ++k) AddTestNotice(names[i], L"", L"Test", L"badge", 0x888888);
        if (banner_) banner_->Show(false);
    }
    if (st == L"mission") {
        // Three windows of different shapes, as Mission Control lays them out.
        std::vector<HWND> wins;
        const wchar_t* titles[3] = {L"Notes \u2014 Shopping list", L"Report.docx", L"Calculator"};
        const int sz[3][2] = {{900, 620}, {700, 860}, {340, 520}};
        for (int i = 0; i < 3; ++i)
            wins.push_back(CreateWindowExW(0, L"STATIC", titles[i], WS_OVERLAPPEDWINDOW | WS_VISIBLE, 80 + i * 200, 90 + i * 40, sz[i][0],
                                           sz[i][1], nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
        if (!mission_) {
            mission_ = std::make_unique<MissionControl>();
            if (!mission_->Create()) mission_.reset();
        }
        if (mission_) mission_->OpenForTest(wins);
    }
    if (st == L"widgets" && widgets_) {
        SYSTEMTIME t = {};
        GetLocalTime(&t);
        t.wHour = 10;
        t.wMinute = 9;
        t.wSecond = 30;
        widgets_->SetTimeForTest(&t);
    }
    if (st == L"stage") {
        // A few stand-in apps with real apps' icons; the first stays in front.
        static std::vector<AppWindow> demo;
        static StageManager sm;
        const wchar_t* names[4] = {L"Notes", L"Notepad", L"Registry Editor", L"Control Panel"};
        const wchar_t* keys[4] = {L"c:\\windows\\system32\\write.exe", L"c:\\windows\\system32\\notepad.exe", L"c:\\windows\\regedit.exe",
                                  L"c:\\windows\\system32\\control.exe"};
        const RECT m = MonitorRect();
        for (int i = 0; i < 4; ++i) {
            AppWindow w;
            w.hwnd = CreateWindowExW(0, L"STATIC", names[i], WS_OVERLAPPEDWINDOW | WS_VISIBLE, m.left + 360 + i * 30, m.top + 120 + i * 20,
                                     900 - i * 120, 620 - i * 60, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            w.key = keys[i];
            demo.push_back(w);
        }
        if (sm.Create()) {
            sm.SetSourceForTest([] { return demo; });
            sm.SetOn(true);
        }
    }
    if ((st == L"quicklook-image" || st == L"quicklook-text") && quicklook_) {
        wchar_t tmp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp);
        std::wstring f = std::wstring(tmp) + (st == L"quicklook-image" ? L"Sunset over the bay.bmp" : L"shopping-list.md");
        if (st == L"quicklook-image") WriteTestBmp(f, 1600, 1000);
        else
            WriteTestText(f, "# Shopping list\n\n- Eggs (12)\n- Coffee beans, the dark roast\n- Oat milk\n- Bread\n\n## For Saturday\n\n"
                             "- Charcoal\n- Corn, 6 ears\n- Lemons\n\t- one for the fish\n\nRemember: the shop closes at 9 on Saturdays.\n");
        if (st == L"quicklook-image") ocr::SetAvailableForTest(true); // shows "Copy Text" even where Windows can't read
        quicklook_->OpenNowForTest(f);
    }
    if ((st == L"bar-privacy" || st == L"island-camera") && bar_) {
        static std::vector<privacy::User> users = {{L"Zoom", true, true}};
        privacy::SetTestUsers(&users);
        privacyWas_.clear();
        OnPrivacy();
        if (st == L"bar-privacy") {
            if (island_) island_->EndNewsForTest();
            bar_->Invalidate();
        }
    }
    if (st == L"bar-stats" && bar_) {
        cfg_.barStatsNet = true;
        bar_->Invalidate();
    }
    if (st.rfind(L"island", 0) == 0 && st != L"island-camera" && island_) {
        media::SetTestSong(true);
        island_->OnMedia();
        island_->EndNewsForTest();
        if (st == L"island-player") island_->HoverForTest(true);
        if (st == L"island-device") {
            Island::Activity a;
            a.kind = Island::kDevice;
            a.title = L"AirPods Pro";
            a.sub = L"Connected";
            a.device = static_cast<int>(TestDevices()[0].kind);
            a.level = 0.8f;
            island_->News(a);
        }
        if (st == L"island-power") {
            Island::Activity a;
            a.kind = Island::kPower;
            a.title = L"Charging";
            a.sub = L"Charger connected";
            a.level = 0.64f;
            island_->News(a);
        }
    }
    if (st == L"focus" && cc_) {
        SetFocusMode(focus::kWork, focus::kHour);
        cc_->OpenFocus(bar_ ? bar_->PanelAnchor(0) : POINT{monRect_.right - 8, monRect_.top});
    }
    if (st == L"wallpaper") {
        // The built-in sky through a day, as pictures beside the snapshots.
        for (int m : {0, 6 * 60 + 10, 7 * 60 + 30, 12 * 60, 16 * 60 + 30, 18 * 60, 18 * 60 + 40, 20 * 60}) {
            wchar_t name[32];
            swprintf(name, 32, L"\\sky_%02d%02d.png", m / 60, m % 60);
            shot::SavePng(wall::RenderSky(1920, 1080, m), g_snap.dir + name);
        }
    }
    if (st == L"clip" && clip_) {
        // A day's worth of copies: text, a link, files, a picture, one pinned.
        clip::History& h = clip_->History();
        h.Clear();
        const double now = mc::Now();
        auto add = [&](clip::Item it, double ago, bool pin = false) {
            if (it.hash == 0) it.hash = clip::Hash(it.text.data(), it.text.size() * sizeof(wchar_t));
            it.at = now - ago;
            it.pinned = pin;
            h.Add(std::move(it));
        };
        clip::Item a;
        a.text = L"Jl. Braga No. 58, Bandung 40111";
        add(a, 7200, true);
        clip::Item b;
        b.text = L"https://github.com/hamadddds1/MacClone/releases";
        add(b, 5400);
        clip::Item c;
        c.kind = clip::Item::Files;
        c.text = L"C:\\Users\\ham\\Documents\\Invoice March.pdf\nC:\\Users\\ham\\Pictures\\logo.png";
        add(c, 3000);
        clip::Item d;
        d.text = L"Meeting moved to Thursday 14:00, same room. Bring the printed draft.";
        add(d, 900);
        clip::Item e;
        e.kind = clip::Item::Image;
        IconPixels px;
        px.w = 160, px.h = 100;
        px.px.resize(160 * 100 * 4);
        for (int y = 0; y < 100; ++y)
            for (int x = 0; x < 160; ++x) {
                uint8_t* q = &px.px[(static_cast<size_t>(y) * 160 + x) * 4];
                q[0] = static_cast<uint8_t>(200 - y), q[1] = static_cast<uint8_t>(110 + x / 2), q[2] = static_cast<uint8_t>(80 + y), q[3] = 255;
            }
        e.w = 1920, e.h = 1200;
        e.thumb = px;
        e.hash = clip::Hash(px.px.data(), px.px.size());
        add(e, 240);
        clip::Item f;
        f.text = L"npm run build -- --release";
        add(f, 20);
        clip_->Open();
    }
    if (st == L"shot-thumb" && thumb_) {
        // A shot of a desktop with a window on it, as just taken.
        IconPixels px;
        px.w = 1280, px.h = 800;
        px.px.resize(static_cast<size_t>(px.w) * px.h * 4);
        for (int y = 0; y < px.h; ++y)
            for (int x = 0; x < px.w; ++x) {
                uint8_t* q = &px.px[(static_cast<size_t>(y) * px.w + x) * 4];
                const bool win = x > 220 && x < 1060 && y > 140 && y < 660, bar = win && y < 184;
                const bool text = win && !bar && x > 270 && x < 900 && ((y - 230) % 44) < 12 && y > 220 && y < 600;
                q[0] = static_cast<uint8_t>(text ? 60 : bar ? 236 : win ? 252 : 200 - y / 6);
                q[1] = static_cast<uint8_t>(text ? 60 : bar ? 236 : win ? 252 : 120 + x / 20);
                q[2] = static_cast<uint8_t>(text ? 64 : bar ? 238 : win ? 252 : 90 + y / 8);
                q[3] = 255;
            }
        thumb_->Present(L"", px);
    }
    if (st == L"livetext") {
        // A frozen "screen" with a page of text, and a drag over part of it.
        const RECT m = MonitorRect();
        const int w = m.right - m.left, h = m.bottom - m.top;
        IconPixels shot;
        HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
        BITMAPINFO bi = {};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        void* bits = nullptr;
        if (HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0)) {
            HGDIOBJ old = SelectObject(mem, dib);
            RECT all = {0, 0, w, h};
            HBRUSH bg = CreateSolidBrush(RGB(86, 118, 168));
            FillRect(mem, &all, bg);
            DeleteObject(bg);
            RECT page = {w / 2 - 420, 120, w / 2 + 420, h - 140};
            FillRect(mem, &page, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            HFONT title = CreateFontW(-34, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            HFONT body = CreateFontW(-19, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, RGB(28, 28, 30));
            SelectObject(mem, title);
            RECT tr = {page.left + 60, page.top + 60, page.right - 60, page.top + 110};
            DrawTextW(mem, L"Trip to Bandung", -1, &tr, DT_LEFT | DT_SINGLELINE);
            SelectObject(mem, body);
            const wchar_t* lines[] = {L"Train leaves Gambir at 08:15, platform 3.", L"Hotel: check in after 14:00, booking code K7Q2M.",
                                      L"Dinner on Saturday at 19:30, table for four.", L"Bring: charger, jacket, umbrella.",
                                      L"Back on Sunday, the 17:40 train."};
            for (int i = 0; i < 5; ++i) {
                RECT lr = {page.left + 60, page.top + 140 + i * 40, page.right - 60, page.top + 172 + i * 40};
                DrawTextW(mem, lines[i], -1, &lr, DT_LEFT | DT_SINGLELINE);
            }
            DeleteObject(title);
            DeleteObject(body);
            GdiFlush();
            shot.w = w;
            shot.h = h;
            shot.px.assign(static_cast<uint8_t*>(bits), static_cast<uint8_t*>(bits) + static_cast<size_t>(w) * h * 4);
            for (size_t i = 3; i < shot.px.size(); i += 4) shot.px[i] = 255;
            SelectObject(mem, old);
            DeleteObject(dib);
            if (ScreenPicker* pk = Picker()) {
                pk->StartForTest(shot, m, ScreenPicker::Mode::Region, L"", nullptr);
                pk->ShowDragForTest(POINT{page.left + 44, page.top + 126}, POINT{page.right - 150, page.top + 300});
            }
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
    }
    if (st == L"switcher" && switcher_) {
        std::vector<AppSwitcher::Entry> es;
        const wchar_t* exe[5] = {L"C:\\windows\\explorer.exe", L"C:\\windows\\system32\\notepad.exe", L"C:\\windows\\regedit.exe",
                                 L"C:\\windows\\system32\\winecfg.exe", L"C:\\windows\\system32\\taskmgr.exe"};
        const wchar_t* names[5] = {L"Files", L"Notepad", L"Registry Editor", L"Settings", L"Task Manager"};
        for (int i = 0; i < 5; ++i) es.push_back(AppSwitcher::Entry{nullptr, mc::ToLower(exe[i]), names[i]});
        switcher_->StartForTest(es);
        switcher_->ShowNowForTest();
    }
    if (st == L"logomenu" && bar_) click(bar_.get(), 20, MenuBarHeight() / bar_->Scale() / 2);
    if ((st == L"spotlight-settings" || st == L"spotlight-convert") && launcher_) {
        launcher_->Open(false);
        for (wchar_t c : std::wstring(st == L"spotlight-settings" ? L"blue" : L"10 km")) PostMessageW(launcher_->Hwnd(), WM_CHAR, c, 0);
    }
    if (st == L"launcher-search" && launcher_) {
        launcher_->Open(false);
        for (wchar_t c : std::wstring(L"no")) PostMessageW(launcher_->Hwnd(), WM_CHAR, c, 0);
    }
    if (st == L"appmenu" && bar_) bar_->OpenAppMenuForTest();
    if (st == L"launcher-chrome" && launcher_) {
        launcher_->Open(false);
        for (wchar_t c : std::wstring(L"chrome")) PostMessageW(launcher_->Hwnd(), WM_CHAR, c, 0);
    }
    if (st == L"launcher-grid" && launcher_) launcher_->Open(true);
    if (st == L"settings-modules" || st == L"light-settings") OpenSettings(SettingsWindow::kModules);
    if (st == L"settings-look") OpenSettings(SettingsWindow::kLook);
    if (st == L"settings-corners") {
        cfg_.modHotCorners = true;
        cfg_.hotCorner[1] = 8, cfg_.hotCornerMod[1] = 0;
        cfg_.hotCorner[2] = 9, cfg_.hotCornerMod[2] = 1;
        OpenSettings(SettingsWindow::kCornersPage);
    }
    if (st == L"settings-wallpaper") {
        cfg_.dynWall = 1;
        OpenSettings(SettingsWindow::kLook);
        if (settings_) settings_->ScrollForTest(420);
    }
    if (st == L"settings-dock") OpenSettings(SettingsWindow::kDockPage);
    if (st == L"settings-notify") OpenSettings(SettingsWindow::kNotifyPage);
    if (st == L"settings-winanim") OpenSettings(SettingsWindow::kWinAnimPage);
    if (st == L"settings-system") OpenSettings(SettingsWindow::kSystemPage);
    if (st == L"settings-about") OpenSettings(SettingsWindow::kAbout);
    if (st == L"banner" && banner_) {
        // As a notification from another app arrives (the app's own icon shows on Windows).
        banner_->Push(L"Rina", L"Nanti sore jadi ketemu jam 4?", L"Discord", L"com.squirrel.Discord.Discord");
    }
    if (st == L"alert")
        ShowAlert(mc::T(L"Nyalakan animasi jendela?", L"Turn on window animations?"),
                  mc::T(L"Animasi ini mengubah cara jendela app lain muncul. Beberapa game dengan anti-cheat atau antivirus bisa "
                        L"menganggapnya mencurigakan. MacClone mematikannya otomatis saat game berjalan.",
                        L"These animations change how other apps' windows appear. Some games with anti-cheat, or antivirus "
                        L"apps, may treat this as suspicious. MacClone turns it off by itself while a game runs."),
                  {mc::T(L"Nyalakan", L"Turn On"), mc::T(L"Batal", L"Cancel")}, nullptr, true);
    if (st == L"intro-hello") ShowIntro();
    if (st == L"intro-tips") {
        ShowIntro();
        if (intro_) intro_->NextStep();
    }
    if (st == L"chat-empty") OpenChat();
    if (st == L"chat-list") {
        OpenChat();
        if (chat_) {
            chat_->TestFillList();
            chat_->TestReplay(L"My MacClone windows show dark square corners around the rounded edges. Can you find why and fix it?", -1, false);
        }
    }
    if ((st == L"player" || st == L"light-player") && !MusicOpen()) ToggleMusic(false);
    if (st == L"markup") {
        if (!markup_) {
            markup_ = std::make_unique<Markup>();
            if (!markup_->Create()) markup_.reset();
        }
        if (markup_) {
            IconPixels pic = wall::RenderSky(1280, 720, 17 * 60 + 40);
            // A made-up chat line to blur: dark bars where the text would be.
            for (int y = 300; y < 420; ++y)
                for (int x = 360; x < 920; ++x) {
                    uint8_t* p = &pic.px[(static_cast<size_t>(y) * pic.w + x) * 4];
                    const bool ink = (y % 40) < 16 && ((x / 9) % 5) != 0 && y < 410;
                    const uint8_t v = ink ? 40 : 245;
                    p[0] = p[1] = p[2] = v;
                }
            markup_->OpenForTest(L"", pic);
            markup_->BlurForTest(RECT{360, 300, 920, 340});
            markup_->ShowDragForTest(240, 230, 520, 290);
        }
    }
    if (st == L"music-sources") {
        media::SetTestSources({{L"Spotify.exe", true}, {L"chrome", false}, {L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic", false}});
        if (!MusicOpen()) ToggleMusic(false);
    }
    if (st == L"chat-working" || st == L"chat-done" || st == L"chat-activity" || st == L"light-chat") {
        OpenChat();
        if (chat_)
            chat_->TestReplay(L"My MacClone windows show dark square corners around the rounded edges. Can you find why and fix it?",
                              st == L"chat-working" ? -2 : -1, st == L"chat-activity");
    }
    if (st == L"update-available" || st == L"update-progress" || st == L"update-done") {
        if (!updateCard_) {
            updateCard_ = std::make_unique<UpdateCard>();
            if (!updateCard_->Create()) updateCard_.reset();
        }
        if (updateCard_) updateCard_->ShowForTest(st == L"update-available" ? 0 : st == L"update-progress" ? 1 : 3);
    }
    if (st == L"sound-page") {
        static const std::vector<sys::AudioOut> outs = {
            {L"a", L"Speakers (Realtek(R) Audio)", false},
            {L"b", L"Headphones (AirPods Pro)", true},
            {L"c", L"LG ULTRAGEAR (NVIDIA High Definition Audio)", false},
        };
        sys::SetTestAudioOutputs(&outs);
        ToggleControlCenter();
        if (cc_) cc_->OpenPageForTest(3);
    }
    if (st == L"bt-page" || st == L"bt-hud" || st == L"bt-hud-off") {
        bt::SetTestDevices(TestDevices());
        if (st == L"bt-page") {
            ToggleControlCenter();
            if (cc_) cc_->OpenPageForTest(2);
        } else {
            bt::Change c;
            c.dev = TestDevices()[0];
            c.connected = st == L"bt-hud";
            c.dev.connected = c.connected;
            bt::PushTestChange(c);
        }
    }
    if (st.rfind(L"bar-", 0) == 0) {
        // The menu bar's status icons: a calm state, a change caught mid-pop, Wi-Fi joining, and
        // headphones with the charger in.
        sys::Status s;
        s.hasBattery = s.wifiAdapter = s.wifiOn = s.wifiConnected = s.hasAudio = true;
        s.battery = 0.64f;
        s.wifiBars = 3;
        s.volume = 0.7f;
        s.ssid = L"Rumah";
        sys::SetTestStatus(&s);
        bt::SetTestDevices({});
        if (bar_) bar_->OnStatus();
        if (st == L"bar-pop" || st == L"bar-joining" || st == L"bar-phones") {
            if (st == L"bar-pop") s.charging = s.muted = true;
            if (st == L"bar-joining") {
                s.wifiConnected = false;
                s.wifiConnecting = true;
            }
            if (st == L"bar-phones") {
                s.charging = true;
                bt::SetTestDevices(TestDevices()); // AirPods connected: sound goes to headphones
            }
            // The stage before drew the calm state; this changes it.
            sys::SetTestStatus(&s);
            if (bar_) bar_->OnStatus();
            SetTimer(hwnd_, kTimerSnapshot, st == L"bar-pop" ? 90 : 1600, nullptr);
            return;
        }
        if (st == L"bar-tray") {
            // Four apps' icons; the second is moved behind the arrow, which is open.
            tray::ClearForTest();
            const DWORD me = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(hwnd_));
            const wchar_t* ids[4] = {IDI_APPLICATION, IDI_INFORMATION, IDI_WARNING, IDI_SHIELD};
            for (int i = 0; i < 4; ++i) {
                auto d = tray::Pack(NIM_ADD, me, 50 + i, NIF_MESSAGE | NIF_ICON | NIF_TIP, WM_APP + 77, L"Test " + std::to_wstring(i));
                reinterpret_cast<DWORD*>(d.data())[7] = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(LoadIconW(nullptr, ids[i])));
                tray::FeedForTest(d);
            }
            cfg_.trayIcons = true;
            cfg_.trayHidden = {L"macclone.exe#51"};
            if (bar_) {
                bar_->OnTray();
                bar_->OpenTrayForTest();
            }
            SetTimer(hwnd_, kTimerSnapshot, 1600, nullptr);
            return;
        }
    }
    if (st == L"perf") {
        sys::SetTestStatus(nullptr);
        cfg_.modPerfOverlay = true;
        ApplyModules();
    }
    if (st == L"light-desktop") {
        cfg_.modPerfOverlay = false;
        ApplyModules();
    }
    SetTimer(hwnd_, kTimerSnapshot, 1600, nullptr);
}
