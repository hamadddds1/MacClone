// Entry point. One exe plays several roles, picked by the command line:
//   (none) / --autostart / --settings     the watchdog, which starts and guards the shell
//   --shell [--recovered|--restarted]     the shell itself (started by the watchdog)
//   --safe-notice                         the "MacClone was stopped" notice after 3 crashes
//   --bench N --report F / --idle-test N  measurement runs, without the watchdog
//   --quit                                ends a running MacClone
//   --restore-taskbar                     ends MacClone and makes sure the taskbar is back
//   --uninstall [--quiet]                 removes MacClone (see setup.h); MacCloneSetup.exe installs
#include "app.h"
#include "guard.h"
#include "recovery.h"
#include "setup.h"

#include <shellapi.h>

namespace {

void EndRunning() {
    if (HWND g = guard::FindGuard()) {
        PostMessageW(g, WM_MC_COMMAND, MC_CMD_QUIT, 0);
        for (int i = 0; i < 50 && guard::FindGuard(); ++i) Sleep(100);
    } else if (HWND s = guard::FindShell()) {
        PostMessageW(s, WM_MC_COMMAND, MC_CMD_QUIT, 0);
        for (int i = 0; i < 50 && guard::FindShell(); ++i) Sleep(100);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring cmd = GetCommandLineW();
    auto has = [&](const wchar_t* a) { return cmd.find(a) != std::wstring::npos; };

    // MacCloneSetup.exe (this exe with the app embedded) installs.
    if (setup::HasPayload() && !has(L" --uninstall")) return setup::RunInstaller(cmd);
    if (has(L" --uninstall-run")) return setup::RunUninstaller(cmd);
    if (has(L" --uninstall")) return setup::StartUninstall(cmd);
    if (has(L" --restore-taskbar")) {
        EndRunning();
        recovery::RestoreSystem();
        return 0;
    }
    if (has(L" --quit")) {
        EndRunning();
        recovery::RestoreSystem();
        return 0;
    }
    if (has(L" --shell") || has(L" --safe-notice") || has(L" --bench") || has(L" --idle-test") ||
        has(L" --snapshot") || has(L" --selftest")) {
        // Measurement runs also restore the taskbar when they end, like a normal quit.
        const int code = App::Get().Run(cmd);
        return code;
    }
    std::wstring extra;
    if (has(L" --settings")) extra = L"--settings";
    return guard::Run(extra, has(L" --autostart"));
}
