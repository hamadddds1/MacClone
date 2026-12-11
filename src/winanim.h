// Window animations without touching other apps.
//
// MacClone never loads code into other programs. It listens to Windows' "a window is being
// minimized / restored / maximized" notices from outside, and plays the motion on its own
// transparent overlay using live DWM thumbnails (the same picture the Alt+Tab previews use):
//  - minimize: the window pours into its dock icon ("genie") or shrinks into it ("scale");
//  - restore from the dock: the reverse;
// There is no open or maximize effect: then the real window is already on screen, and without
// hiding another app's window (which would mean changing that app) a copy over it looks doubled.
// While it is on, Windows' own minimize/maximize animation is switched off for this session only
// and comes back when MacClone ends (also after a crash).
//
// It is off until the user turns it on (after a warning), and it pauses by itself while a game or
// any full-screen app is in front, while an anti-cheat service is running, and for apps on the
// exclusion list. Any failure here only turns the effect off; it never stops MacClone.
#pragma once
#include "common.h"

#include <memory>

class WinAnim {
public:
    WinAnim();
    ~WinAnim();
    // Reads the settings and starts or stops listening.
    void ApplyConfig();
    void Stop();
    bool Running() const;
    // Called by the dock. Returns true if the animation will restore the window itself.
    bool RestoreFromDock(HWND h, const RECT& iconScreen);
    // Why the effect is paused right now ("" if it is not).
    std::wstring PausedReason() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

namespace winanim {
// True if a process that is known to run with anti-cheat is running.
bool AntiCheatRunning();
// Lower-case exe file name of a window's process ("" if unknown).
std::wstring ExeNameOf(HWND h);
} // namespace winanim
