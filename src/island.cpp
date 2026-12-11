#include "island.h"

#include "app.h"
#include "focus.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace {
const float kWinW = 400, kWinH = 132, kTop = 3;
const UINT_PTR kTimerBars = 1, kTimerNews = 2;
const UINT kMsgHide = WM_APP + 41;
const int kSprW = 1, kSprH = 2, kSprA = 3;
const int kIdPill = 1, kIdPrev = 2, kIdPlay = 3, kIdNext = 4;
const double kNewsFor = 3.2;
D2D1_COLOR_F White(float a = 1.0f) { return Rgba(255, 255, 255, a); }
D2D1_COLOR_F Green() { return Rgba(52, 199, 89); }
} // namespace

bool Island::Create() {
    return CreateWindowFor(L"MacClone.Island", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                           L"MacClone Island");
}

void Island::Place() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const int w = static_cast<int>(kWinW * scale_), h = static_cast<int>(kWinH * scale_);
    SetBounds((mon.left + mon.right - w) / 2, mon.top, w, h);
    UpdateScale();
    placed_ = true;
}

D2D1_SIZE_F Island::SizeFor(State s) const {
    const float bar = App::Get().MenuBarHeight() / std::max(0.5f, scale_);
    const float pillH = std::clamp(bar - 2 * kTop, 20.0f, 28.0f);
    switch (s) {
    case kCompact: return D2D1::SizeF(196, pillH);
    case kNews: return D2D1::SizeF(330, 54);
    case kPlayer: return D2D1::SizeF(372, 116);
    default: return D2D1::SizeF(120, pillH);
    }
}

void Island::OnMedia() {
    const media::NowPlaying n = media::Current();
    hasSong_ = n.has && !n.title.empty();
    playing_ = hasSong_ && n.playing;
    const std::wstring key = hasSong_ ? n.title + L"\n" + n.artist : L"";
    if (playing_ && key != song_ && !firstSong_) {
        Activity a;
        a.kind = kSong;
        a.title = n.title;
        a.sub = n.artist.empty() ? mediaui::FriendlyApp(n.app) : n.artist;
        News(a);
        song_ = key;
        return;
    }
    if (!key.empty()) song_ = key;
    firstSong_ = false;
    Update();
}

void Island::News(const Activity& a) {
    news_ = a;
    if (a.kind == kDevice) ++deviceNews_;
    newsAt_ = mc::Now();
    newsUntil_ = newsAt_ + kNewsFor;
    firstSong_ = false;
    if (hwnd_) SetTimer(hwnd_, kTimerNews, static_cast<UINT>(kNewsFor * 1000) + 30, nullptr);
    Update();
}

void Island::EndNewsForTest() {
    newsUntil_ = 0;
    Update();
}

void Island::SetQuiet(bool quiet) {
    if (quiet == quiet_) return;
    quiet_ = quiet;
    Update();
}

void Island::Update() {
    if (!hwnd_) return;
    const double now = mc::Now();
    State s = kHidden;
    if (quiet_) s = kHidden;
    else if (now < newsUntil_) s = (news_.kind == kSong && hover_) ? kPlayer : kNews;
    else if (hover_ && hasSong_ && state_ != kHidden) s = kPlayer;
    else if (playing_) s = kCompact;
    if (s != kHidden && !Visible()) {
        if (!placed_) Place();
        // Start as a small pill and grow from there.
        const D2D1_SIZE_F h = SizeFor(kHidden);
        SetSpring(kSprW, h.width);
        SetSpring(kSprH, h.height);
        SetSpring(kSprA, 0.0f);
        ImmSurface::Show(true, false);
    }
    state_ = s;
    if (s == kPlayer) media::Touch();
    // The pill's own rectangle takes the mouse; the rest of the window lets it through.
    const D2D1_SIZE_F z = SizeFor(s);
    const float x0 = (kWinW - z.width) / 2;
    SetHitRects({RECT{static_cast<LONG>(x0 * scale_), static_cast<LONG>(kTop * scale_), static_cast<LONG>((x0 + z.width) * scale_),
                      static_cast<LONG>((kTop + z.height) * scale_)}});
    const bool bars = (s == kCompact || s == kPlayer || (s == kNews && news_.kind == kSong)) && playing_;
    if (bars) SetTimer(hwnd_, kTimerBars, 66, nullptr); // 15 frames a second is plenty for the bars
    else KillTimer(hwnd_, kTimerBars);
    Repaint();
}

