#include "imm.h"
#include "crash.h"

#include <windowsx.h>

using namespace ui;

namespace {
const float kSliderKey = 1e6f;
}

LRESULT ImmSurface::Handle(UINT m, WPARAM w, LPARAM l) {
    crash::Within within(CrashPart(), CrashName());
    switch (m) {
    case WM_NCHITTEST: {
        // The shadow around a panel is part of the window (so Windows doesn't cut it off) but not
        // part of the panel: let the mouse fall through to MacClone's window underneath.
        if (HasShapes()) {
            POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd_, &p);
            if (!InSolid(p.x, p.y) && !winDrag_ && press_ < 0 && !dragging_) return HTTRANSPARENT;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (winDrag_) {
            POINT p;
            GetCursorPos(&p);
            moveTo_ = POINT{dragWin_.x + p.x - dragCursor_.x, dragWin_.y + p.y - dragCursor_.y};
            movePending_ = true; // applied in Tick, in the same frame as the redraw
            dirty_ = true;
            return 0;
        }
        mx_ = GET_X_LPARAM(l) / scale_;
        my_ = GET_Y_LPARAM(l) / scale_;
        if (!tracking_) {
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            tracking_ = true;
        }
        inside_ = true;
        UpdateHover();
        if (dragging_ && press_ >= 0) {
            for (const auto& h : hits_)
                if (h.id == press_ && h.slider) {
                    const float t = mc::Clamp((mx_ - h.r.left) / std::max(1.0f, h.r.right - h.r.left), 0, 1);
                    OnSlide(press_, t, false);
                    dirty_ = true;
                }
        }
        OnMouseMove();
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        inside_ = false;
        if (!dragging_) {
            mx_ = my_ = -1;
            if (hover_ != -1) {
                hover_ = -1;
                OnHover(-1);
            }
        }
        OnMouseLeave();
        dirty_ = true;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        if (!InSolid(GET_X_LPARAM(l), GET_Y_LPARAM(l))) {
            // A click on the shadow is a click outside: a popup closes, like any click elsewhere.
            if (closeOnDeactivate_ && Visible() && !Closing()) OnDeactivated();
            return 0;
        }
        mx_ = GET_X_LPARAM(l) / scale_;
        my_ = GET_Y_LPARAM(l) / scale_;
        bool slider = false;
        press_ = HitAt(mx_, my_, &slider);
        hover_ = press_;
        if (press_ < 0 && m == WM_LBUTTONDOWN && DragsWindow(mx_, my_)) {
            winDrag_ = true;
            GetCursorPos(&dragCursor_);
            dragWin_ = POINT{x_, y_};
            SetCapture(hwnd_);
            return 0;
        }
        if (press_ >= 0) {
            SetCapture(hwnd_);
            if (slider) {
                dragging_ = true;
                for (const auto& h : hits_)
                    if (h.id == press_) OnSlide(press_, mc::Clamp((mx_ - h.r.left) / std::max(1.0f, h.r.right - h.r.left), 0, 1), false);
            }
        }
        dirty_ = true;
        return 0;
    }
    case WM_LBUTTONUP: {
        if (winDrag_) {
            winDrag_ = false;
            releasing_ = true;
            if (GetCapture() == hwnd_) ReleaseCapture();
            releasing_ = false;
            dirty_ = true;
            return 0;
        }
        mx_ = GET_X_LPARAM(l) / scale_;
        my_ = GET_Y_LPARAM(l) / scale_;
        const int was = press_;
        const bool wasDrag = dragging_;
        press_ = -1;
        dragging_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (was >= 0) {
            if (wasDrag) {
                for (const auto& h : hits_)
                    if (h.id == was) OnSlide(was, mc::Clamp((mx_ - h.r.left) / std::max(1.0f, h.r.right - h.r.left), 0, 1), true);
            } else if (HitAt(mx_, my_) == was) {
                OnClick(was);
            }
        }
        UpdateHover();
        dirty_ = true;
        return 0;
    }
    case WM_RBUTTONUP: {
        mx_ = GET_X_LPARAM(l) / scale_;
        my_ = GET_Y_LPARAM(l) / scale_;
        const int id = HitAt(mx_, my_);
        if (id >= 0) OnRightClick(id);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (!releasing_ && reinterpret_cast<HWND>(l) != hwnd_) {
            winDrag_ = false;
            if (dragging_ && press_ >= 0) OnSlide(press_, -1, true);
            dragging_ = false;
            press_ = -1;
            dirty_ = true;
        }
        break;
    case WM_MOUSEWHEEL:
        OnWheel(GET_WHEEL_DELTA_WPARAM(w) / static_cast<float>(WHEEL_DELTA));
        dirty_ = true;
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (OnKey(w)) {
            dirty_ = true;
            return 0;
        }
        break;
    case WM_CHAR:
        OnChar(static_cast<wchar_t>(w));
        dirty_ = true;
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) {
            if (closeOnDeactivate_ && Visible() && !Closing()) OnDeactivated();
        }
        break;
    case WM_MOUSEACTIVATE:
        if (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_NOACTIVATE) return MA_NOACTIVATE;
        break;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            SetCursor(Cursor());
            return TRUE;
        }
        break;
    }
    return HandleMore(m, w, l);
}

