#include "mission.h"
#include "app.h"
#include "apps.h"
#include "dock.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace {
const UINT kMsgFinish = WM_APP + 0x3B0;
const int kSpringKey = 1;

D2D1_RECT_F Lerp(const D2D1_RECT_F& a, const D2D1_RECT_F& b, float t) {
    return D2D1::RectF(mc::Lerp(a.left, b.left, t), mc::Lerp(a.top, b.top, t), mc::Lerp(a.right, b.right, t),
                       mc::Lerp(a.bottom, b.bottom, t));
}
} // namespace

std::vector<D2D1_RECT_F> MissionGrid(const std::vector<D2D1_SIZE_F>& sizes, const D2D1_RECT_F& area, float gap, float labelH) {
    const int n = static_cast<int>(sizes.size());
    std::vector<D2D1_RECT_F> out(n);
    if (n == 0) return out;
    const float W = area.right - area.left, H = area.bottom - area.top;
    // Try every column count; keep the one that shows the most window area.
    int bestCols = 1;
    float bestArea = -1;
    for (int cols = 1; cols <= n; ++cols) {
        const int rows = (n + cols - 1) / cols;
        const float cw = (W - gap * (cols - 1)) / cols, ch = (H - gap * (rows - 1)) / rows - labelH;
        if (cw <= 10 || ch <= 10) continue;
        float total = 0;
        for (const auto& s : sizes) {
            const float k = std::min({cw / std::max(1.0f, s.width), ch / std::max(1.0f, s.height), 1.0f});
            total += s.width * s.height * k * k;
        }
        if (total > bestArea) bestArea = total, bestCols = cols;
    }
    const int cols = bestCols, rows = (n + cols - 1) / cols;
    const float cw = (W - gap * (cols - 1)) / cols, ch = std::max(10.0f, (H - gap * (rows - 1)) / rows - labelH);
    // Rows as tall as their tallest window, the block centred on the screen.
    std::vector<float> rowH(rows, 0);
    std::vector<D2D1_SIZE_F> fit(n);
    for (int i = 0; i < n; ++i) {
        const float k = std::min({cw / std::max(1.0f, sizes[i].width), ch / std::max(1.0f, sizes[i].height), 1.0f});
        fit[i] = D2D1::SizeF(sizes[i].width * k, sizes[i].height * k);
        rowH[i / cols] = std::max(rowH[i / cols], fit[i].height);
    }
    float total = gap * (rows - 1);
    for (float h : rowH) total += h + labelH;
    float y = area.top + std::max(0.0f, (H - total) / 2);
    for (int r = 0; r < rows; ++r) {
        const int first = r * cols, last = std::min(n, first + cols);
        float rowW = gap * (last - first - 1);
        for (int i = first; i < last; ++i) rowW += std::max(fit[i].width, cw * 0.0f);
        // Each window keeps its own width; the row is centred.
        float x = area.left + (W - rowW) / 2;
        for (int i = first; i < last; ++i) {
            const float top = y + (rowH[r] - fit[i].height) / 2;
            out[i] = D2D1::RectF(x, top, x + fit[i].width, top + fit[i].height);
            x += fit[i].width + gap;
        }
        y += rowH[r] + labelH + gap;
    }
    return out;
}