void Island::OnMouseMove() {
    if (!hover_ && state_ != kHidden) {
        hover_ = true;
        Update();
    }
}

void Island::OnMouseLeave() {
    if (hover_) {
        hover_ = false;
        Update();
    }
}

void Island::OnClick(int id) {
    switch (id) {
    case kIdPrev: media::Send(media::Command::Prev); break;
    case kIdPlay: media::Send(media::Command::PlayPause); break;
    case kIdNext: media::Send(media::Command::Next); break;
    case kIdPill:
        if (state_ == kCompact || (state_ == kNews && news_.kind == kSong)) {
            hover_ = true;
            newsUntil_ = 0;
            Update();
        }
        break;
    }
    media::Touch();
}

LRESULT Island::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerBars) {
        Repaint();
        return 0;
    }
    if (m == WM_TIMER && w == kTimerNews) {
        KillTimer(hwnd_, kTimerNews);
        if (MouseInside() && news_.kind != kSong) {
            newsUntil_ = mc::Now() + 1.2; // still being read
            SetTimer(hwnd_, kTimerNews, 1230, nullptr);
        }
        Update();
        return 0;
    }
    if (m == kMsgHide) {
        if (state_ == kHidden && Visible()) {
            KillTimer(hwnd_, kTimerBars);
            hover_ = false;
            ImmSurface::Show(false, false);
        }
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return Surface::Handle(m, w, l);
}

bool Island::ExtraAnimating() {
    // A device's rings pulse for the first moment of its news.
    return Visible() && state_ == kNews && news_.kind == kDevice && mc::Now() - newsAt_ < 1.3;
}

void Island::DrawUI(ID2D1DeviceContext* dc) {
    const D2D1_SIZE_F z = SizeFor(state_);
    const bool reduce = App::Get().Cfg().reduceMotion;
    const float w = reduce ? z.width : Spring(kSprW, z.width, 17.0f, 0.72f);
    const float h = reduce ? z.height : Spring(kSprH, z.height, 17.0f, 0.72f);
    const float alpha = std::clamp(Spring(kSprA, state_ == kHidden ? 0.0f : 1.0f, 20.0f, 1.0f), 0.0f, 1.0f);
    if (state_ == kHidden && alpha < 0.02f) {
        PostMessageW(hwnd_, kMsgHide, 0, 0);
        return;
    }
    const float x0 = (kWinW - w) / 2;
    const D2D1_RECT_F r = D2D1::RectF(x0, kTop, x0 + w, kTop + h);
    const float radius = std::min(h / 2, 22.0f);
    FillRR(dc, r, radius, Rgba(0, 0, 0, alpha));
    HitArea(kIdPill, r);

    // Each layout fades in once the pill is close to its size, so text never squeezes.
    const float fit = std::clamp(1.0f - (std::fabs(w - z.width) + std::fabs(h - z.height)) / 40.0f, 0.0f, 1.0f) * alpha;
    if (state_ == kCompact) DrawCompact(dc, r, fit);
    else if (state_ == kNews) DrawNews(dc, r, fit);
    else if (state_ == kPlayer) DrawPlayer(dc, r, fit);
}

void Island::DrawCompact(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a) {
    if (a <= 0.01f) return;
    const float h = r.bottom - r.top;
    art_.Update(dc);
    const float s = h - 6;
    mediaui::DrawArt(dc, art_, D2D1::RectF(r.left + 8, r.top + 3, r.left + 8 + s, r.top + 3 + s), 5, a);
    bars_.Step(FrameDt(), FrameTime(), playing_, false);
    D2D1_COLOR_F c = art_.tint;
    c.a = a;
    mediaui::DrawBars(dc, bars_, D2D1::RectF(r.right - 34, r.top + 5, r.right - 10, r.bottom - 5), 4, c, true);
}