int ImmSurface::HitAt(float x, float y, bool* slider) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (Contains(it->r, x, y)) {
            if (slider) *slider = it->slider;
            return it->id;
        }
    return -1;
}

void ImmSurface::UpdateHover() {
    const int h = (inside_ || dragging_) ? HitAt(mx_, my_) : -1;
    if (h != hover_ && !dragging_) {
        hover_ = h;
        OnHover(h);
        dirty_ = true;
    }
}

void ImmSurface::Tick(double now, float dt) {
    if (movePending_) {
        movePending_ = false;
        SetBounds(moveTo_.x, moveTo_.y, w_, h_);
        OnWindowMoved();
    }
    now_ = now;
    dt_ = std::min(dt, 0.05f);
    TickUI(now, dt_);
}

void ImmSurface::Draw(ID2D1DeviceContext* dc) {
    crash::Within within(CrashPart(), CrashName());
    // Cleared here, not in Tick: the layered path asks Animating() between Tick and Draw, and
    // must see that the last frame was still moving.
    animActive_ = false;
    hits_.clear();
    glassShapes_.clear();
    dc->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_));
    DrawUI(dc);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    if (glassRegion_ && !glassShapes_.empty()) {
        std::vector<HitShape> shapes = glassShapes_;
        for (const RECT& r : extraHit_) shapes.push_back(HitShape{r, 0, 0});
        SetHitShapes(shapes); // does nothing when the shape didn't change
    }
    if (inside_ && !dragging_) {
        const int h = HitAt(mx_, my_);
        if (h != hover_) {
            hover_ = h;
            OnHover(h);
            dirty_ = true;
        }
    }
}

bool ImmSurface::HitArea(int id, const D2D1_RECT_F& r, bool slider) {
    hits_.push_back(Hit{id, r, slider});
    return hover_ == id;
}

float ImmSurface::Anim(int key, float target, float rate) {
    auto it = anim_.find(key);
    if (it == anim_.end()) {
        anim_[key] = target;
        return target;
    }
    float v = it->second;
    if (v != target) {
        v = mc::Approach(v, target, rate, dt_);
        it->second = v;
        if (v != target) animActive_ = true;
    }
    return v;
}

float ImmSurface::Spring(int key, float target, float omega, float zeta) {
    auto it = springs_.find(key);
    if (it == springs_.end()) {
        springs_[key] = SpringState{target, 0};
        return target;
    }
    SpringState& st = it->second;
    if (st.x == target && st.v == 0) return target;
    if (mc::SpringStep(st.x, st.v, target, omega, zeta, dt_)) animActive_ = true;
    return st.x;
}

