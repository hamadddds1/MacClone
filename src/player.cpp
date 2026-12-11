#include "player.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace mediaui {

bool ArtImage::Update(ID2D1DeviceContext* dc) {
    const media::NowPlaying n = media::Current();
    const uint64_t dg = Gfx::Get().Generation();
    if (n.artGen == gen && dg == dev) return bmp != nullptr;
    gen = n.artGen;
    dev = dg;
    bmp.Reset();
    brush.Reset();
    const media::Art a = media::CurrentArt();
    if (a.size <= 0 || a.px.size() < static_cast<size_t>(a.size) * a.size * 4) return false;
    const D2D1_BITMAP_PROPERTIES p = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(a.size, a.size), a.px.data(), a.size * 4, p, &bmp))) return false;
    dc->CreateBitmapBrush(bmp.Get(), &brush);
    // The art's main color: an average that favors colorful pixels over gray ones.
    double r = 0, g = 0, b = 0, wsum = 0;
    for (size_t i = 0; i + 3 < a.px.size(); i += 4 * 7) {
        const double pb = a.px[i] / 255.0, pg = a.px[i + 1] / 255.0, pr = a.px[i + 2] / 255.0;
        const double mx = std::max({pr, pg, pb}), mn = std::min({pr, pg, pb});
        const double w = 0.05 + (mx - mn) * (mx - mn) * 4;
        r += pr * w;
        g += pg * w;
        b += pb * w;
        wsum += w;
    }
    if (wsum > 0) {
        float cr = static_cast<float>(r / wsum), cg = static_cast<float>(g / wsum), cb = static_cast<float>(b / wsum);
        // Lift it so it reads on dark and light glass.
        const float mx = std::max({cr, cg, cb, 0.01f});
        const float k = std::min(1.0f / mx, 1.6f);
        tint = D2D1::ColorF(std::min(1.0f, cr * k), std::min(1.0f, cg * k), std::min(1.0f, cb * k), 1.0f);
    }
    return true;
}

void DrawArt(ID2D1DeviceContext* dc, ArtImage& art, const D2D1_RECT_F& r, float radius, float alpha) {
    art.Update(dc);
    if (art.brush) {
        const float s = (r.right - r.left) / static_cast<float>(art.bmp->GetPixelSize().width);
        art.brush->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(r.left, r.top));
        art.brush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        art.brush->SetOpacity(alpha);
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), art.brush.Get());
        StrokeRR(dc, Inset(r, 0.5f, 0.5f), radius, Rgba(255, 255, 255, 0.10f * alpha), 1);
        return;
    }
    auto g = Gradient(dc, D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom), Rgba(255, 94, 120, alpha), Rgba(120, 90, 255, alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), g.Get());
    // A music note.
    const float w = r.right - r.left, cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const D2D1_COLOR_F c = Rgba(255, 255, 255, 0.92f * alpha);
    FillCircle(dc, cx - w * 0.1f, cy + w * 0.16f, w * 0.1f, c);
    Line(dc, D2D1::Point2F(cx - w * 0.01f, cy + w * 0.16f), D2D1::Point2F(cx - w * 0.01f, cy - w * 0.2f), c, w * 0.05f);
    Line(dc, D2D1::Point2F(cx - w * 0.01f, cy - w * 0.2f), D2D1::Point2F(cx + w * 0.16f, cy - w * 0.13f), c, w * 0.05f);
}

bool Bars::Step(float dt, double now, bool playing, bool real) {
    std::array<float, media::kBands> target{};
    if (playing && real) {
        target = media::Levels();
    } else if (playing) {
        // No loopback device: a made-up beat, so the bars still show that music plays.
        const double beat = std::fmod(now * 2.1, 1.0);
        const float kick = static_cast<float>(std::exp(-beat * 6.0));
        for (int i = 0; i < media::kBands; ++i) {
            const float f = static_cast<float>(i) / media::kBands;
            const float wobble = 0.5f + 0.5f * static_cast<float>(std::sin(now * (3.1 + i * 0.37) + i * 1.7));
            target[i] = mc::Clamp(0.18f + 0.45f * wobble * (1.0f - 0.5f * f) + 0.4f * kick * (1.0f - f), 0, 1);
        }
    }
    bool moving = false;
    for (int i = 0; i < media::kBands; ++i) {
        const float floor = playing ? 0.08f : 0.06f;
        const float t = std::max(floor, target[i]);
        if (mc::SpringStep(v[i], vel[i], t, 34.0f, 0.62f, dt)) moving = true;
    }
    return moving || playing;
}

