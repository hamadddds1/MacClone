#include "devicehud.h"
#include "app.h"
#include "sysinfo.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace {
const float kW = 300, kH = 76, kM = 26;
const UINT_PTR kTimerLeave = 1;
const int kIdCard = 1;
const int kAnimIcon = 1, kAnimBadge = 2, kAnimBattery = 3;
const double kStay = 3.4;
D2D1_COLOR_F Green() { return Rgba(52, 199, 89); }
} // namespace

bool DeviceHud::Create() {
    return CreateWindowFor(L"MacClone.Device", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                           L"MacClone Device");
}

void DeviceHud::Place() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const int w = static_cast<int>((kW + 2 * kM) * scale_), h = static_cast<int>((kH + 2 * kM) * scale_);
    const int x = mon.right - w + static_cast<int>(10 * scale_);
    const int y = mon.top + App::Get().MenuBarHeight() + static_cast<int>(2 * scale_) - static_cast<int>(kM * scale_) + 8;
    SetBounds(x, y, w, h);
    UpdateScale();
    const int m = static_cast<int>((kM - 8) * scale_);
    SetHitRects({RECT{m, m, static_cast<LONG>((kM + kW) * scale_), static_cast<LONG>((kM + kH) * scale_)}});
    UseGlassRegion();
}

void DeviceHud::Present(const bt::Change& c) {
    cur_ = c;
    ++shown_;
    since_ = mc::Now();
    SetSpring(kAnimIcon, 0.55f);
    SetSpring(kAnimBadge, 0.0f);
    SetSpring(kAnimBattery, 0.0f);
    if (!IsOpen()) {
        Place();
        Show(true, false);
        const bool reduce = App::Get().Cfg().reduceMotion;
        AnimateSlideIn(reduce ? 0.0f : (kW + kM) * scale_, 0.0f, reduce ? 0.2f : 0.42f, true);
    }
    SetTimer(hwnd_, kTimerLeave, static_cast<UINT>(kStay * 1000), nullptr);
    Repaint();
}

void DeviceHud::Leave() {
    KillTimer(hwnd_, kTimerLeave);
    if (!IsOpen()) return;
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateSlideOut(reduce ? 0.0f : (kW + kM) * scale_ * 0.6f, 0.0f, 0.26f);
}

void DeviceHud::OnClick(int id) {
    if (id == kIdCard) {
        Leave();
        sys::OpenSettingsPage(L"ms-settings:bluetooth");
    }
}

LRESULT DeviceHud::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerLeave) {
        if (MouseInside()) SetTimer(hwnd_, kTimerLeave, 1500, nullptr);
        else Leave();
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return Surface::Handle(m, w, l);
}

bool DeviceHud::ExtraAnimating() {
    // The rings pulse for the first moment only; after that the card is still and costs nothing.
    return Visible() && mc::Now() - since_ < 1.4;
}

void DeviceHud::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F r = D2D1::RectF(kM, kM, kM + kW, kM + kH);
    DrawGlass(dc, cache_, r, 18, true, 0.14f);
    const bool hov = HitArea(kIdCard, r);
    if (hov) FillRR(dc, r, 18, th.dark ? Rgba(255, 255, 255, 0.04f) : Rgba(0, 0, 0, 0.025f));

    const float t = static_cast<float>(mc::Now() - since_);
    const bool reduce = App::Get().Cfg().reduceMotion;
    const float cx = r.left + 40, cy = (r.top + r.bottom) / 2;
    const D2D1_COLOR_F ring = cur_.connected ? th.accent : th.text3;

    // Rings travel outward from the icon while it connects (two, a little apart).
    if (!reduce && cur_.connected)
        for (int i = 0; i < 2; ++i) {
            const float p = (t - i * 0.28f) / 1.0f;
            if (p <= 0 || p >= 1) continue;
            const float e = 1 - (1 - p) * (1 - p);
            ArcStroke(dc, cx, cy, 22 + 14 * e, 0, 359.9f, Alpha(ring, 0.45f * (1 - p)), 2.0f);
        }
    // The plate behind the icon fills with color as it connects.
    const float s = reduce ? 1.0f : Spring(kAnimIcon, 1.0f, 16.0f, 0.55f);
    const float rad = 22 * std::clamp(s, 0.5f, 1.2f);
    FillCircle(dc, cx, cy, rad, cur_.connected ? Alpha(th.accent, 0.16f) : (th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(0, 0, 0, 0.06f)));
    const float g = 26 * std::clamp(s, 0.5f, 1.2f);
    GDeviceKind(dc, D2D1::RectF(cx - g / 2, cy - g / 2, cx + g / 2, cy + g / 2), cur_.connected ? th.accent : th.text2,
                static_cast<int>(cur_.dev.kind));

    // The badge pops in after the icon lands.
    const float b = reduce ? 1.0f : (t < 0.32f ? 0.0f : std::max(0.0f, Spring(kAnimBadge, 1.0f, 20.0f, 0.5f)));
    if (b > 0.01f) {
        const float bx = cx + 15, by = cy + 15, br = 8.5f * std::min(b, 1.25f);
        FillCircle(dc, bx, by, br + 2, th.dark ? Rgba(40, 40, 44) : Rgba(255, 255, 255));
        FillCircle(dc, bx, by, br, cur_.connected ? Green() : Rgba(142, 142, 147));
        if (b > 0.4f) {
            if (cur_.connected) GCheck(dc, D2D1::RectF(bx - 5, by - 5, bx + 5, by + 5), Rgba(255, 255, 255));
            else Line(dc, D2D1::Point2F(bx - 3.5f, by), D2D1::Point2F(bx + 3.5f, by), Rgba(255, 255, 255), 2.0f);
        }
    }

    // Name and state.
    const float x0 = r.left + 76;
    float right = r.right - 16;
    if (cur_.connected && cur_.dev.battery >= 0) {
        // Battery: a ring that fills to the level, with the number beside it.
        const float lvl = cur_.dev.battery / 100.0f;
        const float f = reduce ? lvl : std::clamp(Spring(kAnimBattery, t < 0.4f ? 0.0f : lvl, 9.0f, 1.0f), 0.0f, 1.0f);
        const float bx = r.right - 30, by = cy - 6;
        ArcStroke(dc, bx, by, 11, 0, 359.9f, th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.09f), 3.0f);
        if (f > 0.005f)
            ArcStroke(dc, bx, by, 11, 90 - 360 * f, 90, cur_.dev.battery <= 20 ? Rgba(255, 69, 58) : Green(), 3.0f);
        GDeviceKind(dc, D2D1::RectF(bx - 6, by - 6, bx + 6, by + 6), th.text2, static_cast<int>(cur_.dev.kind));
        Text(dc, std::to_wstring(cur_.dev.battery) + L"%", D2D1::RectF(bx - 22, by + 13, bx + 22, by + 28), 11.0f, th.text2, kCenter);
        right = bx - 22;
    }
    Text(dc, cur_.dev.name, D2D1::RectF(x0, cy - 18, right - 6, cy), 14.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, cur_.connected ? mc::T(L"Terhubung", L"Connected") : mc::T(L"Terputus", L"Disconnected"),
         D2D1::RectF(x0, cy + 1, right - 6, cy + 18), 12.0f, th.text2);
}
