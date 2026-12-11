#include "markup.h"

#include "app.h"
#include "clip.h"
#include "quicklook.h"
#include "shot.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace markup {

void Blur(IconPixels& img, RECT r) {
    r.left = std::max<LONG>(0, r.left);
    r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(img.w, r.right);
    r.bottom = std::min<LONG>(img.h, r.bottom);
    if (img.Empty() || r.right <= r.left || r.bottom <= r.top) return;
    const int w = r.right - r.left, h = r.bottom - r.top;
    // Blocks big enough that no letter survives, small enough to keep the area's look.
    const int block = std::clamp(std::min(w, h) / 3, 6, std::max(6, std::min(img.w, img.h) / 40));
    auto at = [&](int x, int y) { return &img.px[(static_cast<size_t>(y) * img.w + x) * 4]; };
    // 1. Mosaic: each block takes its average color.
    for (int by = r.top; by < r.bottom; by += block)
        for (int bx = r.left; bx < r.right; bx += block) {
            const int ex = std::min<int>(bx + block, r.right), ey = std::min<int>(by + block, r.bottom);
            uint64_t s[3] = {0, 0, 0};
            const int n = (ex - bx) * (ey - by);
            for (int y = by; y < ey; ++y)
                for (int x = bx; x < ex; ++x)
                    for (int c = 0; c < 3; ++c) s[c] += at(x, y)[c];
            for (int y = by; y < ey; ++y)
                for (int x = bx; x < ex; ++x)
                    for (int c = 0; c < 3; ++c) at(x, y)[c] = static_cast<uint8_t>(s[c] / n);
        }
    // 2. Soften the block edges with two box blurs (rows, then columns), inside the area only.
    const int rad = std::max(2, block / 2);
    std::vector<int> line;
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = r.top; y < r.bottom; ++y)
            for (int c = 0; c < 3; ++c) {
                line.assign(static_cast<size_t>(w), 0);
                for (int x = 0; x < w; ++x) line[static_cast<size_t>(x)] = at(r.left + x, y)[c];
                for (int x = 0; x < w; ++x) {
                    int sum = 0, cnt = 0;
                    for (int k = std::max(0, x - rad); k <= std::min(w - 1, x + rad); ++k) sum += line[static_cast<size_t>(k)], ++cnt;
                    at(r.left + x, y)[c] = static_cast<uint8_t>(sum / cnt);
                }
            }
        for (int x = r.left; x < r.right; ++x)
            for (int c = 0; c < 3; ++c) {
                line.assign(static_cast<size_t>(h), 0);
                for (int y = 0; y < h; ++y) line[static_cast<size_t>(y)] = at(x, r.top + y)[c];
                for (int y = 0; y < h; ++y) {
                    int sum = 0, cnt = 0;
                    for (int k = std::max(0, y - rad); k <= std::min(h - 1, y + rad); ++k) sum += line[static_cast<size_t>(k)], ++cnt;
                    at(x, r.top + y)[c] = static_cast<uint8_t>(sum / cnt);
                }
            }
    }
}

std::wstring SavePath(const std::wstring& original) {
    const size_t dot = original.find_last_of(L'.');
    const size_t slash = original.find_last_of(L"\\/");
    std::wstring ext = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) ? original.substr(dot) : L"";
    for (auto& c : ext) c = static_cast<wchar_t>(towlower(c));
    if (ext == L".png") return original;
    const std::wstring stem = ext.empty() ? original : original.substr(0, dot);
    return stem + L".png";
}

} // namespace markup

namespace {
const float kM = 30, kBar = 48;
}

