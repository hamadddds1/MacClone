// The watchdog. "MacClone.exe" with no arguments starts this small process, which starts the real
// MacClone ("--shell") and watches it:
//  - normal quit: make sure the taskbar is back, then end;
//  - crash or freeze: bring the taskbar back at once, then start MacClone again;
//  - 3 crashes within 2 minutes: safe mode. The taskbar stays, MacClone stays off, and a notice
//    explains what happened;
//  - Ctrl+Alt+Shift+M at any time: emergency stop. MacClone ends and the taskbar comes back.
#pragma once
#include "common.h"

namespace guard {
// Runs the watchdog. extraArgs are passed to the first start of the shell (for example --settings).
int Run(const std::wstring& extraArgs, bool autostart);
// Finds the running shell's window, or nullptr.
HWND FindShell();
// Finds the running watchdog's window, or nullptr.
HWND FindGuard();
} // namespace guard
