// Scrolling screenshots: drag over a part of a window (a web page, a chat, a document) and MacClone
// scrolls it for you, captures each step and joins them into one tall picture. It stops by itself
// at the end of the page, or when you press Esc or move the mouse.
#pragma once
#include "common.h"

namespace scrollshot {

// How many rows `next` scrolled past `prev` (both the same size): 0 when nothing moved, -1 when
// they don't line up. `hint` is the step measured last time (0 if none), used to settle ties on
// plain areas. The rightmost strip (the scroll bar, which moves) is ignored.
int Offset(const IconPixels& prev, const IconPixels& next, int hint);

// Joins frames as they come. A strip that stays put at the bottom (a chat's message box, a
// cookie bar) is kept once, at the very end, instead of after every step.
class Stitcher {
public:
    enum Status { kAdded, kSame, kLost };
    Status Add(const IconPixels& frame);
    IconPixels Result() const;
    int Height() const { return all_.h; }
    int Frames() const { return frames_; }

private:
    IconPixels all_, last_;
    int footer_ = -1;
    int hint_ = 0;
    int frames_ = 0;
};

// Scrolls the window under `screen` (screen pixels) and captures it on a worker thread, then
// posts `msg` to `notify` with a new IconPixels* (empty when nothing could be captured).
void Start(const RECT& screen, HWND notify, UINT msg);
bool Busy();

} // namespace scrollshot
