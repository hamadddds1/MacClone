#include "tile.h"
#include "app.h"
#include "apps.h"
#include "dock.h"

#include <dwmapi.h>

#include <map>

namespace tile {
namespace {
std::map<HWND, RECT> g_before; // each tiled window's own rect before its first tile
bool g_allowOwn = false;
} // namespace

RECT Target(Where w, const RECT& work, const RECT& cur, int gap) {
    const int L = work.left + gap, T = work.top + gap, R = work.right - gap, B = work.bottom - gap;
    const int mx = (work.left + work.right) / 2, my = (work.top + work.bottom) / 2;
    const int h = gap / 2;
    switch (w) {
    case Where::Left: return RECT{L, T, mx - h, B};
    case Where::Right: return RECT{mx + (gap - h), T, R, B};
    case Where::Top: return RECT{L, T, R, my - h};
    case Where::Bottom: return RECT{L, my + (gap - h), R, B};
    case Where::TopLeft: return RECT{L, T, mx - h, my - h};
    case Where::TopRight: return RECT{mx + (gap - h), T, R, my - h};
    case Where::BottomLeft: return RECT{L, my + (gap - h), mx - h, B};
    case Where::BottomRight: return RECT{mx + (gap - h), my + (gap - h), R, B};
    case Where::Fill: return RECT{L, T, R, B};
    case Where::Center: {
        const int cw = std::min<int>(cur.right - cur.left, R - L), ch = std::min<int>(cur.bottom - cur.top, B - T);
        const int x = (work.left + work.right - cw) / 2, y = (work.top + work.bottom - ch) / 2;
        return RECT{x, y, x + cw, y + ch};
    }
    case Where::Restore: return cur;
    }
    return cur;
}

void AllowOwnForTest(bool on) { g_allowOwn = on; }

RECT WorkArea(HWND hw) {
    HMONITOR mon = MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    RECT work = mi.rcWork;
    const RECT m = App::Get().MonitorRect();
    if (mi.rcMonitor.left == m.left && mi.rcMonitor.top == m.top) {
        work.top = std::max<LONG>(work.top, m.top + App::Get().MenuBarHeight());
        if (Dock* d = App::Get().DockPtr()) work.bottom = std::min<LONG>(work.bottom, m.bottom - d->ReservedHeight());
    }
    return work;
}

bool Apply(HWND h, Where w) {
    if (!h) return false;
    h = GetAncestor(h, GA_ROOT);
    if (!IsWindow(h) || (apps::IsOwnWindow(h) && !g_allowOwn) || IsHungAppWindow(h)) return false;
    // Only windows that can be resized.
    const LONG style = GetWindowLongW(h, GWL_STYLE);
    if (!(style & WS_THICKFRAME) && w != Where::Center && w != Where::Restore) return false;
    for (auto it = g_before.begin(); it != g_before.end();)
        it = IsWindow(it->first) ? std::next(it) : g_before.erase(it);
    if (IsIconic(h) || IsZoomed(h)) ShowWindow(h, SW_RESTORE);
    RECT wr = {}, vis = {};
    GetWindowRect(h, &wr);
    // Windows' invisible resize borders: the visible frame is what lines up.
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof(vis)))) vis = wr;
    const RECT pad = {vis.left - wr.left, vis.top - wr.top, wr.right - vis.right, wr.bottom - vis.bottom};
    RECT to;
    if (w == Where::Restore) {
        auto it = g_before.find(h);
        if (it == g_before.end()) return false;
        to = it->second;
        g_before.erase(it);
        SetWindowPos(h, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return true;
    }
    if (!g_before.count(h)) g_before[h] = wr;
    const UINT dpi = GetDpiForWindow(h);
    const int gap = MulDiv(8, dpi ? dpi : 96, 96);
    to = Target(w, WorkArea(h), vis, gap);
    SetWindowPos(h, nullptr, to.left - pad.left, to.top - pad.top, (to.right - to.left) + pad.left + pad.right,
                 (to.bottom - to.top) + pad.top + pad.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}
} // namespace tile