void ImmSurface::Toggle(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, bool on) {
    const float h = r.bottom - r.top, w = r.right - r.left;
    HitArea(id, r);
    // The knob slides on a spring and the track colour follows it (like macOS).
    const float pos = Spring(id * 7 + 1000003, on ? 1.0f : 0.0f, 26.0f, 0.82f);
    const float t = mc::Clamp(pos, 0, 1);
    const auto& th = Th();
    D2D1_COLOR_F track = th.control;
    track.r = mc::Lerp(track.r, th.accent.r, t);
    track.g = mc::Lerp(track.g, th.accent.g, t);
    track.b = mc::Lerp(track.b, th.accent.b, t);
    track.a = mc::Lerp(track.a, 1.0f, t);
    FillRR(dc, r, h / 2, track);
    const float pad = 2.0f, d = h - 2 * pad;
    const float x = r.left + pad + (w - 2 * pad - d) * mc::Clamp(pos, -0.04f, 1.04f);
    const float grow = Pressed(id) ? 3.0f : 0.0f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - (t > 0.5f ? grow : 0), r.top + pad, x + d + (t <= 0.5f ? grow : 0),
                                                           r.top + pad + d),
                                               d / 2, d / 2),
                             Gfx::Get().Brush(Rgba(0, 0, 0, 0.12f)));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - (t > 0.5f ? grow : 0) + 0.5f, r.top + pad + 0.5f,
                                                           x + d + (t <= 0.5f ? grow : 0) - 0.5f, r.top + pad + d - 0.5f),
                                               d / 2 - 0.5f, d / 2 - 0.5f),
                             Gfx::Get().Brush(th.knob));
}

void ImmSurface::Slider(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, float value,
                        void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F), bool big) {
    HitArea(id, r, true);
    const auto& th = Th();
    value = mc::Clamp(value, 0, 1);
    const float h = r.bottom - r.top, w = r.right - r.left;
    if (big) {
        // Control Center style: a thick pill that fills with white.
        FillRR(dc, r, h / 2, th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f));
        const float fw = std::max(h, w * value);
        dc->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        FillRR(dc, D2D1::RectF(r.left, r.top, r.left + fw, r.bottom), h / 2, Rgba(255, 255, 255, th.dark ? 0.92f : 1.0f));
        dc->PopAxisAlignedClip();
        StrokeRR(dc, r, h / 2, th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(0, 0, 0, 0.08f));
        if (glyph) {
            const float g = h * 0.56f;
            glyph(dc, D2D1::RectF(r.left + (h - g) / 2 + 2, r.top + (h - g) / 2, r.left + (h - g) / 2 + 2 + g, r.top + (h - g) / 2 + g),
                  Rgba(60, 60, 67, 0.9f));
        }
        return;
    }
    const float cy = (r.top + r.bottom) / 2, th2 = 4.0f;
    FillRR(dc, D2D1::RectF(r.left, cy - th2 / 2, r.right, cy + th2 / 2), th2 / 2, th.control);
    FillRR(dc, D2D1::RectF(r.left, cy - th2 / 2, r.left + w * value, cy + th2 / 2), th2 / 2, th.accent);
    const float k = std::min(h, 20.0f);
    const float kx = r.left + (w - k) * value;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + k / 2, cy + 0.6f), k / 2 + 0.5f, k / 2 + 0.5f),
                    Gfx::Get().Brush(Rgba(0, 0, 0, 0.18f)));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + k / 2, cy), k / 2, k / 2), Gfx::Get().Brush(th.knob));
}

