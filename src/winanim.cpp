#include "winanim.h"

#include "app.h"
#include "apps.h"
#include "dock.h"
#include "recovery.h"

#include <dwmapi.h>
#include <tlhelp32.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace {

const int kSlices = 28;              // horizontal strips used for the genie curve
const UINT kMsgRestoreDone = WM_APP + 91;

const wchar_t* const kAntiCheat[] = {
    L"easyanticheat.exe", L"easyanticheat_eos.exe", L"easyanticheat_eos_setup.exe", L"beservice.exe", L"beservice_x64.exe",
    L"bedaisy.exe",       L"vgc.exe",               L"vgtray.exe",                  L"faceit.exe",   L"faceitservice.exe",
    L"faceitclient.exe",  L"eaanticheat.gameservice.exe", L"eaac.exe",              L"gamemon.exe",  L"gamemon64.exe",
    L"gameguard.des",     L"npggnt.des",            L"pnkbstra.exe",                L"pnkbstrb.exe", L"sguard64.exe",
    L"sguardsvc64.exe",   L"ace-tray.exe",          L"ace-guard client.exe",        L"xxd-0.xem",    L"x3.xem",
    L"mhyprot2.sys",      L"zakynthos.exe",         L"atvi-randgrid_sr.exe",        L"ricochet.exe", L"nprotect.exe",
};

double Now() { return mc::Now(); }

float Smooth(float t) {
    t = mc::Clamp(t, 0, 1);
    return t * t * (3 - 2 * t);
}
float EaseInCubic(float t) {
    t = mc::Clamp(t, 0, 1);
    return t * t * t;
}


// The rectangle a minimized window comes back to, in screen pixels.
RECT RestoredRect(HWND h) {
    WINDOWPLACEMENT wp = {sizeof(wp)};
    GetWindowPlacement(h, &wp);
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    if (wp.flags & WPF_RESTORETOMAXIMIZED) return mi.rcWork;
    RECT r = wp.rcNormalPosition; // workspace coordinates
    if (!(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    }
    return r;
}

} // namespace

namespace winanim {

std::wstring ExeNameOf(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!pid) return L"";
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return L"";
    wchar_t path[MAX_PATH * 2];
    DWORD n = MAX_PATH * 2;
    std::wstring out;
    if (QueryFullProcessImageNameW(p, 0, path, &n)) {
        out.assign(path, n);
        out = mc::ToLower(out.substr(out.find_last_of(L"\\/") + 1));
    }
    CloseHandle(p);
    return out;
}

bool AntiCheatRunning() {
    // Process list snapshot: about a millisecond. Callers keep the answer for a while.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {sizeof(pe)};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        const std::wstring n = mc::ToLower(pe.szExeFile);
        for (const wchar_t* a : kAntiCheat)
            if (n == a) {
                found = true;
                break;
            }
    }
    CloseHandle(snap);
    return found;
}

} // namespace winanim

// ---------------------------------------------------------------------------------------------

struct WinAnim::Impl {
    enum class Kind { Minimize, Restore };
    struct Job {
        Kind kind;
        HWND target;
        RECT from, to;     // screen pixels
        double seconds;
        int effect;        // 0 genie, 1 scale
    };

    // Main thread state.
    HWINEVENTHOOK minHook = nullptr;
    bool running = false;
    std::wstring paused;
    double antiCheatCheckedAt = -100;
    bool antiCheat = false;
    HWND notify = nullptr;

    // Worker thread: owns the overlay window and plays one job at a time, paced by the compositor.
    std::thread worker;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> jobs;
    std::atomic<bool> stop{false};

    static Impl* self;

    void Start() {
        if (running) return;
        stop = false;
        worker = std::thread([this] { Run(); });
        recovery::DisableWindowsMinMaxAnimation();
        minHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, &Impl::OnEvent, 0, 0,
                                  WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        // No open or maximize effect: the real window is already on screen then, and a moving copy
        // over it can only look doubled. Minimize and restore play while the real window is hidden.
        running = true;
    }