bool Markup::Create() {
    return CreateWindowFor(L"MacClone.Markup", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone Markup");
}

bool Markup::Open(const std::wstring& path) {
    ql::Preview p;
    if (!ql::Load(path, 16384, p) || p.px.Empty()) return false;
    path_ = path;
    img_ = std::move(p.px);
    Present();
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    return true;
}

bool Markup::OpenForTest(const std::wstring& path, IconPixels img) {
    if (img.Empty()) return false;
    path_ = path;
    img_ = std::move(img);
    Present();
    return true;
}

void Markup::Present() {
    undo_.clear();
    viewDirty_ = true;
    bmp_.Reset();
    selecting_ = false;
    copiedAt_ = -100;
    Place();
    Show(true, true);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateOpen(reduce ? 1.0f : 0.92f, Dw() * scale_ / 2, Dh() * scale_ / 2, reduce ? 0.12f : 0.24f);
    Repaint();
}

void Markup::Place() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const float W = (mon.right - mon.left) / scale_, H = (mon.bottom - mon.top) / scale_;
    const float maxW = W * 0.8f - 2 * kM, maxH = H * 0.84f - kBar - 2 * kM;
    // One picture pixel to one screen pixel at most, so a screenshot shows sharp; big ones shrink.
    const float iw = img_.w / scale_, ih = img_.h / scale_;
    // A tall picture (a scrolling screenshot) keeps a readable width and scrolls instead.
    float k = std::min({1.0f, maxW / iw, maxH / ih});
    if (ih / iw > 2.5f) k = std::min({1.0f, maxW / iw, std::max(maxH / ih, 520.0f / iw)});
    iw_ = iw * k;
    ih_ = ih * k;
    viewH_ = std::min(ih_, maxH);
    scroll_ = 0;
    pw_ = std::max(460.0f, iw_);
    ph_ = viewH_ + kBar;
    const int w = static_cast<int>(std::ceil((pw_ + 2 * kM) * scale_)), h = static_cast<int>(std::ceil((ph_ + 2 * kM) * scale_));
    SetBounds(mon.left + ((mon.right - mon.left) - w) / 2, mon.top + ((mon.bottom - mon.top) - h) / 2, w, h);
    UpdateScale();
}

D2D1_RECT_F Markup::PicRect() const {
    const float l = kM + (pw_ - iw_) / 2, t = kM + kBar;
    return D2D1::RectF(l, t, l + iw_, t + viewH_);
}

void Markup::Close() {
    if (!IsOpen()) return;
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateClose(reduce ? 1.0f : 0.94f, reduce ? 0.1f : 0.16f);
}

void Markup::OnHidden() {
    // A big picture isn't kept once the window is gone.
    img_ = IconPixels();
    view_ = IconPixels();
    undo_.clear();
    bmp_.Reset();
}

void Markup::DropCaches() {
    cache_ = glass::Cache();
    bmp_.Reset();
}

void Markup::Apply(RECT r) {
    if (img_.Empty()) return;
    undo_.push_back(img_);
    if (undo_.size() > 10) undo_.erase(undo_.begin());
    markup::Blur(img_, r);
    viewDirty_ = true;
    Repaint();
}

void Markup::Undo() {
    if (undo_.empty()) return;
    img_ = std::move(undo_.back());
    undo_.pop_back();
    viewDirty_ = true;
    Repaint();
}

bool Markup::Copy() {
    clip::Item it;
    it.kind = clip::Item::Image;
    if (!clip::EncodePng(img_, it.png)) return false;
    return clip::Write(hwnd_, it);
}

bool Markup::Save() {
    if (path_.empty()) return false;
    const std::wstring to = markup::SavePath(path_);
    shot::MarkOwn(to);
    if (!shot::SavePng(img_, to)) {
        mc::Log(L"Markup: couldn't save %s", to.c_str());
        return false;
    }
    mc::Log(L"Markup: saved %s", to.c_str());
    return true;
}

