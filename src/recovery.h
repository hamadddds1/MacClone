// Puts Windows back exactly as it was. Used by the app on quit, the watchdog after a crash, the
// crash handler, the uninstaller and the "Restore taskbar" shortcut.
#pragma once
#include "common.h"

namespace recovery {
// Shows the taskbar again and turns Windows' own minimize/maximize animation back on if
// MacClone turned it off. Cheap and safe to call many times, from any process.
void RestoreSystem();

// Window animations: switch Windows' own minimize/maximize animation off for this session only
// (nothing is written to the user's saved settings) and remember how it was.
void DisableWindowsMinMaxAnimation();
void RestoreWindowsMinMaxAnimation();

// Puts Windows' notification banner setting back as it was before MacClone's "Do not disturb"
// tile first changed it. Only the uninstaller calls this: while MacClone is installed the
// user's own choice in the tile stands.
void RestoreNotifications();
} // namespace recovery