    void StopAll() {
        if (!running) return;
        if (minHook) UnhookWinEvent(minHook);
        minHook = nullptr;
        {
            std::lock_guard<std::mutex> lk(mu);
            stop = true;
            jobs.clear();
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
        recovery::RestoreWindowsMinMaxAnimation();
        running = false;
    }

    // Why animations should not play right now ("" when they may).
    std::wstring Reason(HWND target) {
        const Config& c = App::Get().Cfg();
        if (App::Get().Fullscreen()) return mc::T(L"app layar penuh sedang di depan", L"a full-screen app is in front");
        if (Now() - antiCheatCheckedAt > 15) {
            antiCheat = winanim::AntiCheatRunning();
            antiCheatCheckedAt = Now();
        }
        if (antiCheat) return mc::T(L"anti-cheat game sedang jalan", L"game anti-cheat is running");
        if (target) {
            const std::wstring exe = winanim::ExeNameOf(target);
            for (const auto& e : c.winAnimExclude)
                if (exe == e) return L"";  // excluded: silently skipped, not a global pause
        }
        return L"";
    }

    bool Allowed(HWND target) {
        paused = Reason(nullptr);
        if (!paused.empty()) return false;
        if (target) {
            const std::wstring exe = winanim::ExeNameOf(target);
            for (const auto& e : App::Get().Cfg().winAnimExclude)
                if (exe == e) return false;
        }
        return true;
    }

    double Duration(double base) const { return App::Get().Cfg().reduceMotion ? base * 0.5 : base; }

    void Queue(const Job& j) {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (jobs.size() > 4) jobs.pop_front();
            jobs.push_back(j);
        }
        cv.notify_one();
    }