void Markup::OnClick(int id) {
    switch (id) {
    case kIdClose: Close(); break;
    case kIdUndo: Undo(); break;
    case kIdCopy:
        if (Copy()) copiedAt_ = mc::Now();
        else App::Get().Toast(L"Markup", mc::T(L"Clipboard sedang dipakai app lain. Coba lagi.", L"Another app is holding the clipboard. Try again."));
        Repaint();
        break;
    case kIdDone:
        if (undo_.empty()) {
            Close(); // nothing changed: nothing to save
            break;
        }
        if (Save()) Close();
        else App::Get().Toast(L"Markup", mc::T(L"Gagal menyimpan gambarnya.", L"Couldn't save the picture."));
        break;
    case kIdCanvas: {
        if (!selecting_) break;
        selecting_ = false;
        bx_ = MouseX();
        by_ = MouseY();
        const D2D1_RECT_F pic = PicRect();
        const float sx = img_.w / iw_, sy = img_.h / ih_;
        const float l = std::max(pic.left, std::min(ax_, bx_)), r = std::min(pic.right, std::max(ax_, bx_));
        const float t = std::max(pic.top, std::min(ay_, by_)), b = std::min(pic.bottom, std::max(ay_, by_));
        if ((r - l) * scale_ >= 4 && (b - t) * scale_ >= 4)
            Apply(RECT{static_cast<LONG>((l - pic.left) * sx), static_cast<LONG>((t - pic.top + scroll_) * sy),
                       static_cast<LONG>(std::ceil((r - pic.left) * sx)), static_cast<LONG>(std::ceil((b - pic.top + scroll_) * sy))});
        Repaint();
        break;
    }
    }
}

void Markup::OnMouseMove() {
    if (PressId() == kIdCanvas) {
        if (!selecting_) {
            selecting_ = true;
            ax_ = hx_;
            ay_ = hy_;
        }
        bx_ = MouseX();
        by_ = MouseY();
        Repaint();
    } else {
        selecting_ = false;
        hx_ = MouseX();
        hy_ = MouseY();
    }
}

void Markup::ShowDragForTest(float ax, float ay, float bx, float by) {
    const D2D1_RECT_F pic = PicRect();
    selecting_ = true;
    ax_ = pic.left + ax;
    ay_ = pic.top + ay;
    bx_ = pic.left + bx;
    by_ = pic.top + by;
    Repaint();
}

void Markup::OnWheel(float notches) {
    const float maxScroll = std::max(0.0f, ih_ - viewH_);
    if (maxScroll <= 0) return;
    scroll_ = std::clamp(scroll_ - notches * 90.0f, 0.0f, maxScroll);
    selecting_ = false;
    Repaint();
}

bool Markup::OnKey(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        Undo();
        return true;
    }
    if (vk == 'C' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        OnClick(kIdCopy);
        return true;
    }
    if (vk == VK_RETURN) {
        OnClick(kIdDone);
        return true;
    }
    return false;
}

HCURSOR Markup::Cursor() {
    return LoadCursorW(nullptr, Contains(PicRect(), MouseX(), MouseY()) ? IDC_CROSS : IDC_ARROW);
}

