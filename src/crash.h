// Last line of defence inside the MacClone process: if anything goes badly wrong, the taskbar
// comes back before the process ends, and a small crash report is written to
// %APPDATA%\MacClone\logs. The watchdog then restarts MacClone.
//
// The report names where it stopped: the function (from a symbol list built into MacClone.exe),
// the functions that called it, and what MacClone was doing ("Where"). Risky calls into
// undocumented parts of Windows run inside Guard(): if one of them crashes, MacClone carries on,
// logs it and turns that one part off, instead of going down.
#pragma once
#include "common.h"

namespace crash {
void Install();
// Where to post WM_MC_TURNEDOFF when a guarded part crashes and is turned off.
void SetWindow(HWND hwnd);

// What this thread is doing right now, for the crash report ("opening Control Center").
// Pass a string literal; nullptr clears it.
void Where(const char* what);

// Marks this thread as working inside a part ("controlcenter", L"Control Center") until the
// scope ends (a null part does nothing). If MacClone crashes there twice (across restarts),
// that part is turned off.
class Within {
public:
    Within(const char* part, const wchar_t* name);
    ~Within();
    Within(const Within&) = delete;
    Within& operator=(const Within&) = delete;

private:
    void* prevPart_ = nullptr;
    void* prevName_ = nullptr;
    bool active_ = false;
};

// Runs fn. If it crashes (bad memory access, bad instruction, divide by zero), fn is abandoned,
// the crash is logged, `part` is turned off for good (see IsOff) and false is returned.
// Only for calls that touch no MacClone state a crash could leave half-done, such as reading a
// Windows setting. part is a short id ("airplane"), name what users see ("Airplane Mode").
bool Guard(const char* part, const wchar_t* name, const std::function<void()>& fn);

// True when a part crashed before and was turned off (kept in HKCU\Software\MacClone\TurnedOff).
bool IsOff(const char* part);
// Names of the parts that crashed since MacClone started; cleared by the call.
std::vector<std::wstring> TakeNewlyOff();
// Turns every part back on (Settings > About).
void ResetOff();
// What users call the parts turned off now ("Airplane Mode").
std::vector<std::wstring> OffNames();

// The last crash, read once after a restart: what MacClone was doing and the function it stopped in.
struct Last {
    bool found = false;
    std::wstring where; // "opening Control Center" or ""
    std::wstring func;  // "ControlCenter::OnOpen" or ""
    std::wstring partName; // the part it was in ("Control Center") or ""
    bool turnedOff = false; // that part crashed twice, so it is off now
};
Last TakeLast();

// For the self-test: crashes inside a guard on purpose and reports whether MacClone survived.
bool TestGuard();
// For the self-test: the function name for an address in MacClone.exe ("" if unknown).
std::wstring SymbolFor(const void* addr);
} // namespace crash