void DrawBars(ID2D1DeviceContext* dc, const Bars& b, const D2D1_RECT_F& r, int count, D2D1_COLOR_F c, bool mirrored) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    const float step = w / count, bw = std::max(2.0f, step * 0.56f);
    for (int i = 0; i < count; ++i) {
        // Spread the bands over the bars (each bar shows one band, low to high).
        const int band = std::min(media::kBands - 1, i * media::kBands / count);
        const float v = mc::Clamp(b.v[band], 0.04f, 1.0f);
        const float bh = std::max(bw, v * h);
        const float x = r.left + i * step + (step - bw) / 2;
        const float y0 = mirrored ? (r.top + r.bottom) / 2 - bh / 2 : r.bottom - bh;
        // Taller bars glow a little brighter.
        FillRR(dc, D2D1::RectF(x, y0, x + bw, y0 + bh), bw / 2, Alpha(c, c.a * (0.55f + 0.45f * v)));
    }
}

std::wstring Clock(double s) {
    if (s < 0) s = 0;
    const int t = static_cast<int>(s);
    wchar_t buf[24];
    if (t >= 3600) swprintf(buf, 24, L"%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else swprintf(buf, 24, L"%d:%02d", t / 60, t % 60);
    return buf;
}

} // namespace mediaui

// ---------------------------------------------------------------------------------------------

namespace {
const float kW = 380, kH = 136, kShadow = 26, kRadius = 26;
const UINT_PTR kSaveTimer = 41;
enum : int { kIdClose = 1, kIdPrev = 2, kIdPlay = 3, kIdNext = 4, kIdSeek = 5, kIdArt = 6 };
} // namespace

bool PlayerWindow::Create() {
    return CreateWindowFor(L"MacClone.Player", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                           L"MacClone Music");
}

void PlayerWindow::Open() {
    if (IsOpen()) return;
    scale_ = App::Get().MonitorScale();
    const RECT m = App::Get().WorkRect();
    const int w = static_cast<int>((kW + 2 * kShadow) * scale_), h = static_cast<int>((kH + 2 * kShadow) * scale_);
    Config& cfg = App::Get().Cfg();
    int x = cfg.playerX, y = cfg.playerY;
    // Default spot: bottom right, above the dock. A saved spot is kept on screen.
    if (x < 0 || y < 0) {
        x = m.right - w + static_cast<int>(6 * scale_);
        y = m.bottom - h - static_cast<int>(70 * scale_);
    }
    const RECT v = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                    GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                    GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    x = std::max<int>(v.left - static_cast<int>(kShadow * scale_), std::min<int>(x, v.right - w + static_cast<int>(kShadow * scale_)));
    y = std::max<int>(v.top - static_cast<int>(kShadow * scale_), std::min<int>(y, v.bottom - h + static_cast<int>(kShadow * scale_)));
    SetBounds(x, y, w, h);
    UpdateScale();
    const int s = static_cast<int>(kShadow * scale_);
    SetHitRects({RECT{s, s, w - s, h - s}});
    UseGlassRegion();
    openedAt_ = Gfx::Get().FrameNow();
    media::Watch(true);
    media::Refresh();
    Show(true, false);
    AnimateOpen(0.9f, w / 2.0f, h / 2.0f, 0.26f, 10);
    if (!cfg.miniPlayer) {
        cfg.miniPlayer = true;
        App::Get().SaveConfig();
    }
}

void PlayerWindow::Close() {
    if (!IsOpen()) return;
    media::Watch(false);
    SetListening(false);
    Config& cfg = App::Get().Cfg();
    if (cfg.miniPlayer) {
        cfg.miniPlayer = false;
        App::Get().SaveConfig();
    }
    AnimateClose(0.92f, 0.16f, 8);
}

void PlayerWindow::OnMedia() {
    if (Visible()) Repaint();
}

void PlayerWindow::SetListening(bool on) {
    if (on == listening_) return;
    listening_ = on;
    media::Listen(on);
}

bool PlayerWindow::ExtraAnimating() {
    if (!Visible() || Closing()) return false;
    return moving_;
}

bool PlayerWindow::DragsWindow(float x, float y) {
    return x > kShadow && y > kShadow && x < Dw() - kShadow && y < Dh() - kShadow;
}

void PlayerWindow::OnWindowMoved() {
    App::Get().GlassChanged();
    SetTimer(hwnd_, kSaveTimer, 700, nullptr);
}

LRESULT PlayerWindow::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kSaveTimer) {
        KillTimer(hwnd_, kSaveTimer);
        Config& cfg = App::Get().Cfg();
        cfg.playerX = x_;
        cfg.playerY = y_;
        App::Get().SaveConfig();
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return Surface::Handle(m, w, l);
}

