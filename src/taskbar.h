// Hiding the Windows taskbar while MacClone runs, and always bringing it back.
//
// Nothing in Windows is changed for good: the taskbar window is only hidden, and its
// "automatically hide" setting is switched on so apps can use the freed space. The setting it
// had before is kept in HKCU\Software\MacClone and put back by Restore(), which the app, the
// watchdog, the crash handler, the uninstaller and the "Restore taskbar" shortcut all call.
#pragma once
#include "common.h"

namespace taskbar {

// Hides every taskbar (main and other monitors). Safe to call again; keeps the first saved state.
void Hide();
// Shows the taskbar again and puts back its earlier auto-hide setting. Safe to call any time.
void Restore();
// True if MacClone hid the taskbar and has not restored it yet (also across restarts).
bool HiddenByUs();
// Hides any taskbar window that Windows showed again. Returns true if one was re-hidden.
bool KeepHidden();
// Shows the taskbar for a moment so tray icons can be reached; KeepHidden() hides it again later.
void PeekTray();
// True for Windows taskbar windows.
bool IsTaskbarWindow(HWND hwnd);
// The window title of MacClone's own stand-in tray (tray.h), which shares the taskbar's class name.
constexpr wchar_t kOurTrayTitle[] = L"MacClone Tray";
// True for MacClone's own stand-in tray window.
bool IsOurTray(HWND hwnd);
// Explorer's main taskbar window (never MacClone's stand-in), or null.
HWND ExplorerTray();

} // namespace taskbar