void Island::DrawNews(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a) {
    if (a <= 0.01f) return;
    const float cy = (r.top + r.bottom) / 2, cx = r.left + 30;
    const float t = static_cast<float>(mc::Now() - newsAt_);
    float textRight = r.right - 16;
    switch (news_.kind) {
    case kSong: {
        art_.Update(dc);
        mediaui::DrawArt(dc, art_, D2D1::RectF(cx - 19, cy - 19, cx + 19, cy + 19), 8, a);
        bars_.Step(FrameDt(), FrameTime(), playing_, false);
        D2D1_COLOR_F c = art_.tint;
        c.a = a;
        mediaui::DrawBars(dc, bars_, D2D1::RectF(r.right - 44, cy - 10, r.right - 16, cy + 10), 5, c, true);
        textRight = r.right - 54;
        break;
    }
    case kDevice: {
        const D2D1_COLOR_F ring = news_.on ? Rgba(10, 132, 255) : Rgba(142, 142, 147);
        if (news_.on && !App::Get().Cfg().reduceMotion)
            for (int i = 0; i < 2; ++i) {
                const float p = (t - i * 0.28f) / 1.0f;
                if (p <= 0 || p >= 1) continue;
                const float e = 1 - (1 - p) * (1 - p);
                ArcStroke(dc, cx, cy, 16 + 10 * e, 0, 359.9f, Alpha(ring, 0.5f * (1 - p) * a), 2.0f);
            }
        FillCircle(dc, cx, cy, 17, Alpha(ring, 0.25f * a));
        GDeviceKind(dc, D2D1::RectF(cx - 11, cy - 11, cx + 11, cy + 11), White(a), news_.device);
        if (news_.on && news_.level >= 0) {
            const float bx = r.right - 30;
            ArcStroke(dc, bx, cy, 12, 0, 359.9f, White(0.16f * a), 3.0f);
            ArcStroke(dc, bx, cy, 12, 90 - 360 * news_.level, 90, Alpha(news_.level <= 0.2f ? Rgba(255, 69, 58) : Green(), a), 3.0f);
            Text(dc, std::to_wstring(static_cast<int>(news_.level * 100 + 0.5f)), D2D1::RectF(bx - 12, cy - 7, bx + 12, cy + 7), 9.5f,
                 White(a), kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            textRight = bx - 20;
        }
        break;
    }
    case kPower: {
        const D2D1_COLOR_F c = news_.on ? Green() : White(0.85f);
        GBattery(dc, D2D1::RectF(cx - 15, cy - 9, cx + 15, cy + 9), Alpha(c, a), std::max(0.0f, news_.level), news_.on);
        if (news_.level >= 0) {
            Text(dc, std::to_wstring(static_cast<int>(news_.level * 100 + 0.5f)) + L"%", D2D1::RectF(r.right - 80, cy - 11, r.right - 16, cy + 11),
                 17.0f, Alpha(c, a), kRight, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            textRight = r.right - 84;
        }
        break;
    }
    case kPrivacy: {
        const D2D1_COLOR_F c = news_.on ? Green() : Rgba(255, 159, 10);
        FillCircle(dc, cx, cy, 16, Alpha(c, 0.25f * a));
        const D2D1_RECT_F g = D2D1::RectF(cx - 10, cy - 10, cx + 10, cy + 10);
        if (news_.on) GCamera(dc, g, Alpha(c, a));
        else GMic(dc, g, Alpha(c, a));
        FillCircle(dc, r.right - 24, cy, 4.5f, Alpha(c, a));
        textRight = r.right - 36;
        break;
    }
    case kFocus: {
        const D2D1_COLOR_F c = news_.on ? Rgba(94, 92, 230) : Rgba(99, 99, 102);
        FillCircle(dc, cx, cy, 16, Alpha(c, a));
        focus::Glyph(dc, D2D1::RectF(cx - 9, cy - 9, cx + 9, cy + 9), White(a), news_.focus);
        Text(dc, news_.on ? mc::T(L"Nyala", L"On") : mc::T(L"Mati", L"Off"), D2D1::RectF(r.right - 70, cy - 9, r.right - 16, cy + 9),
             13.0f, Alpha(news_.on ? Rgba(167, 165, 255) : White(0.6f), a), kRight, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        textRight = r.right - 74;
        break;
    }
    }
    const float x = r.left + 58;
    Text(dc, news_.title, D2D1::RectF(x, cy - 17, textRight, cy), 13.5f, White(a), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, news_.sub, D2D1::RectF(x, cy + 1, textRight, cy + 17), 12.0f, White(0.6f * a));
}

void Island::DrawPlayer(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a) {
    if (a <= 0.01f) return;
    const media::NowPlaying n = media::Current();
    art_.Update(dc);
    const D2D1_RECT_F art = D2D1::RectF(r.left + 14, r.top + 14, r.left + 76, r.top + 76);
    mediaui::DrawArt(dc, art_, art, 12, a);
    const float x = art.right + 14, right = r.right - 16;
    bars_.Step(FrameDt(), FrameTime(), n.playing, false);
    D2D1_COLOR_F c = art_.tint;
    c.a = a;
    mediaui::DrawBars(dc, bars_, D2D1::RectF(right - 26, r.top + 20, right, r.top + 38), 4, c, true);
    Text(dc, n.title, D2D1::RectF(x, r.top + 16, right - 34, r.top + 34), 14.0f, White(a), kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, n.artist.empty() ? mediaui::FriendlyApp(n.app) : n.artist, D2D1::RectF(x, r.top + 35, right - 34, r.top + 52), 12.0f,
         White(0.6f * a));
    // Progress, when the app tells how long the song is.
    if (n.duration > 0) {
        const double pos = n.Position(mc::Now());
        const float y = r.top + 62, t = static_cast<float>(std::clamp(pos / n.duration, 0.0, 1.0));
        Text(dc, mediaui::Clock(pos), D2D1::RectF(x, y - 7, x + 36, y + 7), 10.0f, White(0.55f * a));
        Text(dc, mediaui::Clock(n.duration), D2D1::RectF(right - 36, y - 7, right, y + 7), 10.0f, White(0.55f * a), kRight);
        const D2D1_RECT_F track = D2D1::RectF(x + 38, y - 2, right - 40, y + 2);
        FillRR(dc, track, 2, White(0.18f * a));
        FillRR(dc, D2D1::RectF(track.left, track.top, track.left + (track.right - track.left) * t, track.bottom), 2, White(0.85f * a));
    }
    // Previous, play / pause, next.
    const float by = r.bottom - 22, mid = (r.left + r.right) / 2;
    const struct {
        int id;
        float x;
        bool enabled;
    } buttons[3] = {{kIdPrev, mid - 52, n.canPrev}, {kIdPlay, mid, n.canPlayPause}, {kIdNext, mid + 52, n.canNext}};
    for (const auto& b : buttons) {
        const D2D1_RECT_F br = D2D1::RectF(b.x - 18, by - 14, b.x + 18, by + 14);
        const bool hov = b.enabled && HitArea(b.id, br);
        if (hov) FillRR(dc, br, 14, White((Pressed(b.id) ? 0.2f : 0.12f) * a));
        const D2D1_COLOR_F gc = White((b.enabled ? 1.0f : 0.35f) * a);
        const float g = b.id == kIdPlay ? 11.0f : 9.0f;
        const D2D1_RECT_F gb = D2D1::RectF(b.x - g, by - g, b.x + g, by + g);
        if (b.id == kIdPlay) (n.playing ? GPause : GPlay)(dc, gb, gc);
        else GNext(dc, gb, gc, b.id == kIdPrev);
    }
}