void PlayerWindow::OnClick(int id) {
    switch (id) {
    case kIdClose: Close(); break;
    case kIdPrev: media::Send(media::Command::Prev); break;
    case kIdPlay:
        media::Send(media::Command::PlayPause);
        rippleUntil_ = Gfx::Get().FrameNow() + 0.6;
        break;
    case kIdNext: media::Send(media::Command::Next); break;
    }
    Repaint();
}

void PlayerWindow::OnSlide(int id, float t, bool done) {
    if (id != kIdSeek) return;
    const media::NowPlaying n = media::Current();
    if (!n.canSeek || n.duration <= 0) return;
    seekPreview_ = done ? -1 : t;
    if (done) media::Seek(t * n.duration);
    Repaint();
}

void PlayerWindow::DrawUI(ID2D1DeviceContext* dc) {
    moving_ = false;
    const auto& th = Th();
    const double now = FrameTime();
    const media::NowPlaying n = media::Current();
    const Config& cfg = App::Get().Cfg();
    SetListening(Visible() && !Closing() && n.playing && cfg.visualizer);

    const D2D1_RECT_F p = D2D1::RectF(kShadow, kShadow, Dw() - kShadow, Dh() - kShadow);
    DrawGlass(dc, cache_, p, kRadius, true, 0.30f);
    art_.Update(dc);
    const D2D1_COLOR_F tint = art_.bmp ? art_.tint : th.accent;

    // A wash of the art's color behind everything, so the player takes on the song's mood.
    {
        auto wash = Gradient(dc, D2D1::Point2F(p.left, p.top), D2D1::Point2F(p.right, p.bottom), Alpha(tint, th.dark ? 0.22f : 0.18f),
                             Alpha(tint, 0.0f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(p, kRadius, kRadius), wash.Get());
    }

    // Album art, with rings rippling out from it while music plays.
    const float as = kH - 32;
    const D2D1_RECT_F art = D2D1::RectF(p.left + 16, p.top + 16, p.left + 16 + as, p.top + 16 + as);
    const bool real = media::Hearing();
    if (bars_.Step(FrameDt(), now, n.playing, real)) moving_ = true;
    float bass = 0;
    for (int i = 0; i < 4; ++i) bass += bars_.v[i] / 4;
    const float beat = Anim(kIdArt, n.playing ? 1.0f : 0.0f, 6.0f);
    if (beat > 0.01f || now < rippleUntil_) {
        dc->PushAxisAlignedClip(Inset(p, 1, 1), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        // A soft glow behind the art that swells with the bass, and rings that ripple outward.
        const float glow = (0.18f + 0.35f * bass) * beat;
        for (int k = 4; k >= 1; --k)
            FillRR(dc, Inset(art, -k * 2.5f, -k * 2.5f), 14 + k * 2.5f, Alpha(tint, glow * 0.12f));
        for (int i = 0; i < 3; ++i) {
            const float t = static_cast<float>(std::fmod(now * 0.6 + i / 3.0, 1.0));
            const float grow = 1 + t * 13;
            const float a = (1 - t) * 0.75f * beat * (0.55f + 0.6f * bass);
            StrokeRR(dc, Inset(art, -grow, -grow), 14 + grow, Alpha(tint, std::min(0.85f, a)), 1.4f + (1 - t) * 1.6f);
        }
        dc->PopAxisAlignedClip();
        if (beat > 0.01f) moving_ = true;
    }
    // The art breathes a little with the bass.
    const float pulse = 1.0f + 0.025f * bass * beat;
    const float ac = (art.left + art.right) / 2, am = (art.top + art.bottom) / 2, half = as / 2 * pulse;
    const D2D1_RECT_F artP = D2D1::RectF(ac - half, am - half, ac + half, am + half);
    glass::Glass::DrawShadow(dc, artP, 14, 10, th.dark ? 0.45f : 0.22f);
    // A soft crossfade when the song changes.
    mediaui::DrawArt(dc, art_, artP, 14);

    // Text and controls.
    const float x0 = art.right + 16, x1 = p.right - 16;
    const bool hot = MouseX() > p.left && MouseX() < p.right && MouseY() > p.top && MouseY() < p.bottom;
    const float closeA = Anim(kIdClose + 100, hot ? 1.0f : 0.0f, 12.0f);
    if (closeA > 0.01f) {
        const float cx = x1 - 6, cy = p.top + 18;
        HitArea(kIdClose, D2D1::RectF(cx - 10, cy - 10, cx + 10, cy + 10));
        FillCircle(dc, cx, cy, 9, Alpha(th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f), closeA));
        GClose(dc, D2D1::RectF(cx - 3.5f, cy - 3.5f, cx + 3.5f, cy + 3.5f), Alpha(th.text2, closeA));
    }
    const std::wstring title = n.has ? (n.title.empty() ? L"Unknown song" : n.title) : L"Not Playing";
    const std::wstring sub = n.has ? (n.artist.empty() ? n.album : n.artist) : L"Play music in any app";
    Text(dc, title, D2D1::RectF(x0, p.top + 12, x1 - 22 * closeA, p.top + 34), 14.5f, th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, sub, D2D1::RectF(x0, p.top + 33, x1, p.top + 52), 12.5f, th.text2);

    // Bars on the left of the middle row, controls on the right.
    const float rowY = p.top + 58, rowH = 34;
    const float ctlW = 112;
    mediaui::DrawBars(dc, bars_, D2D1::RectF(x0, rowY + 4, x1 - ctlW - 8, rowY + rowH - 4), 16, Alpha(tint, 0.95f), true);
    const float cy = rowY + rowH / 2;
    const float bx = x1 - ctlW;
    const int ids[3] = {kIdPrev, kIdPlay, kIdNext};
    const float centers[3] = {bx + 18, bx + 56, bx + 94};
    for (int i = 0; i < 3; ++i) {
        const float r = i == 1 ? 18.0f : 15.0f;
        const D2D1_RECT_F hb = D2D1::RectF(centers[i] - r, cy - r, centers[i] + r, cy + r);
        const bool h = HitArea(ids[i], hb);
        const float hv = Anim(ids[i], h ? 1.0f : 0.0f, 18.0f);
        const float press = Pressed(ids[i]) ? 0.88f : 1.0f;
        const bool enabled = i == 1 || !n.has || (i == 0 ? n.canPrev : n.canNext);
        const D2D1_COLOR_F gc = enabled ? th.text : th.text3;
        if (i == 1) {
            FillCircle(dc, centers[i], cy, r * press, th.dark ? Rgba(255, 255, 255, 0.92f) : Rgba(28, 28, 30, 0.9f));
            const D2D1_COLOR_F ic = th.dark ? Rgba(20, 20, 22) : Rgba(255, 255, 255);
            const float g = 6.5f * press;
            if (n.playing) GPause(dc, D2D1::RectF(centers[i] - g, cy - g, centers[i] + g, cy + g), ic);
            else GPlay(dc, D2D1::RectF(centers[i] - g + 1.5f, cy - g, centers[i] + g + 1.5f, cy + g), ic);
        } else {
            if (hv > 0) FillCircle(dc, centers[i], cy, r, Alpha(th.hover, hv));
            const float g = 7.0f * press;
            GNext(dc, D2D1::RectF(centers[i] - g, cy - g, centers[i] + g, cy + g), gc, i == 0);
        }
    }

    // Progress, with the time played and the time left.
    const float py = p.bottom - 24;
    if (n.has && n.duration > 0) {
        const double pos = seekPreview_ >= 0 ? seekPreview_ * n.duration : n.Position(Gfx::Get().FrameNow());
        const float frac = mc::Clamp(static_cast<float>(pos / n.duration), 0, 1);
        const float tl = x0 + 34, tr = x1 - 38;
        const D2D1_RECT_F track = D2D1::RectF(tl, py - 2, tr, py + 2);
        const bool sh = n.canSeek && HitArea(kIdSeek, D2D1::RectF(tl, py - 9, tr, py + 9), true);
        const float grow = Anim(kIdSeek, sh || seekPreview_ >= 0 ? 1.0f : 0.0f, 16.0f);
        const D2D1_RECT_F tr2 = Inset(track, 0, -1.2f * grow);
        FillRR(dc, tr2, 4, th.dark ? Rgba(255, 255, 255, 0.16f) : Rgba(0, 0, 0, 0.12f));
        FillRR(dc, D2D1::RectF(tr2.left, tr2.top, tr2.left + (tr2.right - tr2.left) * frac, tr2.bottom), 4, Alpha(th.text, 0.85f));
        if (grow > 0.01f) FillCircle(dc, tr2.left + (tr2.right - tr2.left) * frac, py, 5.5f * grow, th.text);
        Text(dc, mediaui::Clock(pos), D2D1::RectF(x0, py - 9, tl - 6, py + 9), 10.5f, th.text3, kRight);
        Text(dc, L"-" + mediaui::Clock(n.duration - pos), D2D1::RectF(tr + 6, py - 9, x1 + 4, py + 9), 10.5f, th.text3);
        if (n.playing) moving_ = true;
    } else {
        Text(dc, n.has ? (n.app.empty() ? L"" : L"Playing in " + n.app) : L"MacClone shows what Windows reports as playing",
             D2D1::RectF(x0, py - 9, x1, py + 9), 10.5f, th.text3);
    }
}