void Markup::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F panel = D2D1::RectF(kM, kM, kM + pw_, kM + ph_);
    DrawGlass(dc, cache_, panel, 14, true, 0.08f);

    // The bar: close, a line on what to do, then Undo, Copy and Done.
    const D2D1_RECT_F bar = D2D1::RectF(panel.left, panel.top, panel.right, panel.top + kBar);
    const D2D1_RECT_F xr = D2D1::RectF(bar.left + 12, bar.top + 13, bar.left + 34, bar.top + 35);
    const bool xh = HitArea(kIdClose, xr);
    FillCircle(dc, (xr.left + xr.right) / 2, (xr.top + xr.bottom) / 2, 11, Alpha(th.text, xh ? 0.18f : 0.08f));
    GClose(dc, Inset(xr, 6, 6), th.text2);

    float right = bar.right - 12;
    auto pill = [&](int id, const std::wstring& label, bool primary, bool enabled) {
        const float lw = Measure(label, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM).width + 26;
        const D2D1_RECT_F br = D2D1::RectF(right - lw, bar.top + 11, right, bar.top + 37);
        const bool h = enabled && HitArea(id, br);
        FillRR(dc, br, 13, primary ? (h ? Alpha(th.accent, 0.85f) : th.accent) : Alpha(th.text, h ? 0.16f : 0.09f));
        Text(dc, label, br, 12.5f, primary ? th.onAccent : (enabled ? th.text : th.text3), kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
        right = br.left - 8;
    };
    pill(kIdDone, mc::T(L"Selesai", L"Done"), true, true);
    const bool copied = mc::Now() - copiedAt_ < 1.8;
    pill(kIdCopy, copied ? mc::T(L"Tersalin", L"Copied") : mc::T(L"Salin", L"Copy"), false, true);
    // Undo, as a round button with its arrow.
    const D2D1_RECT_F ur = D2D1::RectF(right - 26, bar.top + 11, right, bar.top + 37);
    const bool canUndo = !undo_.empty();
    const bool uh = canUndo && HitArea(kIdUndo, ur);
    FillCircle(dc, (ur.left + ur.right) / 2, (ur.top + ur.bottom) / 2, 13, Alpha(th.text, uh ? 0.16f : 0.09f));
    GUndo(dc, Inset(ur, 5, 5), canUndo ? th.text : th.text3);
    right = ur.left - 10;
    const float textL = xr.right + 14;
    if (right > textL + 40) {
        Text(dc, mc::T(L"Tarik kotak di atas yang mau diburamkan", L"Drag over anything you want to blur"),
             D2D1::RectF(textL, bar.top, right, bar.bottom), 13.0f, th.text2, kLeft, DWRITE_FONT_WEIGHT_MEDIUM);
    }

    // The picture.
    if (viewDirty_) {
        // A copy small enough for the screen's graphics (very tall scrolling shots included).
        // Never more pixels than the screen shows, and never past what graphics cards take.
        const float t = std::min({1.0f, iw_ * scale_ / std::max(1, img_.w), 16000.0f / std::max(1, img_.h)});
        view_ = t < 0.999f ? clip::Shrink(img_, static_cast<int>(std::ceil(std::max(img_.w, img_.h) * t))) : img_;
        viewDirty_ = false;
        bmp_.Reset();
    }
    if (!view_.Empty() && (!bmp_ || bmpGen_ != Gfx::Get().Generation())) {
        bmp_ = Gfx::Get().MakeBitmap(view_);
        bmpGen_ = Gfx::Get().Generation();
    }
    const D2D1_RECT_F pic = PicRect();
    HitArea(kIdCanvas, pic);
    if (bmp_) {
        dc->PushAxisAlignedClip(pic, D2D1_ANTIALIAS_MODE_ALIASED);
        const D2D1_RECT_F whole = D2D1::RectF(pic.left, pic.top - scroll_, pic.right, pic.top - scroll_ + ih_);
        dc->DrawBitmap(bmp_.Get(), &whole, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        dc->PopAxisAlignedClip();
        if (ih_ > viewH_ + 1) {
            // A thin scroll bar, so it's clear there's more below.
            const float frac = viewH_ / ih_, top = pic.top + (scroll_ / ih_) * viewH_;
            FillRR(dc, D2D1::RectF(pic.right - 6, top + 2, pic.right - 2, top + frac * viewH_ - 2), 2, Alpha(th.text, 0.35f));
        }
    }
    StrokeRR(dc, Inset(pic, -0.5f, -0.5f), 0, Alpha(th.text, 0.12f), 1.0f);

    if (selecting_) {
        const float l = std::max(pic.left, std::min(ax_, bx_)), r = std::min(pic.right, std::max(ax_, bx_));
        const float t = std::max(pic.top, std::min(ay_, by_)), b = std::min(pic.bottom, std::max(ay_, by_));
        if (r > l && b > t) {
            const D2D1_RECT_F sr = D2D1::RectF(l, t, r, b);
            FillRR(dc, sr, 3, Alpha(th.accent, 0.22f));
            StrokeRR(dc, sr, 3, th.accent, 1.5f);
        }
    }
}
