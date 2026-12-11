#include "guard.h"

#include "config.h"
#include "recovery.h"

#include <deque>

namespace {

const wchar_t kGuardClass[] = L"MacClone.Guard";
const wchar_t kShellClass[] = L"MacClone.Shell";
const int kHotkeyEmergency = 0x4D43; // "MC"
const UINT_PTR kTickTimer = 1;

struct State {
    PROCESS_INFORMATION shell = {};
    bool running = false;
    bool quitting = false;     // a normal quit was asked for
    bool emergency = false;
    int hungTicks = 0;
    std::deque<double> crashes;
    HWND hwnd = nullptr;
    int exitCode = 0;
} g;

HWND FindWindowOfProcess(const wchar_t* cls, DWORD pid) {
    struct Ctx {
        const wchar_t* cls;
        DWORD pid;
        HWND found;
    } ctx = {cls, pid, nullptr};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            wchar_t name[64] = {};
            GetClassNameW(h, name, 64);
            if (lstrcmpW(name, c->cls)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (c->pid && pid != c->pid) return TRUE;
            c->found = h;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

bool StartShell(const std::wstring& args) {
    std::wstring cmd = L"\"" + mc::ExePath() + L"\" --shell";
    if (!args.empty()) cmd += L" " + args;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &g.shell)) {
        mc::Log(L"Watchdog: could not start MacClone (error %lu)", GetLastError());
        return false;
    }
    CloseHandle(g.shell.hThread);
    g.shell.hThread = nullptr;
    g.running = true;
    g.hungTicks = 0;
    return true;
}

void EndShell(UINT code) {
    if (!g.running) return;
    TerminateProcess(g.shell.hProcess, code);
    WaitForSingleObject(g.shell.hProcess, 3000);
}

void RunDetached(const wchar_t* args) {
    std::wstring cmd = L"\"" + mc::ExePath() + L"\" " + args;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

LRESULT CALLBACK GuardProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_HOTKEY:
        if (w == kHotkeyEmergency) {
            mc::Log(L"Watchdog: emergency stop (Ctrl+Alt+Shift+M)");
            g.emergency = true;
            EndShell(0xE5C);
            recovery::RestoreSystem();
            PostQuitMessage(0);
        }
        return 0;
    case WM_MC_COMMAND:
        if (w == MC_CMD_QUIT) g.quitting = true;
        if (HWND shell = g.running ? FindWindowOfProcess(kShellClass, g.shell.dwProcessId) : nullptr)
            PostMessageW(shell, WM_MC_COMMAND, w, l);
        else if (w == MC_CMD_QUIT)
            PostQuitMessage(0);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (w) recovery::RestoreSystem();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

bool TooManyCrashes() {
    const double now = mc::Now();
    g.crashes.push_back(now);
    while (!g.crashes.empty() && now - g.crashes.front() > 120.0) g.crashes.pop_front();
    return g.crashes.size() >= 3;
}

// Waits up to ms while still handling messages. Returns false if the watchdog should end.
bool Pump(DWORD ms) {
    const DWORD until = GetTickCount() + ms;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const DWORD now = GetTickCount();
        if (now >= until) return true;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, until - now, QS_ALLINPUT);
    }
}

} // namespace

namespace guard {

HWND FindShell() { return FindWindowOfProcess(kShellClass, 0); }
HWND FindGuard() { return FindWindowOfProcess(kGuardClass, 0); }

int Run(const std::wstring& extraArgs, bool autostart) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\MacClone.Guard");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Already running. Opening MacClone again shows its settings, like reopening a Mac app.
        if (!autostart) {
            HWND other = nullptr;
            for (int i = 0; i < 20 && !other; ++i, Sleep(100)) other = FindGuard();
            if (other) {
                DWORD pid = 0;
                GetWindowThreadProcessId(other, &pid);
                AllowSetForegroundWindow(ASFW_ANY);
                const bool quit = extraArgs.find(L"--quit") != std::wstring::npos;
                PostMessageW(other, WM_MC_COMMAND, quit ? MC_CMD_QUIT : MC_CMD_SETTINGS, 0);
            }
        }
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    Config cfg;
    cfg.Load();
    mc::Log(L"Watchdog started (MacClone %ls)", MACCLONE_VERSION);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GuardProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kGuardClass;
    RegisterClassExW(&wc);
    // A real (hidden) window, so it hears about log off and shut down.
    g.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kGuardClass, L"MacClone Watchdog", WS_POPUP, 0, 0, 0, 0, nullptr,
                             nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!RegisterHotKey(g.hwnd, kHotkeyEmergency, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'M'))
        mc::Log(L"Watchdog: emergency hotkey is taken by another app");
    SetProcessShutdownParameters(0x3FF, 0); // hear about shut down early

    std::wstring args = extraArgs;
    if (autostart) args += L" --autostart";
    bool keepGoing = true;
    while (keepGoing) {
        if (!StartShell(args)) {
            recovery::RestoreSystem();
            break;
        }
        args.clear();
        // Watch the shell.
        double lastPing = mc::Now();
        for (;;) {
            MSG msg;
            bool quitMsg = false;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) quitMsg = true;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (quitMsg) {
                keepGoing = false;
                break;
            }
            // Wakes only when the shell ends, a message arrives, or every 5 s for the freeze check.
            const DWORD r = MsgWaitForMultipleObjects(1, &g.shell.hProcess, FALSE, 5000, QS_ALLINPUT);
            if (r == WAIT_OBJECT_0) break; // the shell ended
            const double now = mc::Now();
            if (now - lastPing >= 5.0) {
                lastPing = now;
                HWND shell = FindWindowOfProcess(kShellClass, g.shell.dwProcessId);
                if (shell && IsHungAppWindow(shell)) {
                    if (++g.hungTicks >= 3) { // not answering for about 20 seconds
                        mc::Log(L"Watchdog: MacClone stopped responding; restarting it");
                        recovery::RestoreSystem();
                        EndShell(0xDEAD);
                        break;
                    }
                } else {
                    g.hungTicks = 0;
                }
            }
        }
        if (!keepGoing) break;

        DWORD code = 0;
        GetExitCodeProcess(g.shell.hProcess, &code);
        CloseHandle(g.shell.hProcess);
        g.shell = {};
        g.running = false;

        if (code == 0 || g.quitting) { // normal quit
            recovery::RestoreSystem();
            break;
        }
        if (code == 2) { // asked to restart (for example after changing the language)
            args = L"--restarted";
            continue;
        }
        // A crash or a freeze. The taskbar comes back right away.
        recovery::RestoreSystem();
        mc::Log(L"Watchdog: MacClone ended unexpectedly (code 0x%08lX)", code);
        cfg.Load();
        if (TooManyCrashes()) {
            mc::Log(L"Watchdog: 3 crashes in 2 minutes; safe mode (MacClone stays off, taskbar stays)");
            RunDetached(L"--safe-notice");
            break;
        }
        if (!cfg.watchdog) break;
        if (!Pump(1000)) break;
        args = L"--recovered";
    }

    if (g.running) EndShell(0);
    recovery::RestoreSystem();
    UnregisterHotKey(g.hwnd, kHotkeyEmergency);
    DestroyWindow(g.hwnd);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    mc::Log(L"Watchdog ended");
    return 0;
}

} // namespace guard