bool ImmSurface::Button(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, const std::wstring& text, bool primary) {
    const bool hov = HitArea(id, r);
    const auto& th = Th();
    const float h = r.bottom - r.top;
    D2D1_COLOR_F bg = primary ? th.accent : th.control;
    if (Pressed(id)) bg = primary ? Alpha(th.accent, 0.8f) : th.pressed;
    else if (hov && !primary) bg = th.hover;
    if (!primary) {
        FillRR(dc, r, std::min(8.0f, h / 2), th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(255, 255, 255, 0.85f));
        FillRR(dc, r, std::min(8.0f, h / 2), bg);
        StrokeRR(dc, r, std::min(8.0f, h / 2), th.dark ? Rgba(255, 255, 255, 0.08f) : Rgba(0, 0, 0, 0.10f));
    } else {
        auto g = Gradient(dc, D2D1::Point2F(0, r.top), D2D1::Point2F(0, r.bottom), Alpha(Rgba(255, 255, 255), 0.0f),
                          Alpha(Rgba(0, 0, 0), 0.10f));
        FillRR(dc, r, std::min(8.0f, h / 2), bg);
        if (g) dc->FillRoundedRectangle(D2D1::RoundedRect(r, std::min(8.0f, h / 2), std::min(8.0f, h / 2)), g.Get());
    }
    Text(dc, text, r, 13, primary ? th.onAccent : th.text, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    return hov;
}

void ImmSurface::Segmented(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, const std::vector<std::wstring>& labels,
                           int selected) {
    const auto& th = Th();
    const float h = r.bottom - r.top;
    FillRR(dc, r, 7, th.control);
    if (labels.empty()) return;
    const float cw = (r.right - r.left) / labels.size();
    const float sel = Anim(id * 7 + 1000005, static_cast<float>(std::max(0, selected)), 20.0f);
    const D2D1_RECT_F knob = D2D1::RectF(r.left + 2 + cw * sel, r.top + 2, r.left + cw * (sel + 1) - 2, r.bottom - 2);
    if (selected >= 0) {
        FillRR(dc, D2D1::RectF(knob.left, knob.top + 0.5f, knob.right, knob.bottom + 0.5f), 5.5f, Rgba(0, 0, 0, 0.12f));
        FillRR(dc, knob, 5.5f, th.dark ? Rgba(110, 110, 118) : Rgba(255, 255, 255));
    }
    for (size_t i = 0; i < labels.size(); ++i) {
        const D2D1_RECT_F c = D2D1::RectF(r.left + cw * i, r.top, r.left + cw * (i + 1), r.bottom);
        HitArea(id + static_cast<int>(i), c);
        Text(dc, labels[i], Inset(c, 4, 0), h > 26 ? 13.0f : 12.0f, th.text, kCenter,
             static_cast<int>(i) == selected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    }
}

void ImmSurface::Check(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, bool on) {
    HitArea(id, r);
    const auto& th = Th();
    const float s = r.bottom - r.top;
    const D2D1_RECT_F box = D2D1::RectF(r.left, r.top, r.left + s, r.bottom);
    if (on) {
        FillRR(dc, box, 4, th.accent);
        GCheck(dc, Inset(box, 2, 2), th.onAccent);
    } else {
        FillRR(dc, box, 4, th.field);
        StrokeRR(dc, box, 4, th.dark ? Rgba(255, 255, 255, 0.25f) : Rgba(0, 0, 0, 0.25f));
    }
}

bool ImmSurface::Row(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, float radius) {
    const bool hov = HitArea(id, r);
    const float a = Anim(id * 7 + 1000007, hov ? 1.0f : 0.0f, 26.0f);
    if (a > 0.01f) FillRR(dc, r, radius, Alpha(Pressed(id) ? Th().pressed : Th().hover, a));
    return hov;
}

void ImmSurface::DrawGlass(ID2D1DeviceContext* dc, glass::Cache& cache, const D2D1_RECT_F& r, float radius, bool shadow,
                           float tintBoost) {
    glass::Style s = AppGlassStyle();
    s.radius = radius * scale_;
    s.blur *= scale_;
    s.shadow = shadow;
    s.shadowSize *= scale_;
    s.tint = mc::Clamp(s.tint + tintBoost, 0, 1);
    // Full-screen glass (radius 0, like the launcher grid) has no edge to light: a rim there
    // would draw a square frame around the screen.
    if (radius <= 0) s.rim = false;
    D2D1_MATRIX_3X2_F old;
    dc->GetTransform(&old);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    const D2D1_RECT_F px = D2D1::RectF(std::round(r.left * scale_), std::round(r.top * scale_), std::round(r.right * scale_),
                                       std::round(r.bottom * scale_));
    // Keep the whole shadow inside the window: a shadow cut off at the window edge shows as a
    // dim rectangle with a hard border. gfx::ShadowReach says how far each side reaches.
    if (s.shadow) {
        const gfx::Reach k = gfx::ShadowReach(1.0f);
        float fit = s.shadowSize;
        fit = std::min(fit, (px.left - 2) / k.side);
        fit = std::min(fit, (w_ - px.right - 2) / k.side);
        fit = std::min(fit, (h_ - px.bottom - 2) / k.bottom);
        fit = std::min(fit, (px.top - 2) / k.top);
        s.shadowSize = std::max(0.0f, fit);
        if (s.shadowSize < 2) s.shadow = false;
    }
    if (glassRegion_) {
        HitShape sh;
        sh.r = RECT{static_cast<LONG>(px.left), static_cast<LONG>(px.top), static_cast<LONG>(px.right), static_cast<LONG>(px.bottom)};
        sh.radius = s.radius;
        sh.shadow = s.shadow ? s.shadowSize : 0;
        glassShapes_.push_back(sh);
    }
    glass::Glass::Get().Draw(dc, cache, px, POINT{x_, y_}, s);
    dc->SetTransform(old);
    (void)kSliderKey;
}
