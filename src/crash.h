// Last line of defence inside the MacClone process: if anything goes badly wrong, the taskbar
// comes back before the process ends, and a small crash report is written to
// %APPDATA%\MacClone\logs. The watchdog then restarts MacClone.
#pragma once
#include "common.h"

namespace crash {
void Install();
} // namespace crash
