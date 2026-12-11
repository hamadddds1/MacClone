#include "scrollshot.h"

#include "picker.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

namespace scrollshot {
namespace {

std::atomic<bool> g_busy{false};

constexpr int kMaxHeight = 15000; // pictures past this get too big to show or share
constexpr int kMaxSteps = 150;

int IgnoredRight(int w) { return w >= 80 ? std::min(24, w / 10) : 0; }

// One hash per row (the scroll bar strip left out), and whether the row is all one color.
void Rows(const IconPixels& img, std::vector<uint64_t>& hash, std::vector<char>& plain) {
    const int w = img.w - IgnoredRight(img.w);
    hash.assign(static_cast<size_t>(img.h), 0);
    plain.assign(static_cast<size_t>(img.h), 1);
    for (int y = 0; y < img.h; ++y) {
        const uint8_t* row = &img.px[static_cast<size_t>(y) * img.w * 4];
        uint64_t h = 1469598103934665603ull;
        uint32_t first;
        memcpy(&first, row, 4);
        bool same = true;
        for (int x = 0; x < w; ++x) {
            uint32_t p;
            memcpy(&p, row + x * 4, 4);
            p &= 0x00FFFFFF;
            if (same && p != (first & 0x00FFFFFF)) same = false;
            h = (h ^ p) * 1099511628211ull;
        }
        hash[static_cast<size_t>(y)] = h;
        plain[static_cast<size_t>(y)] = same ? 1 : 0;
    }
}

void CopyRows(IconPixels& dst, const IconPixels& src, int from, int count) {
    if (count <= 0) return;
    const size_t stride = static_cast<size_t>(src.w) * 4;
    dst.px.insert(dst.px.end(), src.px.begin() + static_cast<ptrdiff_t>(from * stride),
                  src.px.begin() + static_cast<ptrdiff_t>((from + count) * stride));
    dst.h += count;
}

} // namespace

int Offset(const IconPixels& prev, const IconPixels& next, int hint) {
    if (prev.Empty() || next.Empty() || prev.w != next.w || prev.h != next.h) return -1;
    const int h = prev.h;
    std::vector<uint64_t> hp, hn;
    std::vector<char> pp, pn;
    Rows(prev, hp, pp);
    Rows(next, hn, pn);
    if (hp == hn) return 0;
    // A bar that stays at the bottom (the same in both) is left out, so it can't spoil the match.
    int foot = 0;
    while (foot < h / 3 && hp[static_cast<size_t>(h - 1 - foot)] == hn[static_cast<size_t>(h - 1 - foot)]) ++foot;
    const int body = h - foot;
    int best = -1;
    float bestScore = 0;
    const int minOverlap = std::max(8, body / 5);
    for (int d = 1; d <= body - minOverlap; ++d) {
        const int n = body - d;
        int seen = 0, match = 0;
        for (int y = 0; y < n; ++y) {
            if (pn[static_cast<size_t>(y)]) continue; // plain rows match anything: they tell nothing
            ++seen;
            if (hn[static_cast<size_t>(y)] == hp[static_cast<size_t>(y + d)]) ++match;
        }
        if (seen < 3) continue;
        const float score = static_cast<float>(match) / seen;
        const bool better = score > bestScore + 0.001f ||
                            (score > bestScore - 0.001f && best > 0 && hint > 0 && std::abs(d - hint) < std::abs(best - hint));
        if (better) {
            bestScore = std::max(bestScore, score);
            best = d;
        }
    }
    return bestScore >= 0.85f ? best : -1;
}

Stitcher::Status Stitcher::Add(const IconPixels& frame) {
    if (frame.Empty()) return kLost;
    if (frames_ == 0) {
        all_ = frame;
        last_ = frame;
        frames_ = 1;
        return kAdded;
    }
    const int d = Offset(last_, frame, hint_);
    if (d == 0) return kSame;
    if (d < 0) return kLost;
    const int h = frame.h, stride = frame.w * 4;
    if (footer_ < 0) {
        // Rows at the bottom that didn't move: a bar that stays on screen while the page scrolls.
        int f = 0;
        while (f < h / 3 && memcmp(&last_.px[static_cast<size_t>(h - 1 - f) * stride], &frame.px[static_cast<size_t>(h - 1 - f) * stride],
                                   static_cast<size_t>(stride)) == 0)
            ++f;
        footer_ = f;
        all_.h -= footer_;
        all_.px.resize(static_cast<size_t>(all_.h) * stride);
    }
    const int f = std::min(footer_, h - d - 1);
    CopyRows(all_, frame, h - d - f, d);
    last_ = frame;
    hint_ = d;
    ++frames_;
    return kAdded;
}

IconPixels Stitcher::Result() const {
    IconPixels out = all_;
    if (frames_ > 1 && footer_ > 0) CopyRows(out, last_, last_.h - footer_, footer_);
    return out;
}

bool Busy() { return g_busy; }

void Start(const RECT& screen, HWND notify, UINT msg) {
    if (g_busy.exchange(true)) return;
    std::thread([screen, notify, msg] {
        POINT old = {};
        GetCursorPos(&old);
        const POINT c = {(screen.left + screen.right) / 2, (screen.top + screen.bottom) / 2};
        SetCursorPos(c.x, c.y);
        Sleep(200); // let the picker's window go away first
        Stitcher s;
        s.Add(capture::Grab(screen));
        const int notches = std::clamp<int>((screen.bottom - screen.top) / 160, 1, 4);
        int same = 0;
        for (int step = 0; step < kMaxSteps && s.Height() < kMaxHeight; ++step) {
            if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) break;
            POINT now = {};
            GetCursorPos(&now);
            if (std::abs(now.x - c.x) > 24 || std::abs(now.y - c.y) > 24) break; // the mouse moved: stop here
            INPUT in = {};
            in.type = INPUT_MOUSE;
            in.mi.dwFlags = MOUSEEVENTF_WHEEL;
            in.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA * notches);
            SendInput(1, &in, sizeof(in));
            Sleep(280); // smooth scrolling settles
            Stitcher::Status st = s.Add(capture::Grab(screen));
            if (st == Stitcher::kLost) {
                Sleep(350); // a page still drawing: one more look
                st = s.Add(capture::Grab(screen));
            }
            if (st == Stitcher::kLost) break;
            if (st == Stitcher::kSame) {
                if (++same >= 2) break; // the end of the page
            } else {
                same = 0;
            }
        }
        POINT now = {};
        GetCursorPos(&now);
        if (std::abs(now.x - c.x) <= 24 && std::abs(now.y - c.y) <= 24) SetCursorPos(old.x, old.y);
        auto* out = new IconPixels(s.Result());
        mc::Log(L"Scrolling screenshot: %d steps, %d x %d", s.Frames(), out->w, out->h);
        g_busy = false;
        if (!PostMessageW(notify, msg, 0, reinterpret_cast<LPARAM>(out))) delete out;
    }).detach();
}

} // namespace scrollshot
