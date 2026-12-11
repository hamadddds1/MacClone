// Window tiling, like macOS Sequoia: halves, quarters, fill and center, with a small margin
// between tiles, from the menu bar's Window menu or the keyboard (Ctrl+Alt+Left/Right for the
// halves, Ctrl+Alt+Enter to fill, Ctrl+Alt+Down for the size it had before).
#pragma once
#include "common.h"

namespace tile {
enum class Where { Left, Right, Top, Bottom, TopLeft, TopRight, BottomLeft, BottomRight, Fill, Center, Restore };

// Where a window goes inside `work` (pixels). `current` is its rect now (for Center); `gap`
// is the margin around and between tiles.
RECT Target(Where w, const RECT& work, const RECT& current, int gap);
// The area windows tile in on the window's screen: the work area, kept clear of MacClone's
// menu bar and dock.
RECT WorkArea(HWND h);
// Moves the window (the app's top window, never MacClone's own). Remembers its size the
// first time, for Restore.
bool Apply(HWND h, Where w);
// Self-test: let Apply move MacClone's own test window.
void AllowOwnForTest(bool on);
} // namespace tile
