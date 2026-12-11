#include "picker.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace capture {

IconPixels Grab(const RECT& r) {
    IconPixels out;
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return out;
    HDC screen = GetDC(nullptr);
    if (!screen) return out;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = mem ? CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        if (BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            out.w = w;
            out.h = h;
            out.px.assign(static_cast<uint8_t*>(bits), static_cast<uint8_t*>(bits) + static_cast<size_t>(w) * h * 4);
            for (size_t i = 3; i < out.px.size(); i += 4) out.px[i] = 255;
        }
        SelectObject(mem, old);
    }
    if (dib) DeleteObject(dib);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

IconPixels Crop(const IconPixels& img, RECT r) {
    IconPixels out;
    if (img.Empty()) return out;
    r.left = std::max<LONG>(0, r.left);
    r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(img.w, r.right);
    r.bottom = std::min<LONG>(img.h, r.bottom);
    if (r.right <= r.left || r.bottom <= r.top) return out;
    out.w = r.right - r.left;
    out.h = r.bottom - r.top;
    out.px.resize(static_cast<size_t>(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y)
        memcpy(&out.px[static_cast<size_t>(y) * out.w * 4], &img.px[(static_cast<size_t>(r.top + y) * img.w + r.left) * 4],
               static_cast<size_t>(out.w) * 4);
    return out;
}

RECT Span(POINT a, POINT b) {
    return RECT{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}

} // namespace capture

bool ScreenPicker::Create() {
    if (!CreateWindowFor(L"MacClone.Picker", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone Picker")) return false;
    SetCloseOnDeactivate(true);
    return true;
}

void ScreenPicker::Start(Mode mode, const std::wstring& hint, Done done) {
    if (open_) return;
    POINT cur = {};
    GetCursorPos(&cur);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    IconPixels shot = capture::Grab(mi.rcMonitor);
    if (shot.Empty()) {
        if (done) done(Pick{});
        return;
    }
    Open(std::move(shot), mi.rcMonitor, mode, hint, std::move(done), true);
}

void ScreenPicker::StartForTest(IconPixels shot, const RECT& monitor, Mode mode, const std::wstring& hint, Done done) {
    Open(std::move(shot), monitor, mode, hint, std::move(done), false);
}

void ScreenPicker::Open(IconPixels shot, const RECT& monitor, Mode mode, const std::wstring& hint, Done done, bool activate) {
    shot_ = std::move(shot);
    monitor_ = monitor;
    mode_ = mode;
    hint_ = hint;
    done_ = std::move(done);
    selecting_ = false;
    bmp_.Reset();
    open_ = true;
    SetBounds(monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top);
    UpdateScale();
    POINT cur = {};
    GetCursorPos(&cur);
    hx_ = (cur.x - monitor.left) / scale_;
    hy_ = (cur.y - monitor.top) / scale_;
    Show(true, activate);
    // Above the menu bar and the dock too, which are also always on top.
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (activate) {
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
    }
    Repaint();
}

POINT ScreenPicker::ToPixel(float x, float y) const {
    // The picture covers the window exactly, one picture pixel per window pixel.
    return POINT{static_cast<LONG>(std::lround(x * scale_)), static_cast<LONG>(std::lround(y * scale_))};
}

void ScreenPicker::Finish(bool ok) {
    if (!open_) return;
    open_ = false;
    Pick p;
    if (ok) {
        if (mode_ == Mode::Region) {
            RECT r = capture::Span(ToPixel(ax_, ay_), ToPixel(bx_, by_));
            p.img = capture::Crop(shot_, r);
            p.ok = !p.img.Empty() && p.img.w >= 4 && p.img.h >= 4;
            p.screen = RECT{r.left + monitor_.left, r.top + monitor_.top, r.right + monitor_.left, r.bottom + monitor_.top};
        } else {
            POINT px = ToPixel(bx_, by_);
            if (px.x >= 0 && px.y >= 0 && px.x < shot_.w && px.y < shot_.h) {
                const uint8_t* q = &shot_.px[(static_cast<size_t>(px.y) * shot_.w + px.x) * 4];
                p.color = RGB(q[2], q[1], q[0]);
                p.screen = RECT{px.x + monitor_.left, px.y + monitor_.top, px.x + monitor_.left + 1, px.y + monitor_.top + 1};
                p.ok = true;
            }
        }
    }
    Done done = std::move(done_);
    done_ = nullptr;
    Show(false);
    shot_ = IconPixels();
    bmp_.Reset();
    if (done) done(p);
}

void ScreenPicker::Cancel() { Finish(false); }

void ScreenPicker::OnHidden() {
    if (open_) Cancel();
}

void ScreenPicker::DropCaches() {
    bmp_.Reset();
}

// The canvas is one big button: pressing it starts a drag, moving draws the rectangle, letting go
// picks. Frames are drawn only when the mouse moves, so a held, still mouse costs nothing.
void ScreenPicker::OnMouseMove() {
    if (!open_) return;
    if (PressId() == kCanvas) {
        if (!selecting_) {
            selecting_ = true;
            ax_ = hx_;
            ay_ = hy_;
        }
        bx_ = MouseX();
        by_ = MouseY();
    } else {
        selecting_ = false; // let go outside the window
        hx_ = MouseX();
        hy_ = MouseY();
    }
    Repaint();
}

void ScreenPicker::OnClick(int id) {
    if (id != kCanvas || !open_) return;
    bx_ = MouseX();
    by_ = MouseY();
    if (mode_ == Mode::Color) {
        Finish(true);
        return;
    }
    if (!selecting_) return; // a click without a drag leaves the picker open, as on the Mac
    selecting_ = false;
    if (std::fabs(bx_ - ax_) * scale_ >= 4 && std::fabs(by_ - ay_) * scale_ >= 4) Finish(true);
    else Repaint();
}

void ScreenPicker::DragForTest(POINT a, POINT b) {
    ax_ = a.x / scale_;
    ay_ = a.y / scale_;
    bx_ = b.x / scale_;
    by_ = b.y / scale_;
    Finish(true);
}

void ScreenPicker::PointForTest(POINT p) {
    bx_ = p.x / scale_;
    by_ = p.y / scale_;
    if (mode_ == Mode::Color) Finish(true);
}

void ScreenPicker::ShowDragForTest(POINT a, POINT b) {
    selecting_ = true;
    ax_ = a.x / scale_;
    ay_ = a.y / scale_;
    bx_ = b.x / scale_;
    by_ = b.y / scale_;
    Repaint();
}

void ScreenPicker::OnRightClick(int /*id*/) { Cancel(); }

bool ScreenPicker::OnKey(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        Cancel();
        return true;
    }
    if (vk == VK_RETURN && mode_ == Mode::Color) {
        bx_ = MouseX();
        by_ = MouseY();
        Finish(true);
        return true;
    }
    return false;
}

void ScreenPicker::DrawUI(ID2D1DeviceContext* dc) {
    const float W = Dw(), H = Dh();
    HitArea(kCanvas, D2D1::RectF(0, 0, W, H));
    if (!shot_.Empty() && (!bmp_ || bmpGen_ != Gfx::Get().Generation())) {
        bmp_ = Gfx::Get().MakeBitmap(shot_);
        bmpGen_ = Gfx::Get().Generation();
    }
    const D2D1_RECT_F all = D2D1::RectF(0, 0, W, H);
    if (bmp_) dc->DrawBitmap(bmp_.Get(), &all, 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr);
    else FillRR(dc, all, 0, Rgba(0, 0, 0, 1));
    const D2D1_COLOR_F dim = Rgba(0, 0, 0, 0.38f), white = Rgba(255, 255, 255, 1);

    if (mode_ == Mode::Region && selecting_) {
        const float l = std::min(ax_, bx_), r = std::max(ax_, bx_), t = std::min(ay_, by_), b = std::max(ay_, by_);
        // Everything but the chosen area is dimmed, so the area reads as lifted.
        FillRR(dc, D2D1::RectF(0, 0, W, t), 0, dim);
        FillRR(dc, D2D1::RectF(0, b, W, H), 0, dim);
        FillRR(dc, D2D1::RectF(0, t, l, b), 0, dim);
        FillRR(dc, D2D1::RectF(r, t, W, b), 0, dim);
        StrokeRR(dc, D2D1::RectF(l, t, r, b), 0, white, 1.0f);
        const int pw = static_cast<int>(std::lround((r - l) * scale_)), ph = static_cast<int>(std::lround((b - t) * scale_));
        const std::wstring size = std::to_wstring(pw) + L" × " + std::to_wstring(ph);
        const float sw = Measure(size, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM).width + 16;
        float sy = b + 8;
        if (sy + 22 > H) sy = t - 30;
        const D2D1_RECT_F sr = D2D1::RectF(std::min(r - sw, W - sw - 4), sy, std::min(r, W - 4), sy + 22);
        FillRR(dc, sr, 6, Rgba(20, 20, 22, 0.78f));
        Text(dc, size, sr, 11.5f, white, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    } else {
        FillRR(dc, all, 0, Rgba(0, 0, 0, 0.18f));
    }

    if (mode_ == Mode::Color && MouseInside() && !shot_.Empty()) {
        // A loupe: the pixels around the pointer, enlarged, with the one under it framed.
        const POINT c = ToPixel(MouseX(), MouseY());
        const int n = 11;
        const float cell = 10.0f, side = n * cell;
        float lx = MouseX() + 22, ly = MouseY() + 22;
        if (lx + side > W) lx = MouseX() - 22 - side;
        if (ly + side + 30 > H) ly = MouseY() - 22 - side - 30;
        const D2D1_RECT_F box = D2D1::RectF(lx, ly, lx + side, ly + side);
        FillRR(dc, Inset(box, -3, -3), side / 2 + 3, Rgba(255, 255, 255, 0.9f));
        dc->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_ALIASED);
        COLORREF under = 0;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const int x = std::clamp<int>(c.x + i - n / 2, 0, shot_.w - 1), y = std::clamp<int>(c.y + j - n / 2, 0, shot_.h - 1);
                const uint8_t* q = &shot_.px[(static_cast<size_t>(y) * shot_.w + x) * 4];
                if (i == n / 2 && j == n / 2) under = RGB(q[2], q[1], q[0]);
                FillRR(dc, D2D1::RectF(lx + i * cell, ly + j * cell, lx + (i + 1) * cell, ly + (j + 1) * cell), 0, Rgba(q[2], q[1], q[0]));
            }
        dc->PopAxisAlignedClip();
        const float mid = lx + (n / 2) * cell, midY = ly + (n / 2) * cell;
        StrokeRR(dc, D2D1::RectF(mid, midY, mid + cell, midY + cell), 0, white, 1.5f);
        StrokeRR(dc, D2D1::RectF(mid - 1, midY - 1, mid + cell + 1, midY + cell + 1), 0, Rgba(0, 0, 0, 0.6f), 1.0f);
        wchar_t hex[16];
        swprintf(hex, 16, L"#%02X%02X%02X", GetRValue(under), GetGValue(under), GetBValue(under));
        const D2D1_RECT_F tr = D2D1::RectF(lx + 8, ly + side + 8, lx + side - 8, ly + side + 30);
        FillRR(dc, tr, 8, Rgba(20, 20, 22, 0.82f));
        Text(dc, hex, tr, 12.0f, white, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }

    if (!hint_.empty() && !selecting_) {
        const float hw = Measure(hint_, 13.0f, DWRITE_FONT_WEIGHT_MEDIUM).width + 36;
        const D2D1_RECT_F hr = D2D1::RectF((W - hw) / 2, 54, (W + hw) / 2, 90);
        FillRR(dc, hr, 18, Rgba(28, 28, 30, 0.82f));
        StrokeRR(dc, hr, 18, Rgba(255, 255, 255, 0.16f), 1.0f);
        Text(dc, hint_, hr, 13.0f, white, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    }
}