bool MissionControl::Create() {
    return CreateWindowFor(L"MacClone.Mission", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone Mission Control");
}

void MissionControl::Toggle() {
    if (open_) Close();
    else Open();
}

void MissionControl::Open(const std::vector<HWND>* only) {
    if (open_) return;
    ReleaseThumbs();
    wins_.clear();
    const RECT m = App::Get().MonitorRect();
    SetBounds(m.left, m.top, m.right - m.left, m.bottom - m.top);
    UpdateScale();
    const float s = scale_;
    std::vector<HWND> list;
    if (only) list = *only;
    else
        for (const auto& w : apps::EnumAppWindows()) list.push_back(w.hwnd);
    for (HWND h : list) {
        if (!IsWindow(h) || IsIconic(h) || !IsWindowVisible(h)) continue; // minimized windows wait in the dock, as on the Mac
        RECT wr = {}, ext = {};
        GetWindowRect(h, &wr);
        if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext)))) ext = wr;
        RECT on = {};
        if (!IntersectRect(&on, &ext, &m)) continue; // another screen
        Win w;
        w.h = h;
        wchar_t title[256] = {};
        GetWindowTextW(h, title, 256);
        w.title = title;
        w.from = D2D1::RectF((ext.left - m.left) / s, (ext.top - m.top) / s, (ext.right - m.left) / s, (ext.bottom - m.top) / s);
        // The picture includes the invisible resize borders; show only the window itself.
        w.source = RECT{ext.left - wr.left, ext.top - wr.top, ext.right - wr.left, ext.bottom - wr.top};
        if (!only) {
            const AppWindow d = apps::DescribeWindow(h);
            w.key = d.key;
            if (Dock* dock = App::Get().DockPtr()) w.iconPx = dock->IconForKey(d.key);
        }
        wins_.push_back(std::move(w));
        if (wins_.size() >= 40) break;
    }
    Layout();
    open_ = true;
    finishing_ = false;
    front_ = nullptr;
    sel_ = -1;
    SetSpring(kSpringKey, 0.0f);
    Show(true, true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    // Live pictures of each window, drawn by Windows over this window.
    for (auto& w : wins_) {
        if (FAILED(DwmRegisterThumbnail(hwnd_, w.h, &w.thumb))) w.thumb = nullptr;
    }
    Repaint();
}

void MissionControl::Layout() {
    const float W = Dw(), H = Dh();
    const float top = App::Get().MenuBarHeight() / scale_ + 36;
    float bottom = 40;
    if (Dock* d = App::Get().DockPtr()) bottom += d->ReservedHeight() / scale_;
    std::vector<D2D1_SIZE_F> sizes;
    for (const auto& w : wins_) sizes.push_back(D2D1::SizeF(w.from.right - w.from.left, w.from.bottom - w.from.top));
    const auto slots = MissionGrid(sizes, D2D1::RectF(60, top, W - 60, H - bottom), 34, 44);
    for (size_t i = 0; i < wins_.size(); ++i) wins_[i].slot = slots[i];
}

void MissionControl::Close(HWND front) {
    if (!open_) return;
    open_ = false;
    front_ = front;
    // The chosen window lands last, on top of the others.
    if (front)
        for (size_t i = 0; i < wins_.size(); ++i)
            if (wins_[i].h == front) std::rotate(wins_.begin() + i, wins_.begin() + i + 1, wins_.end());
    Repaint();
}

void MissionControl::Finish() {
    if (open_ || finishing_) return;
    finishing_ = true;
    HWND f = front_;
    if (f && IsWindow(f)) {
        if (IsIconic(f)) ShowWindow(f, SW_RESTORE);
        SetForegroundWindow(f);
    }
    ReleaseThumbs();
    Show(false);
}

void MissionControl::OnHidden() {
    ReleaseThumbs();
    open_ = false;
}

void MissionControl::ReleaseThumbs() {
    for (auto& w : wins_)
        if (w.thumb) {
            DwmUnregisterThumbnail(w.thumb);
            w.thumb = nullptr;
        }
}

void MissionControl::DropCaches() {
    cache_ = glass::Cache();
    for (auto& w : wins_) w.icon.Reset();
}

void MissionControl::OnClick(int id) {
    if (!open_) return;
    if (id >= kWin0 && id < kWin0 + static_cast<int>(wins_.size())) Close(wins_[id - kWin0].h);
    else Close();
}

bool MissionControl::OnKey(WPARAM vk) {
    if (!open_) return false;
    const int n = static_cast<int>(wins_.size());
    switch (vk) {
    case VK_ESCAPE: Close(); return true;
    case VK_RETURN:
    case VK_SPACE:
        Close(sel_ >= 0 && sel_ < n ? wins_[sel_].h : nullptr);
        return true;
    case VK_RIGHT:
    case VK_DOWN:
    case VK_TAB:
        if (n) sel_ = (sel_ + 1) % n;
        Repaint();
        return true;
    case VK_LEFT:
    case VK_UP:
        if (n) sel_ = (sel_ + n - 1) % n;
        Repaint();
        return true;
    }
    return false;
}