    static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG child, DWORD, DWORD) {
        if (!self || obj != OBJID_WINDOW || child != CHILDID_SELF || !h) return;
        self->Handle(ev, h);
    }

    void Handle(DWORD ev, HWND h) {
        if (!apps::IsAppWindow(h) || apps::IsOwnWindow(h)) return;
        const Config& c = App::Get().Cfg();
        if (ev == EVENT_SYSTEM_MINIMIZESTART) {
            if (!Allowed(h)) return;
            const AppWindow aw = apps::DescribeWindow(h);
            RECT icon;
            if (!App::Get().DockPtr() || !App::Get().DockPtr()->IconScreenRect(aw.key, icon)) return;
            Queue(Job{Kind::Minimize, h, RestoredRect(h), icon, Duration(c.winAnimEffect == 0 ? 0.46 : 0.32), c.winAnimEffect});
        }
    }

    // ---- worker ----

    HWND overlay = nullptr;
    HTHUMBNAIL thumbs[kSlices] = {};

    static LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCHITTEST) return HTTRANSPARENT;
        if (m == WM_ERASEBKGND) {
            RECT r;
            GetClientRect(h, &r);
            FillRect(reinterpret_cast<HDC>(w), &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        return DefWindowProcW(h, m, w, l);
    }

    void Run() {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = OverlayProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"MacClone.WinAnim";
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        RegisterClassW(&wc);
        overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                  L"MacClone.WinAnim", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
        if (overlay) SetLayeredWindowAttributes(overlay, RGB(0, 0, 0), 0, LWA_COLORKEY); // black is see-through
        while (!stop) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                // Sleeps with no timer at all until a job arrives.
                cv.wait(lk, [&] { return stop || !jobs.empty(); });
                if (stop) break;
                job = jobs.front();
                jobs.pop_front();
            }
            if (overlay) Play(job);
        }
        if (overlay) DestroyWindow(overlay);
        overlay = nullptr;
    }

    void Pump() {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }

    void Play(const Job& j) {
        // Any failure only skips the effect; the target window is never touched except for the
        // restore that MacClone itself was asked to do.
        HMONITOR mon = MonitorFromRect(&j.from, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        const RECT M = mi.rcMonitor;
        SetWindowPos(overlay, HWND_TOPMOST, M.left, M.top, M.right - M.left, M.bottom - M.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        const int n = j.effect == 0 ? kSlices : 1;
        SIZE src = {};
        bool ok = true;
        for (int i = 0; i < n && ok; ++i) ok = SUCCEEDED(DwmRegisterThumbnail(overlay, j.target, &thumbs[i]));
        if (ok) ok = SUCCEEDED(DwmQueryThumbnailSourceSize(thumbs[0], &src)) && src.cx > 0 && src.cy > 0;
        if (ok) {
            const double t0 = Now();
            for (;;) {
                if (stop) break;
                float p = static_cast<float>((Now() - t0) / j.seconds);
                const bool last = p >= 1;
                p = mc::Clamp(p, 0, 1);
                Frame(j, n, src, M, p);
                DwmFlush(); // wait for the next composition: exactly one update per screen refresh
                Pump();
                if (last) break;
            }
        }
        for (int i = 0; i < n; ++i)
            if (thumbs[i]) {
                DwmUnregisterThumbnail(thumbs[i]);
                thumbs[i] = nullptr;
            }
        if (j.kind == Kind::Restore) PostMessageW(App::Get().Hwnd(), kMsgRestoreDone, reinterpret_cast<WPARAM>(j.target), 0);
        ShowWindow(overlay, SW_HIDE);
    }

    void Frame(const Job& j, int n, SIZE src, const RECT& M, float p) {
        // Direction: minimize goes window -> icon, restore goes icon -> window.
        RECT S = j.from, T = j.to;
        if (j.kind == Kind::Restore) {
            std::swap(S, T);
            p = 1 - p; // play the minimize curve backwards
        }
        const float Sl = static_cast<float>(S.left - M.left), St = static_cast<float>(S.top - M.top);
        const float Sw = static_cast<float>(S.right - S.left), Sh = static_cast<float>(S.bottom - S.top);
        const float Tl = static_cast<float>(T.left - M.left), Tt = static_cast<float>(T.top - M.top);
        const float Tw = static_cast<float>(T.right - T.left), Th = static_cast<float>(T.bottom - T.top);

        DWM_THUMBNAIL_PROPERTIES tp = {};
        tp.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
        tp.fVisible = TRUE;
        tp.fSourceClientAreaOnly = FALSE;

        if (n == 1) {
            // Scale: the whole picture shrinks into the icon.
            const float k = mc::EaseInOut(p);
            tp.rcSource = RECT{0, 0, src.cx, src.cy};
            tp.rcDestination = RECT{static_cast<LONG>(mc::Lerp(Sl, Tl, k)), static_cast<LONG>(mc::Lerp(St, Tt, k)),
                                    static_cast<LONG>(mc::Lerp(Sl + Sw, Tl + Tw, k)), static_cast<LONG>(mc::Lerp(St + Sh, Tt + Th, k))};
            tp.opacity = static_cast<BYTE>(255 * (1 - Smooth((p - 0.7f) / 0.3f)));
            DwmUpdateThumbnailProperties(thumbs[0], &tp);
            return;
        }
        // Genie: strips near the bottom lead; each strip first narrows toward the icon's width,
        // then everything pours down into the icon.
        const float down = Tt > St; // the dock is below the window (the usual case)
        (void)down;
        for (int i = 0; i < n; ++i) {
            const float v0 = static_cast<float>(i) / n, v1 = static_cast<float>(i + 1) / n;
            const float v = (v0 + v1) / 2;
            const float q = mc::Clamp(p * 1.45f - (1 - v) * 0.45f, 0, 1);
            const float hx = Smooth(mc::Clamp(q * 1.6f, 0, 1));
            const float vy = EaseInCubic(q);
            const float left = mc::Lerp(Sl, Tl, hx), right = mc::Lerp(Sl + Sw, Tl + Tw, hx);
            const float y0 = mc::Lerp(St + v0 * Sh, Tt + v0 * Th, vy), y1 = mc::Lerp(St + v1 * Sh, Tt + v1 * Th, EaseInCubic(mc::Clamp(p * 1.45f - (1 - v1) * 0.45f, 0, 1)));
            tp.rcSource = RECT{0, static_cast<LONG>(v0 * src.cy), src.cx, static_cast<LONG>(v1 * src.cy)};
            tp.rcDestination = RECT{static_cast<LONG>(left), static_cast<LONG>(y0), static_cast<LONG>(std::max(left + 1, right)),
                                    static_cast<LONG>(std::max(y0 + 1, y1 + 0.5f))};
            tp.opacity = static_cast<BYTE>(255 * (1 - Smooth((p - 0.85f) / 0.15f)));
            DwmUpdateThumbnailProperties(thumbs[i], &tp);
        }
    }
};

WinAnim::Impl* WinAnim::Impl::self = nullptr;

WinAnim::WinAnim() : impl_(std::make_unique<Impl>()) { Impl::self = impl_.get(); }

WinAnim::~WinAnim() {
    impl_->StopAll();
    Impl::self = nullptr;
}

void WinAnim::ApplyConfig() {
    const Config& c = App::Get().Cfg();
    if (!c.winAnim || !c.winAnimWarned) {
        impl_->StopAll();
        return;
    }
    // Re-create hooks so a changed maximize/open setting takes effect.
    impl_->StopAll();
    impl_->Start();
}

void WinAnim::Stop() { impl_->StopAll(); }

bool WinAnim::Running() const { return impl_->running; }

bool WinAnim::RestoreFromDock(HWND h, const RECT& iconScreen) {
    if (!impl_->running || !IsIconic(h) || !impl_->Allowed(h)) return false;
    const Config& c = App::Get().Cfg();
    impl_->Queue(Impl::Job{Impl::Kind::Restore, h, RestoredRect(h), iconScreen, impl_->Duration(c.winAnimEffect == 0 ? 0.42 : 0.3),
                           c.winAnimEffect});
    return true;
}

std::wstring WinAnim::PausedReason() const { return impl_->running ? impl_->Reason(nullptr) : L""; }

// Called by the app when the restore animation ends.
void WinAnimRestoreDone(WPARAM w) {
    HWND h = reinterpret_cast<HWND>(w);
    if (IsWindow(h)) apps::Activate(h);
}