void MissionControl::DrawUI(ID2D1DeviceContext* dc) {
    const bool reduce = App::Get().Cfg().reduceMotion;
    const float p = Spring(kSpringKey, open_ ? 1.0f : 0.0f, reduce ? 40.0f : 15.0f, open_ ? 0.82f : 1.0f);
    if (!open_ && p < 0.015f) {
        PostMessageW(hwnd_, kMsgFinish, 0, 0);
    }
    const float W = Dw(), H = Dh();
    const float a = mc::Clamp(p, 0, 1);
    // The desktop blurs and darkens behind the windows.
    dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), a),
                  nullptr);
    DrawGlass(dc, cache_, D2D1::RectF(0, 0, W, H), 0, false, 0.05f);
    dc->FillRectangle(D2D1::RectF(0, 0, W, H), Gfx::Get().Brush(Rgba(0, 0, 0, Th().dark ? 0.32f : 0.22f)));
    HitArea(kBack, D2D1::RectF(0, 0, W, H));
    dc->PopLayer();

    const auto& th = Th();
    for (size_t i = 0; i < wins_.size(); ++i) {
        Win& w = wins_[i];
        const int id = kWin0 + static_cast<int>(i);
        D2D1_RECT_F r = Lerp(w.from, w.slot, p);
        const bool hot = open_ && p > 0.6f && (HitArea(id, r) || static_cast<int>(i) == sel_);
        const float hov = Anim(1000 + static_cast<int>(i), hot ? 1.0f : 0.0f, 20.0f);
        if (hov > 0.01f) {
            const float g = 2.5f * hov;
            r = Inset(r, -g, -g);
            // A ring in the accent colour around the picture.
            StrokeRR(dc, Inset(r, -3.5f, -3.5f), 11, Alpha(th.accent, 0.95f * hov), 3.0f);
        }
        if (!w.thumb) {
            // No live picture (Windows refused one): a card with the app's icon and the title.
            FillRR(dc, r, 10, Rgba(255, 255, 255, (th.dark ? 0.14f : 0.55f) * std::max(a, 0.3f)));
            StrokeRR(dc, r, 10, Rgba(255, 255, 255, 0.25f * a));
        }
        // The app's icon under the window, and its title while the pointer is on it.
        if (!w.iconPx.Empty()) {
            if (!w.icon || w.iconGen != Gfx::Get().Generation()) {
                w.icon = Gfx::Get().MakeBitmap(w.iconPx);
                w.iconGen = Gfx::Get().Generation();
            }
            const float isz = w.thumb ? 34.0f : std::min(64.0f, (r.bottom - r.top) * 0.45f);
            const float cx = (r.left + r.right) / 2;
            const float iy = w.thumb ? r.bottom + 6 : (r.top + r.bottom) / 2 - isz / 2 - 8;
            if (w.icon) dc->DrawBitmap(w.icon.Get(), D2D1::RectF(cx - isz / 2, iy, cx + isz / 2, iy + isz), a,
                                       D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        const std::wstring label = w.title.empty() ? L"" : w.title;
        if (!label.empty() && (hov > 0.01f || !w.thumb)) {
            const float px = 12.5f;
            const D2D1_SIZE_F sz = Measure(label, px, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            const float lw = std::min(sz.width + 20, std::max(120.0f, r.right - r.left));
            const float cx = (r.left + r.right) / 2;
            const float ly = w.thumb ? r.bottom + 8 : (r.top + r.bottom) / 2 + 34;
            const D2D1_RECT_F pill = D2D1::RectF(cx - lw / 2, ly, cx + lw / 2, ly + 24);
            const float la = w.thumb ? hov * a : a;
            FillRR(dc, pill, 12, Rgba(30, 30, 34, 0.78f * la));
            Text(dc, label, Inset(pill, 10, 0), px, Rgba(255, 255, 255, la), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }
        if (w.thumb) {
            DWM_THUMBNAIL_PROPERTIES tp = {};
            tp.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            tp.fVisible = TRUE;
            tp.opacity = 255;
            tp.fSourceClientAreaOnly = FALSE;
            tp.rcSource = w.source;
            tp.rcDestination = RECT{static_cast<LONG>(std::lround(r.left * scale_)), static_cast<LONG>(std::lround(r.top * scale_)),
                                    static_cast<LONG>(std::lround(r.right * scale_)), static_cast<LONG>(std::lround(r.bottom * scale_))};
            DwmUpdateThumbnailProperties(w.thumb, &tp);
        }
    }
}

LRESULT MissionControl::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == kMsgFinish) {
        Finish();
        return 0;
    }
    return ImmSurface::HandleMore(m, w, l);
}
