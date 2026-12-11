#include "panels.h"
#include "focus.h"

#include "crash.h"

#include "menubar.h"

#include <cwctype>

using namespace ui;

// ---------------------------------------------------------------------------------------------
// Panel

bool Panel::CreatePanel(const wchar_t* cls, const wchar_t* title) {
    if (!CreateWindowFor(cls, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, title)) return false;
    SetCloseOnDeactivate(true);
    return true;
}

D2D1_RECT_F Panel::PanelRect() const {
    return D2D1::RectF(kMargin, kMargin, Dw() - kMargin, Dh() - kMargin);
}

void Panel::Resize() {
    scale_ = App::Get().MonitorScale();
    const float wd = PanelW() + 2 * kMargin, hd = PanelH() + 2 * kMargin;
    const int w = static_cast<int>(std::round(wd * scale_)), h = static_cast<int>(std::round(hd * scale_));
    const int m = static_cast<int>(std::round(kMargin * scale_));
    const RECT mon = App::Get().MonitorRect();
    int x = anchor_.x - w + m;
    x = std::min(x, static_cast<int>(mon.right) - w + m - static_cast<int>(8 * scale_));
    x = std::max(x, static_cast<int>(mon.left) - m);
    const int y = anchor_.y + static_cast<int>(6 * scale_) - m;
    SetBounds(x, y, w, h);
    UpdateScale();
    RECT hit = {m, m, w - m, h - m};
    SetHitRects({hit}); // until the first frame; then the rounded panel and its shadow
    UseGlassRegion();
    Repaint();
}

void Panel::OpenAt(POINT anchor) {
    anchor_ = anchor;
    OnOpen();
    Resize();
    Show(true, true);
    AnimateOpen(0.97f, static_cast<float>(W() - kMargin * scale_), kMargin * scale_, 0.18f, -6.0f);
}

void Panel::Close() {
    if (Visible() && !Closing()) AnimateClose(0.98f, 0.12f, -4.0f);
}

bool Panel::OnKey(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    return false;
}

void Panel::DrawPanelGlass(ID2D1DeviceContext* dc) { DrawGlass(dc, cache_, PanelRect(), 16.0f, true, 0.10f); }

// ---------------------------------------------------------------------------------------------
// Control Center

namespace {
enum : int {
    kCcWifi = 1,
    kCcWifiMore = 2,
    kCcBt = 3,
    kCcBtMore = 4,
    kCcNet = 5,
    kCcDnd = 6,
    kCcDark = 7,
    kCcBright = 8,
    kCcVolume = 9,
    kCcMute = 10,
    kCcPrev = 11,
    kCcPlay = 12,
    kCcNext = 13,
    kCcSettings = 14,
    kCcBack = 15,
    kCcWifiToggle = 16,
    kCcWifiSettings = 17,
    kCcDisplayMore = 18,
    kCcSoundMore = 19,
    kCcPlayer = 20,
    kCcBtSettings = 21,
    kCcNight = 22,
    kCcSaver = 23,
    kCcAirplane = 24,
    kCcSoundSettings = 25,
    kCcStage = 26,
    kCcFocusMore = 27,
    kCcSleepSched = 28,
    kCcFocusOff = 29,
    kCcFocus0 = 400,  // + mode
    kCcSpan0 = 420,   // + span
    kCcOut0 = 300,
    kCcNet0 = 100,
    kCcBt0 = 200,
};

void VolumeGlyph(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, D2D1_COLOR_F c) { GVolume(dc, r, c, 1.0f, false); }
void WifiGlyph(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, D2D1_COLOR_F c) { GWifi(dc, r, c, 3); }
} // namespace

bool ControlCenter::Create() { return CreatePanel(L"MacClone.ControlCenter", L"MacClone Control Center"); }

void ControlCenter::OnOpen() {
    crash::Where("opening Control Center");
    page_ = kMain;
    bt_ = bt::Devices();
    bt::Refresh();
    media::Refresh();
    st_ = sys::Get();
    vol_ = st_.volume;
    bright_ = sys::Brightness();
    dnd_ = sys::DoNotDisturb();
    dark_ = sys::AppsDark();
    // Night Light, battery saver and airplane mode: the last values now, fresh ones from a
    // worker thread a moment later (airplane mode asks a Windows service, which can be slow).
    const sys::Quick q = sys::QuickState();
    night_ = q.night;
    saver_ = q.read ? q.saver : sys::BatterySaver();
    airplane_ = q.airplane;
    sys::ReadQuick();
}

void ControlCenter::OnStatus() {
    if (!IsOpen()) return;
    st_ = sys::Get();
    if (!dragVol_) vol_ = st_.volume;
    if (!dragBright_) bright_ = sys::Brightness();
    const sys::Quick q = sys::QuickState();
    if (q.read) {
        night_ = q.night;
        saver_ = q.saver;
        airplane_ = q.airplane;
    }
    Repaint();
}

void ControlCenter::OnNetworks() {
    scanning_ = false;
    nets_ = sys::Networks();
    if (IsOpen() && page_ == kWifi) Resize();
}

void ControlCenter::OnBluetooth() {
    const size_t before = bt_.size();
    bt_ = bt::Devices();
    if (!IsOpen()) return;
    if (page_ == kBt && before != bt_.size()) Resize();
    else Repaint();
}

void ControlCenter::OpenFocus(POINT anchor) {
    OpenAt(anchor);
    page_ = kFocus;
    Resize();
}

void ControlCenter::DrawFocusPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p) {
    const auto& th = Th();
    App& app = App::Get();
    const int fm = app.FocusMode();
    const time_t now = time(nullptr);
    float y = p.top;
    PageHeader(dc, p, L"Focus");
    y += 34 + 8;
    dc->FillRectangle(D2D1::RectF(p.left, y - 5, p.right, y - 4.5f), Gfx::Get().Brush(th.separator));
    // The four Focuses; the one that's on is filled, with when it ends.
    for (int m = focus::kDnd; m <= focus::kSleep; ++m) {
        const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 36);
        Row(dc, kCcFocus0 + m, r, 8);
        const float cx = r.left + 18, cy = (r.top + r.bottom) / 2;
        const float on = mc::Clamp(Spring(kCcFocus0 + 5000 + m, fm == m ? 1.0f : 0.0f, 20.0f), 0, 1);
        const D2D1_COLOR_F off = th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f);
        D2D1_COLOR_F fill = off;
        fill.r = mc::Lerp(off.r, th.accent.r, on);
        fill.g = mc::Lerp(off.g, th.accent.g, on);
        fill.b = mc::Lerp(off.b, th.accent.b, on);
        fill.a = mc::Lerp(off.a, 1.0f, on);
        FillCircle(dc, cx, cy, 13, fill);
        focus::Glyph(dc, D2D1::RectF(cx - 7, cy - 7, cx + 7, cy + 7), on > 0.5f ? th.onAccent : th.text, m);
        Text(dc, focus::Name(m), D2D1::RectF(r.left + 40, r.top, r.right - 110, r.bottom), 12.5f, th.text, ui::kLeft,
             fm == m ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        if (fm == m) Text(dc, focus::UntilText(app.FocusUntil(), now), D2D1::RectF(r.right - 140, r.top, r.right - 10, r.bottom), 11.0f, th.text2, ui::kRight);
        y += 38;
    }
    y += 8;
    // How long: three chips, for the Focus that's on (or Do Not Disturb when none is).
    {
        const bool evening = focus::EveningLeft(now);
        const std::wstring labels[3] = {mc::T(L"1 jam", L"1 hour"),
                                        evening ? mc::T(L"Sampai sore", L"Until evening") : mc::T(L"Sampai besok", L"Until morning"),
                                        mc::T(L"Sampai dimatikan", L"Until off")};
        const int spans[3] = {focus::kHour, evening ? focus::kEvening : focus::kMorning, focus::kForever};
        const float gap = 6, w = (p.right - p.left - 2 * gap) / 3;
        for (int i = 0; i < 3; ++i) {
            const D2D1_RECT_F c = D2D1::RectF(p.left + i * (w + gap), y, p.left + i * (w + gap) + w, y + 30);
            const int id = kCcSpan0 + spans[i];
            HitArea(id, c);
            const bool hot = Hover(id);
            FillRR(dc, c, 9, th.dark ? Rgba(255, 255, 255, hot ? 0.16f : 0.09f) : Rgba(255, 255, 255, hot ? 0.7f : 0.45f));
            Text(dc, labels[i], Inset(c, 4, 0), 11.5f, th.text, ui::kCenter);
        }
        y += 36;
    }
    if (fm != focus::kOff) {
        y += 8;
        const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
        Row(dc, kCcFocusOff, r, 8);
        Text(dc, mc::T(L"Matikan Focus", L"Turn Off Focus"), Inset(r, 10, 0), 12.5f, th.text);
        y += 30;
    }
    y += 10;
    // Sleep at night, by itself.
    {
        const Config& c = app.Cfg();
        wchar_t times[48];
        swprintf(times, 48, L"%02d:%02d–%02d:%02d", c.sleepFrom / 60, c.sleepFrom % 60, c.sleepTo / 60, c.sleepTo % 60);
        Text(dc, mc::T(L"Tidur otomatis ", L"Sleep every night ") + std::wstring(times), D2D1::RectF(p.left + 10, y, p.right - 56, y + 30), 12.0f,
             th.text);
        Toggle(dc, kCcSleepSched, D2D1::RectF(p.right - 42, y + 6, p.right - 4, y + 24), c.sleepSchedule);
    }
}

void ControlCenter::OpenPageForTest(int page) {
    page_ = page;
    bt_ = bt::Devices();
    outs_ = sys::AudioOutputs();
    Resize();
}

bool ControlCenter::ExtraAnimating() {
    if (!IsOpen()) return false;
    if (page_ == kBt) return std::any_of(bt_.begin(), bt_.end(), [](const bt::Device& d) { return d.busy; });
    return page_ == kMain && playing_;
}

float ControlCenter::PanelH() {
    if (page_ == kBt) {
        const size_t n = std::min<size_t>(bt_.size(), 8);
        return 12 + 34 + 8 + (n ? n * 40.0f : 52.0f) + 8 + 36 + 8;
    }
    if (page_ == kWifi) {
        const size_t n = std::min<size_t>(nets_.size(), 9);
        return 12 + 34 + 8 + (n ? n * 32.0f : 40.0f) + 8 + 36 + 8;
    }
    if (page_ == kFocus) {
        const bool on = App::Get().FocusMode() != focus::kOff;
        return 12 + 34 + 8 + 4 * 38.0f + 8 + 36 + (on ? 8 + 30 : 0) + 10 + 30 + 8;
    }
    if (page_ == kSound) {
        const size_t n = std::min<size_t>(outs_.size(), 8);
        return 12 + 34 + 8 + (n ? n * 38.0f : 40.0f) + 8 + 36 + 8;
    }
    return 12 + 136 + 10 + kSwitchH + 10 + kStageH + 10 + 64 + 10 + 64 + 10 + kMusicH + 10 + 30 + 6;
}

void ControlCenter::Tile(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    FillRR(dc, r, 14, th.dark ? Rgba(255, 255, 255, 0.09f) : Rgba(255, 255, 255, 0.45f));
    StrokeRR(dc, r, 14, th.dark ? Rgba(255, 255, 255, 0.08f) : Rgba(0, 0, 0, 0.05f));
}

void ControlCenter::Circle(ID2D1DeviceContext* dc, int id, float cx, float cy, float d, bool on,
                           void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F), bool enabled) {
    const auto& th = Th();
    const D2D1_RECT_F r = D2D1::RectF(cx - d / 2, cy - d / 2, cx + d / 2, cy + d / 2);
    if (enabled) HitArea(id, r);
    const float t = mc::Clamp(Spring(id + 90000, on ? 1.0f : 0.0f, 22.0f), 0, 1);
    D2D1_COLOR_F off = th.dark ? Rgba(255, 255, 255, 0.16f) : Rgba(0, 0, 0, 0.09f);
    D2D1_COLOR_F c = off;
    c.r = mc::Lerp(off.r, th.accent.r, t);
    c.g = mc::Lerp(off.g, th.accent.g, t);
    c.b = mc::Lerp(off.b, th.accent.b, t);
    c.a = mc::Lerp(off.a, 1.0f, t);
    if (!enabled) c = Alpha(off, 0.5f);
    FillCircle(dc, cx, cy, d / 2 - (Pressed(id) ? 1.0f : 0.0f), c);
    const float g = d * 0.52f;
    D2D1_COLOR_F gc = t > 0.5f ? th.onAccent : th.text;
    if (!enabled) gc = th.text3;
    glyph(dc, D2D1::RectF(cx - g / 2, cy - g / 2, cx + g / 2, cy + g / 2), gc);
}

void ControlCenter::DrawUI(ID2D1DeviceContext* dc) {
    crash::Where("drawing Control Center");
    DrawPanelGlass(dc);
    const D2D1_RECT_F p = Inset(PanelRect(), 12, 12);
    if (page_ == kWifi) DrawWifiPage(dc, p);
    else if (page_ == kBt) DrawBtPage(dc, p);
    else if (page_ == kSound) DrawSoundPage(dc, p);
    else if (page_ == kFocus) DrawFocusPage(dc, p);
    else DrawMain(dc, p);
}

void ControlCenter::DrawMain(ID2D1DeviceContext* dc, const D2D1_RECT_F& p) {
    const auto& th = Th();
    const float W = p.right - p.left;
    const float half = (W - 10) / 2;
    float y = p.top;

    // Connectivity block: Wi-Fi, Bluetooth, network.
    {
        const D2D1_RECT_F blk = D2D1::RectF(p.left, y, p.left + half, y + 136);
        Tile(dc, blk);
        const float rowH = 136.0f / 3;
        struct Line {
            int circle, more;
            const wchar_t* name;
            std::wstring sub;
            bool on, enabled;
            void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F);
        };
        std::wstring wifiSub = !st_.wifiAdapter ? mc::T(L"Tidak ada", L"Not available")
                               : !st_.wifiOn    ? mc::T(L"Mati", L"Off")
                               : st_.wifiConnected ? st_.ssid
                                                   : mc::T(L"Tidak terhubung", L"Not connected");
        // Bluetooth shows the device that is connected, like the Mac ("AirPods Pro").
        std::wstring btSub = st_.bluetooth < 0 ? mc::T(L"Tidak ada", L"Not available")
                             : st_.bluetooth > 0 ? mc::T(L"Nyala", L"On")
                                                 : mc::T(L"Mati", L"Off");
        {
            int on = 0;
            for (const auto& d : bt_)
                if (d.connected) {
                    if (!on) btSub = d.name;
                    ++on;
                }
            if (on > 1) btSub += L" +" + std::to_wstring(on - 1);
        }
        std::wstring netSub = st_.ethernet ? mc::T(L"Kabel terhubung", L"Cable connected") : mc::T(L"Pengaturan", L"Settings");
        Line lines[3] = {
            {kCcWifi, kCcWifiMore, L"Wi-Fi", wifiSub, st_.wifiOn, st_.wifiAdapter, WifiGlyph},
            {kCcBt, kCcBtMore, L"Bluetooth", btSub, st_.bluetooth > 0 || std::any_of(bt_.begin(), bt_.end(), [](const bt::Device& d) { return d.connected; }), true, GBluetooth},
            {kCcNet, kCcNet, mc::T(L"Jaringan", L"Network"), netSub, st_.ethernet, true, GGlobe},
        };
        for (int i = 0; i < 3; ++i) {
            const Line& l = lines[i];
            const float cy = y + rowH * i + rowH / 2;
            const D2D1_RECT_F row = D2D1::RectF(blk.left + 44, y + rowH * i + 4, blk.right - 4, y + rowH * (i + 1) - 4);
            if (l.more != l.circle || true) {
                HitArea(l.more, row);
                if (Hover(l.more)) FillRR(dc, row, 8, th.hover);
            }
            Circle(dc, l.circle, blk.left + 24, cy, 30, l.on, l.glyph, l.enabled);
            Text(dc, l.name, D2D1::RectF(row.left + 4, cy - 15, row.right - 4, cy + 1), 12.5f, th.text, ui::kLeft,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(dc, l.sub, D2D1::RectF(row.left + 4, cy, row.right - 4, cy + 15), 11.0f, th.text2);
        }
    }
    // Right column: Do Not Disturb, dark mode.
    {
        const float x0 = p.left + half + 10;
        const D2D1_RECT_F a = D2D1::RectF(x0, y, p.right, y + 63);
        const D2D1_RECT_F b = D2D1::RectF(x0, y + 73, p.right, y + 136);
        Tile(dc, a);
        Tile(dc, b);
        // Focus: the circle turns it on or off, the rest of the tile opens the choices.
        HitArea(kCcFocusMore, a);
        HitArea(kCcDark, b);
        const int fm = App::Get().FocusMode();
        const bool fon = fm != focus::kOff || dnd_;
        {
            const float cx = a.left + 24, cy = (a.top + a.bottom) / 2;
            Circle(dc, kCcDnd, cx, cy, 30, fon, GMoon);
            if (fm != focus::kOff && fm != focus::kDnd) {
                // Draw the Focus's own symbol over the moon's place.
                const D2D1_COLOR_F gc = th.onAccent;
                FillCircle(dc, cx, cy, 15 - (Pressed(kCcDnd) ? 1.0f : 0.0f), th.accent);
                focus::Glyph(dc, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8), gc, fm);
            }
        }
        Text(dc, fm != focus::kOff ? focus::Name(fm) : L"Focus", D2D1::RectF(a.left + 46, a.top + 14, a.right - 6, a.top + 31), 12.5f,
             th.text, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, fm != focus::kOff ? focus::UntilText(App::Get().FocusUntil(), time(nullptr)) : (dnd_ ? mc::T(L"Nyala", L"On") : mc::T(L"Mati", L"Off")),
             D2D1::RectF(a.left + 46, a.top + 31, a.right - 6, a.top + 47), 11.0f, th.text2);
        Circle(dc, kCcDark, b.left + 24, (b.top + b.bottom) / 2, 30, dark_, dark_ ? GMoon : GSun);
        Text(dc, mc::T(L"Mode Gelap", L"Dark Mode"), D2D1::RectF(b.left + 46, b.top + 14, b.right - 6, b.top + 31), 12.5f, th.text,
             ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, dark_ ? mc::T(L"Nyala", L"On") : mc::T(L"Mati", L"Off"), D2D1::RectF(b.left + 46, b.top + 31, b.right - 6, b.top + 47),
             11.0f, th.text2);
    }
    y += 136 + 10;

    // Night Light, battery saver, airplane mode: three small switches in a row.
    {
        const float w = (W - 20) / 3;
        struct Sw {
            int id;
            const wchar_t* name;
            int state;
            void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F);
        };
        const Sw sw[3] = {
            {kCcNight, mc::T(L"Cahaya Malam", L"Night Light"), night_, GSun},
            {kCcSaver, mc::T(L"Hemat Baterai", L"Battery Saver"), saver_, GLeaf},
            {kCcAirplane, mc::T(L"Mode Pesawat", L"Airplane Mode"), airplane_, GAirplane},
        };
        for (int i = 0; i < 3; ++i) {
            const D2D1_RECT_F t = D2D1::RectF(p.left + i * (w + 10), y, p.left + i * (w + 10) + w, y + kSwitchH);
            Tile(dc, t);
            HitArea(sw[i].id, t);
            if (Hover(sw[i].id)) FillRR(dc, t, 14, th.hover);
            const float cx = (t.left + t.right) / 2;
            Circle(dc, sw[i].id, cx, t.top + 26, 30, sw[i].state > 0, sw[i].glyph);
            Text(dc, sw[i].name, D2D1::RectF(t.left + 2, t.top + 46, t.right - 2, t.top + 62), 11.0f, th.text, ui::kCenter,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD);
            const wchar_t* sub = sw[i].state > 0 ? mc::T(L"Nyala", L"On")
                                 : sw[i].state == 0 ? mc::T(L"Mati", L"Off")
                                 : sw[i].id == kCcSaver ? mc::T(L"Tanpa baterai", L"No battery")
                                                        : mc::T(L"Pengaturan", L"Settings");
            Text(dc, sub, D2D1::RectF(t.left + 2, t.top + 60, t.right - 2, t.bottom - 2), 10.0f, th.text2, ui::kCenter);
        }
    }
    y += kSwitchH + 10;

    // Stage Manager: a wide switch, like the Mac's.
    {
        const bool on = App::Get().StageManagerOn();
        const D2D1_RECT_F t = D2D1::RectF(p.left, y, p.right, y + kStageH);
        Tile(dc, t);
        HitArea(kCcStage, t);
        if (Hover(kCcStage)) FillRR(dc, t, 14, th.hover);
        const float cy = (t.top + t.bottom) / 2;
        Circle(dc, kCcStage, t.left + 24, cy, 30, on, GStage);
        Text(dc, L"Stage Manager", D2D1::RectF(t.left + 46, cy - 15, t.right - 10, cy + 1), 12.5f, th.text, ui::kLeft,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, on ? mc::T(L"Nyala", L"On") : mc::T(L"Mati", L"Off"), D2D1::RectF(t.left + 46, cy, t.right - 10, cy + 15), 11.0f,
             th.text2);
    }
    y += kStageH + 10;

    // Display.
    {
        const D2D1_RECT_F t = D2D1::RectF(p.left, y, p.right, y + 64);
        Tile(dc, t);
        Text(dc, mc::T(L"Layar", L"Display"), D2D1::RectF(t.left + 14, t.top + 8, t.right - 14, t.top + 26), 12.5f, th.text,
             ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const D2D1_RECT_F more = D2D1::RectF(t.right - 34, t.top + 6, t.right - 8, t.top + 28);
        HitArea(kCcDisplayMore, more);
        GChevron(dc, Inset(more, 7, 5), Hover(kCcDisplayMore) ? th.text : th.text2, 0);
        const D2D1_RECT_F s = D2D1::RectF(t.left + 12, t.top + 32, t.right - 12, t.top + 56);
        if (bright_ >= 0) {
            Slider(dc, kCcBright, s, bright_, GSun, true);
        } else {
            FillRR(dc, s, 12, th.dark ? Rgba(255, 255, 255, 0.07f) : Rgba(0, 0, 0, 0.05f));
            Text(dc, sys::BrightnessSupported() ? mc::T(L"Membaca kecerahan…", L"Reading brightness…")
                                                : mc::T(L"Layar ini tidak bisa diatur dari sini", L"This screen can't be adjusted here"),
                 s, 11.5f, th.text3, ui::kCenter);
        }
    }
    y += 64 + 10;

    // Sound.
    {
        const D2D1_RECT_F t = D2D1::RectF(p.left, y, p.right, y + 64);
        Tile(dc, t);
        Text(dc, mc::T(L"Suara", L"Sound"), D2D1::RectF(t.left + 14, t.top + 8, t.right - 14, t.top + 26), 12.5f, th.text,
             ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const D2D1_RECT_F more = D2D1::RectF(t.right - 34, t.top + 6, t.right - 8, t.top + 28);
        HitArea(kCcSoundMore, more);
        GChevron(dc, Inset(more, 7, 5), Hover(kCcSoundMore) ? th.text : th.text2, 0);
        const D2D1_RECT_F s = D2D1::RectF(t.left + 12, t.top + 32, t.right - 12, t.top + 56);
        if (st_.hasAudio) {
            Slider(dc, kCcVolume, s, st_.muted ? 0.0f : vol_, VolumeGlyph, true);
            // The speaker at the left end mutes.
            const D2D1_RECT_F mute = D2D1::RectF(s.left, s.top, s.left + 26, s.bottom);
            HitArea(kCcMute, mute);
        } else {
            FillRR(dc, s, 12, th.dark ? Rgba(255, 255, 255, 0.07f) : Rgba(0, 0, 0, 0.05f));
            Text(dc, mc::T(L"Tidak ada perangkat suara", L"No sound device"), s, 11.5f, th.text3, ui::kCenter);
        }
    }
    y += 64 + 10;

    // Music: the song Windows reports as playing, with its album art.
    {
        const D2D1_RECT_F t = D2D1::RectF(p.left, y, p.right, y + kMusicH);
        Tile(dc, t);
        const media::NowPlaying n = media::Current();
        media::Touch();
        const D2D1_RECT_F art = D2D1::RectF(t.left + 10, t.top + 10, t.left + 10 + kMusicH - 20, t.bottom - 10);
        glass::Glass::DrawShadow(dc, art, 9, 6, th.dark ? 0.35f : 0.15f);
        art_.Update(dc);
        mediaui::DrawArt(dc, art_, art, 9);
        const float x0 = art.right + 12;
        const float ctl = t.right - 100;
        // The pop-out button opens the music popup.
        const D2D1_RECT_F pop = D2D1::RectF(t.right - 30, t.top + 6, t.right - 8, t.top + 28);
        HitArea(kCcPlayer, pop);
        if (Hover(kCcPlayer)) FillCircle(dc, (pop.left + pop.right) / 2, (pop.top + pop.bottom) / 2, 11, th.hover);
        {
            const D2D1_COLOR_F c = th.text2;
            const float cx = (pop.left + pop.right) / 2, cy = (pop.top + pop.bottom) / 2;
            StrokeRR(dc, D2D1::RectF(cx - 6, cy - 5, cx + 6, cy + 5), 2.5f, c, 1.3f);
            FillRR(dc, D2D1::RectF(cx + 0.5f, cy + 0.5f, cx + 4.5f, cy + 3.5f), 1, c);
        }
        Text(dc, n.has ? (n.title.empty() ? L"Unknown song" : n.title) : mc::T(L"Tidak Ada yang Diputar", L"Not Playing"),
             D2D1::RectF(x0, t.top + 12, t.right - 34, t.top + 30), 13.0f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, n.has ? n.artist : mc::T(L"Putar musik di app apa saja", L"Play music in any app"),
             D2D1::RectF(x0, t.top + 29, t.right - 34, t.top + 46), 11.5f, th.text2);
        // Bars that dance while music plays, like the Mac's now-playing icon.
        if (bars_.Step(FrameDt(), FrameTime(), n.playing, false) && n.playing) playing_ = true;
        else playing_ = n.playing;
        mediaui::DrawBars(dc, bars_, D2D1::RectF(x0 + 1, t.bottom - 31, x0 + 27, t.bottom - 11), 4, art_.bmp ? art_.tint : th.accent, false);
        const float cx = ctl, cy = t.bottom - 19;
        const int ids[3] = {kCcPrev, kCcPlay, kCcNext};
        for (int i = 0; i < 3; ++i) {
            const D2D1_RECT_F b = D2D1::RectF(cx + i * 32 - 14, cy - 14, cx + i * 32 + 14, cy + 14);
            HitArea(ids[i], b);
            if (Hover(ids[i])) FillCircle(dc, (b.left + b.right) / 2, cy, 14, th.hover);
            const D2D1_RECT_F g = Inset(b, 7, 7);
            if (i == 0) GNext(dc, g, th.text, true);
            else if (i == 1) {
                if (n.has && n.playing) GPause(dc, Inset(g, 1, 0), th.text);
                else if (n.has) GPlay(dc, D2D1::RectF(g.left + 1.5f, g.top, g.right + 1.5f, g.bottom), th.text);
                else {
                    GPlay(dc, D2D1::RectF(g.left - 1, g.top, g.left + 7, g.bottom), th.text);
                    GPause(dc, D2D1::RectF(g.left + 6, g.top, g.right + 1, g.bottom), th.text);
                }
            } else GNext(dc, g, th.text, false);
        }
    }
    y += kMusicH + 10;

    // Footer.
    {
        const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
        Row(dc, kCcSettings, r, 8);
        Text(dc, mc::T(L"Pengaturan MacClone…", L"MacClone Settings…"), Inset(r, 10, 0), 12.5f, th.text);
    }
}

void ControlCenter::PageHeader(ID2D1DeviceContext* dc, const D2D1_RECT_F& p, const wchar_t* title) {
    const auto& th = Th();
    const D2D1_RECT_F back = D2D1::RectF(p.left, p.top, p.left + 30, p.top + 30);
    HitArea(kCcBack, back);
    if (Hover(kCcBack)) FillCircle(dc, back.left + 15, back.top + 15, 14, th.hover);
    GChevron(dc, Inset(back, 9, 8), th.text, 2);
    Text(dc, title, D2D1::RectF(p.left + 36, p.top, p.right - 60, p.top + 30), 15.0f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_BOLD);
}

void ControlCenter::DrawBtPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p) {
    const auto& th = Th();
    float y = p.top;
    PageHeader(dc, p, L"Bluetooth");
    y += 34 + 8;
    dc->FillRectangle(D2D1::RectF(p.left, y - 5, p.right, y - 4.5f), Gfx::Get().Brush(th.separator));
    if (bt_.empty()) {
        Text(dc, st_.bluetooth < 0 ? mc::T(L"Bluetooth tidak tersedia di PC ini", L"This PC has no Bluetooth")
                                   : mc::T(L"Belum ada perangkat yang dipasangkan", L"No paired devices yet"),
             D2D1::RectF(p.left, y, p.right, y + 52), 12.5f, th.text2, ui::kCenter);
        y += 52;
    } else {
        const float now = static_cast<float>(FrameTime());
        const size_t n = std::min<size_t>(bt_.size(), 8);
        for (size_t i = 0; i < n; ++i) {
            const bt::Device& d = bt_[i];
            const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 38);
            Row(dc, kCcBt0 + static_cast<int>(i), r, 8);
            const float cx = r.left + 19, cy = (r.top + r.bottom) / 2;
            // The circle fills with the accent as the device connects.
            const float on = mc::Clamp(Spring(kCcBt0 + 5000 + static_cast<int>(i), d.connected ? 1.0f : 0.0f, 18.0f), 0, 1);
            const D2D1_COLOR_F off = th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f);
            D2D1_COLOR_F fill = off;
            fill.r = mc::Lerp(off.r, th.accent.r, on);
            fill.g = mc::Lerp(off.g, th.accent.g, on);
            fill.b = mc::Lerp(off.b, th.accent.b, on);
            fill.a = mc::Lerp(off.a, 1.0f, on);
            FillCircle(dc, cx, cy, 14, fill);
            GDeviceKind(dc, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8), on > 0.5f ? th.onAccent : th.text, static_cast<int>(d.kind));
            if (d.busy) ArcStroke(dc, cx, cy, 17, -now * 360.0f, -now * 360.0f + 250.0f, th.accent, 2.0f);
            std::wstring sub = d.busy ? (d.connected ? mc::T(L"Memutuskan…", L"Disconnecting…") : mc::T(L"Menghubungkan…", L"Connecting…"))
                               : d.connected ? mc::T(L"Terhubung", L"Connected")
                                             : bt::KindName(d.kind);
            if (!d.busy && d.connected && d.battery >= 0) sub += L" · " + std::to_wstring(d.battery) + L"%";
            Text(dc, d.name, D2D1::RectF(r.left + 42, r.top + 3, r.right - 8, r.top + 20), 13.0f, th.text, ui::kLeft,
                 d.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            Text(dc, sub, D2D1::RectF(r.left + 42, r.top + 19, r.right - 8, r.bottom - 2), 11.0f, th.text2);
            y += 40;
        }
    }
    y += 8;
    const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
    Row(dc, kCcBtSettings, r, 8);
    Text(dc, mc::T(L"Pengaturan Bluetooth…", L"Bluetooth Settings…"), Inset(r, 10, 0), 12.5f, th.text);
}

void ControlCenter::DrawSoundPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p) {
    const auto& th = Th();
    float y = p.top;
    PageHeader(dc, p, mc::T(L"Output Suara", L"Sound Output"));
    y += 34 + 8;
    dc->FillRectangle(D2D1::RectF(p.left, y - 5, p.right, y - 4.5f), Gfx::Get().Brush(th.separator));
    if (outs_.empty()) {
        Text(dc, mc::T(L"Tidak ada perangkat suara", L"No sound device"), D2D1::RectF(p.left, y, p.right, y + 40), 12.5f, th.text2,
             ui::kCenter);
        y += 40;
    } else {
        const size_t n = std::min<size_t>(outs_.size(), 8);
        for (size_t i = 0; i < n; ++i) {
            const sys::AudioOut& o = outs_[i];
            const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 36);
            Row(dc, kCcOut0 + static_cast<int>(i), r, 8);
            const float cx = r.left + 18, cy = (r.top + r.bottom) / 2;
            const float on = mc::Clamp(Spring(kCcOut0 + 5000 + static_cast<int>(i), o.isDefault ? 1.0f : 0.0f, 20.0f), 0, 1);
            const D2D1_COLOR_F off = th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f);
            D2D1_COLOR_F fill = off;
            fill.r = mc::Lerp(off.r, th.accent.r, on);
            fill.g = mc::Lerp(off.g, th.accent.g, on);
            fill.b = mc::Lerp(off.b, th.accent.b, on);
            fill.a = mc::Lerp(off.a, 1.0f, on);
            FillCircle(dc, cx, cy, 13, fill);
            // Headphones for anything that sounds like them, a speaker for the rest.
            std::wstring low = o.name;
            for (auto& ch : low) ch = static_cast<wchar_t>(towlower(ch));
            const bool phones = low.find(L"headphone") != std::wstring::npos || low.find(L"headset") != std::wstring::npos ||
                                low.find(L"airpods") != std::wstring::npos || low.find(L"buds") != std::wstring::npos;
            const D2D1_RECT_F g = D2D1::RectF(cx - 7.5f, cy - 7.5f, cx + 7.5f, cy + 7.5f);
            const D2D1_COLOR_F gc = on > 0.5f ? th.onAccent : th.text;
            if (phones) GHeadphones(dc, g, gc);
            else GVolume(dc, g, gc, 1.0f, false);
            Text(dc, o.name, D2D1::RectF(r.left + 40, r.top, r.right - 28, r.bottom), 12.5f, th.text, ui::kLeft,
                 o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            if (o.isDefault) GCheck(dc, D2D1::RectF(r.right - 22, cy - 6, r.right - 10, cy + 6), th.accent);
            y += 38;
        }
    }
    y += 8;
    const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
    Row(dc, kCcSoundSettings, r, 8);
    Text(dc, mc::T(L"Pengaturan Suara…", L"Sound Settings…"), Inset(r, 10, 0), 12.5f, th.text);
}

void ControlCenter::DrawWifiPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p) {
    const auto& th = Th();
    float y = p.top;
    PageHeader(dc, p, L"Wi-Fi");
    Toggle(dc, kCcWifiToggle, D2D1::RectF(p.right - 42, y + 6, p.right, y + 24), st_.wifiOn);
    y += 34 + 8;
    dc->FillRectangle(D2D1::RectF(p.left, y - 5, p.right, y - 4.5f), Gfx::Get().Brush(th.separator));
    if (!st_.wifiOn) {
        Text(dc, mc::T(L"Wi-Fi mati", L"Wi-Fi is off"), D2D1::RectF(p.left, y, p.right, y + 40), 12.5f, th.text2, ui::kCenter);
        y += 40;
    } else if (nets_.empty()) {
        Text(dc, scanning_ ? mc::T(L"Mencari jaringan…", L"Looking for networks…") : mc::T(L"Tidak ada jaringan", L"No networks"),
             D2D1::RectF(p.left, y, p.right, y + 40), 12.5f, th.text2, ui::kCenter);
        y += 40;
    } else {
        const size_t n = std::min<size_t>(nets_.size(), 9);
        for (size_t i = 0; i < n; ++i) {
            const auto& net = nets_[i];
            const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
            Row(dc, kCcNet0 + static_cast<int>(i), r, 8);
            const D2D1_RECT_F dot = D2D1::RectF(r.left + 6, r.top + 4, r.left + 28, r.top + 26);
            FillCircle(dc, (dot.left + dot.right) / 2, (dot.top + dot.bottom) / 2, 11,
                       net.connected ? th.accent : (th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f)));
            GWifi(dc, Inset(dot, 5, 5), net.connected ? th.onAccent : th.text, std::max(1, net.bars));
            Text(dc, net.ssid, D2D1::RectF(r.left + 36, r.top, r.right - 30, r.bottom), 13.0f, th.text, ui::kLeft,
                 net.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            if (net.secured) {
                // A small padlock.
                const float lx = r.right - 20, ly = r.top + 9;
                StrokeRR(dc, D2D1::RectF(lx + 2, ly, lx + 8, ly + 7), 3, th.text3, 1.3f);
                FillRR(dc, D2D1::RectF(lx, ly + 5, lx + 10, ly + 13), 2, th.text3);
            }
            y += 32;
        }
    }
    y += 8;
    const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
    Row(dc, kCcWifiSettings, r, 8);
    Text(dc, mc::T(L"Pengaturan Wi-Fi…", L"Wi-Fi Settings…"), Inset(r, 10, 0), 12.5f, th.text);
}

void ControlCenter::OnClick(int id) {
    switch (id) {
    case kCcWifi:
    case kCcWifiToggle:
        if (!sys::SetWifiOn(!st_.wifiOn)) {
            Close();
            sys::OpenSettingsPage(L"ms-settings:network-wifi");
            return;
        }
        st_.wifiOn = !st_.wifiOn;
        if (st_.wifiOn) {
            scanning_ = true;
            sys::ScanWifi();
        } else nets_.clear();
        sys::Refresh();
        if (page_ == kWifi) Resize();
        return;
    case kCcWifiMore:
        if (!st_.wifiAdapter) {
            Close();
            sys::OpenSettingsPage(L"ms-settings:network");
            return;
        }
        page_ = kWifi;
        nets_ = sys::Networks();
        scanning_ = true;
        sys::ScanWifi();
        Resize();
        return;
    case kCcBack:
        page_ = kMain;
        Resize();
        return;
    case kCcWifiSettings:
        Close();
        sys::OpenSettingsPage(L"ms-settings:network-wifi");
        return;
    case kCcBt:
        // Windows has no public switch for the Bluetooth radio that works without extra
        // runtime pieces, so the round button opens its settings page.
        Close();
        sys::OpenSettingsPage(L"ms-settings:bluetooth");
        return;
    case kCcBtMore:
        // The row opens the device list, like the Mac.
        page_ = kBt;
        bt_ = bt::Devices();
        bt::Refresh();
        Resize();
        return;
    case kCcBtSettings:
        Close();
        sys::OpenSettingsPage(L"ms-settings:bluetooth");
        return;
    case kCcNet:
        Close();
        sys::OpenSettingsPage(L"ms-settings:network");
        return;
    case kCcDnd:
        // Off when anything is on; otherwise Do Not Disturb until turned off.
        if (App::Get().FocusMode() != focus::kOff) {
            App::Get().SetFocusMode(focus::kOff, focus::kForever);
        } else if (dnd_) {
            sys::SetDoNotDisturb(false); // Windows' own, turned on elsewhere
        } else {
            App::Get().SetFocusMode(focus::kDnd, focus::kForever);
        }
        dnd_ = sys::DoNotDisturb();
        Repaint();
        return;
    case kCcFocusMore:
        page_ = kFocus;
        Resize();
        return;
    case kCcFocusOff:
        App::Get().SetFocusMode(focus::kOff, focus::kForever);
        dnd_ = sys::DoNotDisturb();
        Resize();
        return;
    case kCcSleepSched:
        App::Get().SetSleepSchedule(!App::Get().Cfg().sleepSchedule);
        Repaint();
        return;
    case kCcDark:
        dark_ = !dark_;
        sys::SetDarkMode(dark_);
        return;
    case kCcMute:
        sys::SetMuted(!st_.muted);
        st_.muted = !st_.muted;
        return;
    case kCcPrev:
        media::Send(media::Command::Prev);
        return;
    case kCcPlay:
        media::Send(media::Command::PlayPause);
        return;
    case kCcNext:
        media::Send(media::Command::Next);
        return;
    case kCcPlayer:
        Close();
        App::Get().ToggleMusic(true);
        return;
    case kCcDisplayMore:
        Close();
        sys::OpenSettingsPage(L"ms-settings:display");
        return;
    case kCcSoundMore:
        // Pick where the sound goes, like the Mac's Sound module.
        outs_ = sys::AudioOutputs();
        page_ = kSound;
        Resize();
        return;
    case kCcSoundSettings:
        Close();
        sys::OpenSettingsPage(L"ms-settings:sound");
        return;
    case kCcNight: {
        bool ok = false;
        if (night_ >= 0) crash::Guard("nightlight", L"Night Light switch", [&] { ok = sys::SetNightLight(night_ == 0); });
        if (!ok) {
            Close();
            if (night_ < 0) sys::OpenSettingsPage(L"ms-settings:nightlight");
            return;
        }
        night_ = night_ == 0 ? 1 : 0;
        Repaint();
        return;
    }
    case kCcSaver:
        // Windows lets only its own settings switch battery saver.
        Close();
        sys::OpenSettingsPage(L"ms-settings:batterysaver");
        return;
    case kCcAirplane:
        if (airplane_ < 0) {
            Close();
            sys::OpenSettingsPage(L"ms-settings:network-airplanemode");
            return;
        }
        airplane_ = airplane_ == 0 ? 1 : 0;
        sys::SetAirplaneModeAsync(airplane_ == 1);
        Repaint();
        return;
    case kCcSettings:
        Close();
        App::Get().OpenSettings();
        return;
    case kCcFocus0 + focus::kDnd:
    case kCcFocus0 + focus::kWork:
    case kCcFocus0 + focus::kPersonal:
    case kCcFocus0 + focus::kSleep:
        // A tap on the one that's on turns it off; another one comes on until turned off.
        if (App::Get().FocusMode() == id - kCcFocus0) App::Get().SetFocusMode(focus::kOff, focus::kForever);
        else App::Get().SetFocusMode(id - kCcFocus0, focus::kForever);
        dnd_ = sys::DoNotDisturb();
        Resize();
        return;
    case kCcSpan0 + focus::kHour:
    case kCcSpan0 + focus::kEvening:
    case kCcSpan0 + focus::kMorning:
    case kCcSpan0 + focus::kForever: {
        const int fm = App::Get().FocusMode();
        App::Get().SetFocusMode(fm != focus::kOff ? fm : focus::kDnd, id - kCcSpan0);
        dnd_ = sys::DoNotDisturb();
        Resize();
        return;
    }
    case kCcStage:
        App::Get().SetStageManager(!App::Get().StageManagerOn());
        Repaint();
        return;
    default:
        if (id >= kCcBt0 && id < kCcBt0 + static_cast<int>(bt_.size())) {
            bt::Device& d = bt_[id - kCcBt0];
            if (d.busy) return;
            // Headphones and speakers connect from here; other devices open Windows' settings.
            if (!d.audio || !bt::Toggle(d)) {
                Close();
                sys::OpenSettingsPage(L"ms-settings:bluetooth");
                return;
            }
            d.busy = true;
            Repaint();
            return;
        }
        if (id >= kCcOut0 && id < kCcOut0 + static_cast<int>(outs_.size())) {
            const std::wstring target = outs_[id - kCcOut0].id;
            if (outs_[id - kCcOut0].isDefault) return;
            if (!sys::SetAudioOutput(target)) {
                Close();
                sys::OpenSettingsPage(L"ms-settings:sound");
                return;
            }
            // Show the tick moving at once; Windows confirms a moment later.
            for (auto& o : outs_) o.isDefault = o.id == target;
            Repaint();
            sys::Refresh();
            return;
        }
        if (id >= kCcNet0 && id < kCcNet0 + static_cast<int>(nets_.size())) {
            const sys::Network n = nets_[id - kCcNet0];
            if (n.connected) return;
            if (!sys::Connect(n)) {
                Close();
                sys::OpenSettingsPage(L"ms-settings:network-wifi");
            }
        }
    }
}

void ControlCenter::OnSlide(int id, float t, bool done) {
    if (id == kCcBright) {
        if (t < 0) {
            dragBright_ = false;
            return;
        }
        dragBright_ = !done;
        bright_ = std::max(0.02f, t);
        sys::SetBrightness(bright_);
    } else if (id == kCcVolume) {
        if (t < 0) {
            dragVol_ = false;
            return;
        }
        dragVol_ = !done;
        vol_ = t;
        if (st_.muted && t > 0.01f) {
            sys::SetMuted(false);
            st_.muted = false;
        }
        sys::SetVolume(t);
    }
}

void ControlCenter::OnWheel(float notches) {
    if (page_ != kMain || !st_.hasAudio) return;
    vol_ = mc::Clamp(vol_ + notches * 0.04f, 0, 1);
    sys::SetVolume(vol_);
    Repaint();
}

// ---------------------------------------------------------------------------------------------
// Calendar and notifications

namespace {
const wchar_t* kMonthsId[] = {L"Januari", L"Februari", L"Maret",     L"April",   L"Mei",      L"Juni",
                              L"Juli",    L"Agustus",  L"September", L"Oktober", L"November", L"Desember"};
const wchar_t* kMonthsEn[] = {L"January", L"February", L"March",     L"April",   L"May",      L"June",
                              L"July",    L"August",   L"September", L"October", L"November", L"December"};
const wchar_t* kDayFullId[] = {L"Minggu", L"Senin", L"Selasa", L"Rabu", L"Kamis", L"Jumat", L"Sabtu"};
const wchar_t* kDayFullEn[] = {L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"};
const wchar_t* kDayShortId[] = {L"Min", L"Sen", L"Sel", L"Rab", L"Kam", L"Jum", L"Sab"};
const wchar_t* kDayShortEn[] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};

enum : int { kCalPrev = 1, kCalNext = 2, kCalToday = 3, kCalClear = 4, kCalSettings = 5, kCalLess = 6, kCalGroup0 = 100, kCalGroupClear0 = 200,
             kCalDay0 = 400 };
const int kCalMaxEvents = 5;

// 0 = Sunday.
int DayOfWeek(int y, int m, int d) {
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
int DaysIn(int y, int m) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}
// First day of the week from Windows' regional settings, as 0 = Sunday.
int FirstDay() {
    wchar_t buf[4] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, buf, 4)) {
        const int v = _wtoi(buf); // 0 = Monday ... 6 = Sunday
        return (v + 1) % 7;
    }
    return 1;
}
constexpr size_t kMaxGroups = 4, kMaxOpen = 5;
constexpr float kCardH = 66.0f;
} // namespace

bool CalendarPanel::Create() { return CreatePanel(L"MacClone.Calendar", L"MacClone Calendar"); }

void CalendarPanel::OnOpen() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    year_ = st.wYear;
    month_ = st.wMonth;
    selY_ = st.wYear, selM_ = st.wMonth, selD_ = st.wDay;
}

std::vector<ical::Event> CalendarPanel::SelectedEvents() const {
    if (!App::Get().CalendarLinked()) return {};
    return App::Get().CalFeed().Day(selY_, selM_, selD_);
}

float CalendarPanel::EventsH() const {
    if (!App::Get().CalendarLinked()) return 0;
    const size_t n = std::min<size_t>(SelectedEvents().size(), kCalMaxEvents);
    return 28 + std::max<size_t>(n, 1) * 24 + 12;
}

void CalendarPanel::Refresh() {
    if (IsOpen()) Resize();
}

float CalendarPanel::PanelH() {
    return 14 + 44 + 10 + 34 + 24 + 6 * 34 + 14 + EventsH() + 30 + Notices(nullptr, D2D1::RectF(0, 0, 272, 0), 0) + 8 + 30 + 8;
}

std::vector<NoticeGroup> CalendarPanel::Groups() {
    auto g = GroupNotices(App::Get().Notices());
    if (!expanded_.empty() && std::none_of(g.begin(), g.end(), [&](const NoticeGroup& x) { return x.key == expanded_; }))
        expanded_.clear();
    if (g.size() > kMaxGroups) g.resize(kMaxGroups);
    return g;
}

ID2D1Bitmap1* CalendarPanel::GroupIcon(const NoticeGroup& g) {
    Icon& ic = icons_[g.key];
    const uint64_t gen = Gfx::Get().Generation();
    if (ic.gen != gen) {
        ic = Icon{};
        ic.gen = gen;
    }
    if (!ic.bmp && !ic.tried) {
        ic.tried = true;
        for (const Notice* n : g.items)
            if (!n->icon.Empty()) {
                ic.bmp = Gfx::Get().MakeBitmap(n->icon);
                break;
            }
    }
    return ic.bmp.Get();
}

float CalendarPanel::Notices(ID2D1DeviceContext* dc, const D2D1_RECT_F& p, float y) {
    const auto groups = Groups();
    const float top = y;
    if (groups.empty()) {
        if (dc)
            Text(dc, mc::T(L"Tidak ada notifikasi", L"No notifications"), D2D1::RectF(p.left, y, p.right, y + 36), 12.5f, Th().text3,
                 ui::kCenter);
        return 44;
    }
    const bool id = mc::Indonesian();
    const auto& th = Th();
    const D2D1_COLOR_F cardFill = th.dark ? Rgba(255, 255, 255, 0.08f) : Rgba(255, 255, 255, 0.5f);
    // One notice: the app's icon and name, the time, then the title and text.
    auto card = [&](const NoticeGroup& g, const Notice& nt, const D2D1_RECT_F& r, int hit, int count) {
        FillRR(dc, r, 13, cardFill);
        if (hit) {
            HitArea(hit, r);
            if (Hover(hit)) FillRR(dc, r, 13, th.hover);
        }
        const D2D1_RECT_F ib = D2D1::RectF(r.left + 10, r.top + 8, r.left + 26, r.top + 24);
        if (ID2D1Bitmap1* b = GroupIcon(g)) dc->DrawBitmap(b, ib, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        else {
            FillRR(dc, ib, 4, th.accent);
            GLogo(dc, Inset(ib, 3, 3), th.onAccent);
        }
        std::wstring head = g.app;
        if (count > 1) head += L" · " + std::to_wstring(count);
        Text(dc, head, D2D1::RectF(ib.right + 6, r.top + 7, r.right - 58, r.top + 25), 11.0f, th.text2, ui::kLeft,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        wchar_t t[16];
        swprintf(t, 16, id ? L"%02d.%02d" : L"%02d:%02d", nt.when.wHour, nt.when.wMinute);
        Text(dc, t, D2D1::RectF(r.right - 56, r.top + 7, r.right - 10, r.top + 25), 11.0f, th.text3, ui::kRight);
        Text(dc, nt.title, D2D1::RectF(r.left + 10, r.top + 26, r.right - 10, r.top + 44), 12.5f, th.text, ui::kLeft,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, nt.body, D2D1::RectF(r.left + 10, r.top + 43, r.right - 10, r.bottom - 6), 11.5f, th.text2);
    };
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const NoticeGroup& g = groups[gi];
        const int n = static_cast<int>(g.items.size());
        if (g.key == expanded_ && n > 1) {
            // Spread out: a header with "Show less" and a clear button, then each notice.
            if (dc) {
                Text(dc, g.app, D2D1::RectF(p.left + 2, y, p.right - 120, y + 24), 13.0f, th.text, ui::kLeft,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD);
                const D2D1_RECT_F less = D2D1::RectF(p.right - 112, y + 1, p.right - 30, y + 23);
                Row(dc, kCalLess, less, 11);
                Text(dc, mc::T(L"Lebih sedikit", L"Show less"), less, 11.5f, th.accent, ui::kCenter);
                const D2D1_RECT_F x = D2D1::RectF(p.right - 24, y + 1, p.right - 2, y + 23);
                HitArea(kCalGroupClear0 + static_cast<int>(gi), x);
                FillCircle(dc, (x.left + x.right) / 2, (x.top + x.bottom) / 2, 10,
                           Hover(kCalGroupClear0 + static_cast<int>(gi)) ? th.hover : cardFill);
                GClose(dc, Inset(x, 7, 7), th.text2);
            }
            y += 28;
            const int shown = std::min<int>(n, static_cast<int>(kMaxOpen));
            // Each card slides down from the stack as it opens; the newest is drawn last, on top.
            for (int i = shown - 1; dc && i >= 0; --i) {
                const float k = mc::Clamp(Spring(70000 + i, 1.0f, 24.0f), 0, 1);
                const float cy = y + k * (i * (kCardH + 6));
                card(g, *g.items[i], D2D1::RectF(p.left, cy, p.right, cy + kCardH), 0, 0);
            }
            y += shown * (kCardH + 6);
            if (n > shown && dc)
                Text(dc, (id ? L"+" + std::to_wstring(n - shown) + L" lagi" : L"+" + std::to_wstring(n - shown) + L" more"),
                     D2D1::RectF(p.left, y - 2, p.right, y + 14), 11.0f, th.text3, ui::kCenter);
            if (n > shown) y += 16;
            y += 4;
            continue;
        }
        // Stacked: the newest notice, with the edges of older ones peeking out under it.
        const float peek = n > 2 ? 10.0f : n > 1 ? 5.0f : 0.0f;
        if (dc) {
            if (n > 2) FillRR(dc, D2D1::RectF(p.left + 16, y + kCardH - 4, p.right - 16, y + kCardH + 10), 10, Alpha(cardFill, 0.6f));
            if (n > 1) FillRR(dc, D2D1::RectF(p.left + 8, y + kCardH - 4, p.right - 8, y + kCardH + 5), 11, Alpha(cardFill, 0.85f));
            card(g, *g.items[0], D2D1::RectF(p.left, y, p.right, y + kCardH), kCalGroup0 + static_cast<int>(gi), n);
            if (Hover(kCalGroup0 + static_cast<int>(gi)) || n == 1) {
                // The clear button shows on hover (always for a single notice).
                const D2D1_RECT_F x = D2D1::RectF(p.left - 4, y - 4, p.left + 14, y + 14);
                if (Hover(kCalGroup0 + static_cast<int>(gi)) || Hover(kCalGroupClear0 + static_cast<int>(gi))) {
                    HitArea(kCalGroupClear0 + static_cast<int>(gi), x);
                    FillCircle(dc, (x.left + x.right) / 2, (x.top + x.bottom) / 2, 9, th.dark ? Rgba(70, 70, 74, 1) : Rgba(250, 250, 250, 1));
                    GClose(dc, Inset(x, 6, 6), th.text2);
                }
            }
        }
        y += kCardH + peek + 8;
    }
    if (App::Get().Notices().size() > 0 && GroupNotices(App::Get().Notices()).size() > kMaxGroups) {
        const size_t more = GroupNotices(App::Get().Notices()).size() - kMaxGroups;
        if (dc)
            Text(dc, id ? L"+" + std::to_wstring(more) + L" app lagi" : L"+" + std::to_wstring(more) + L" more apps",
                 D2D1::RectF(p.left, y - 4, p.right, y + 12), 11.0f, th.text3, ui::kCenter);
        y += 14;
    }
    return y - top;
}

void CalendarPanel::Shift(int months) {
    int m = month_ - 1 + months;
    year_ += m >= 0 ? m / 12 : -((11 - m) / 12);
    m = ((m % 12) + 12) % 12;
    month_ = m + 1;
    Repaint();
}

void CalendarPanel::DrawUI(ID2D1DeviceContext* dc) {
    DrawPanelGlass(dc);
    const auto& th = Th();
    const bool id = mc::Indonesian();
    const D2D1_RECT_F p = Inset(PanelRect(), 14, 14);
    SYSTEMTIME now;
    GetLocalTime(&now);
    float y = p.top;

    // Today, written out.
    {
        std::wstring big = std::wstring((id ? kDayFullId : kDayFullEn)[now.wDayOfWeek % 7]);
        std::wstring date = id ? std::to_wstring(now.wDay) + L" " + kMonthsId[now.wMonth - 1] + L" " + std::to_wstring(now.wYear)
                               : std::wstring(kMonthsEn[now.wMonth - 1]) + L" " + std::to_wstring(now.wDay) + L", " +
                                     std::to_wstring(now.wYear);
        Text(dc, big, D2D1::RectF(p.left + 2, y, p.right, y + 24), 18.0f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_BOLD);
        Text(dc, date, D2D1::RectF(p.left + 2, y + 24, p.right, y + 42), 12.5f, th.text2);
    }
    y += 44 + 10;

    // Month header.
    {
        const std::wstring title = std::wstring((id ? kMonthsId : kMonthsEn)[month_ - 1]) + L" " + std::to_wstring(year_);
        Text(dc, title, D2D1::RectF(p.left + 2, y, p.right - 100, y + 30), 14.5f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const D2D1_RECT_F prev = D2D1::RectF(p.right - 92, y + 2, p.right - 66, y + 28);
        const D2D1_RECT_F today = D2D1::RectF(p.right - 64, y + 4, p.right - 30, y + 26);
        const D2D1_RECT_F next = D2D1::RectF(p.right - 28, y + 2, p.right - 2, y + 28);
        HitArea(kCalPrev, prev);
        HitArea(kCalToday, today);
        HitArea(kCalNext, next);
        if (Hover(kCalPrev)) FillCircle(dc, (prev.left + prev.right) / 2, (prev.top + prev.bottom) / 2, 13, th.hover);
        if (Hover(kCalNext)) FillCircle(dc, (next.left + next.right) / 2, (next.top + next.bottom) / 2, 13, th.hover);
        GChevron(dc, Inset(prev, 8, 7), th.text, 2);
        GChevron(dc, Inset(next, 8, 7), th.text, 0);
        FillCircle(dc, (today.left + today.right) / 2, (today.top + today.bottom) / 2, Hover(kCalToday) ? 6.0f : 4.5f, th.accent);
    }
    y += 34;

    // Week day names.
    const int first = FirstDay();
    const float cw = (p.right - p.left) / 7;
    for (int i = 0; i < 7; ++i) {
        const int d = (first + i) % 7;
        Text(dc, (id ? kDayShortId : kDayShortEn)[d], D2D1::RectF(p.left + i * cw, y, p.left + (i + 1) * cw, y + 20), 11.0f,
             (d == 0) ? Alpha(th.danger, 0.85f) : th.text3, ui::kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    y += 24;

    // Days.
    const bool linked = App::Get().CalendarLinked();
    {
        const int lead = (DayOfWeek(year_, month_, 1) - first + 7) % 7;
        const int days = DaysIn(year_, month_);
        const int pm = month_ == 1 ? 12 : month_ - 1, py = month_ == 1 ? year_ - 1 : year_;
        const int prevDays = DaysIn(py, pm);
        for (int cell = 0; cell < 42; ++cell) {
            const int row = cell / 7, col = cell % 7;
            int day = cell - lead + 1;
            bool inMonth = true;
            if (day < 1) {
                day += prevDays;
                inMonth = false;
            } else if (day > days) {
                day -= days;
                inMonth = false;
            }
            const float cx = p.left + col * cw + cw / 2, cy = y + row * 34 + 17;
            const bool isToday = inMonth && day == now.wDay && month_ == now.wMonth && year_ == now.wYear;
            const int dow = (first + col) % 7;
            bool holiday = false, events = false;
            if (inMonth && linked) {
                for (const ical::Event& e : App::Get().CalFeed().Day(year_, month_, day)) (e.holiday ? holiday : events) = true;
            }
            D2D1_COLOR_F c = inMonth ? ((dow == 0 || holiday) ? Alpha(th.danger, 0.9f) : th.text) : th.text3;
            const bool selected = linked && inMonth && day == selD_ && month_ == selM_ && year_ == selY_;
            if (inMonth && linked) {
                HitArea(kCalDay0 + day, D2D1::RectF(cx - 16, cy - 16, cx + 16, cy + 16));
                if (selected && !isToday) FillCircle(dc, cx, cy, 14, Alpha(th.accent, 0.22f));
                else if (Hover(kCalDay0 + day) && !isToday) FillCircle(dc, cx, cy, 14, th.hover);
            }
            if (isToday) {
                FillCircle(dc, cx, cy, 14, th.accent);
                c = th.onAccent;
            }
            if (events || holiday)
                FillCircle(dc, cx, cy + 11.5f, 1.8f, isToday ? th.onAccent : holiday && !events ? Alpha(th.danger, 0.9f) : th.text2);
            Text(dc, std::to_wstring(day), D2D1::RectF(cx - 16, cy - 10, cx + 16, cy + 10), 13.0f, c, ui::kCenter,
                 isToday ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        }
    }
    y += 6 * 34 + 14;
    dc->FillRectangle(D2D1::RectF(p.left, y - 7, p.right, y - 6.5f), Gfx::Get().Brush(th.separator));

    // The chosen day's events, from the calendar links.
    if (linked) {
        const bool isToday = selD_ == now.wDay && selM_ == now.wMonth && selY_ == now.wYear;
        std::wstring head = isToday ? mc::T(L"Hari ini", L"Today")
                                    : (id ? std::to_wstring(selD_) + L" " + kMonthsId[selM_ - 1]
                                          : std::wstring(kMonthsEn[selM_ - 1]) + L" " + std::to_wstring(selD_));
        Text(dc, head, D2D1::RectF(p.left + 2, y, p.right, y + 24), 13.5f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        y += 28;
        const auto evs = SelectedEvents();
        if (evs.empty()) {
            Text(dc, App::Get().CalFeed().Busy() ? mc::T(L"Memuat…", L"Loading…") : mc::T(L"Tidak ada acara", L"No events"),
                 D2D1::RectF(p.left + 2, y, p.right, y + 22), 12.5f, th.text3);
            y += 24;
        }
        for (size_t i = 0; i < evs.size() && i < static_cast<size_t>(kCalMaxEvents); ++i) {
            const ical::Event& e = evs[i];
            const D2D1_COLOR_F bar = e.holiday ? th.danger : th.accent;
            FillRR(dc, D2D1::RectF(p.left + 2, y + 3, p.left + 5, y + 19), 1.5f, bar);
            std::wstring when;
            if (e.allDay) {
                when = mc::T(L"Sepanjang hari", L"All day");
            } else {
                tm l;
                localtime_s(&l, &e.start);
                wchar_t b[16];
                if (App::Get().Cfg().clock24) swprintf(b, 16, L"%02d:%02d", l.tm_hour, l.tm_min);
                else swprintf(b, 16, L"%d:%02d %ls", (l.tm_hour + 11) % 12 + 1, l.tm_min, l.tm_hour < 12 ? L"AM" : L"PM");
                when = b;
            }
            const float tw = 84;
            Text(dc, when, D2D1::RectF(p.left + 12, y, p.left + 12 + tw, y + 22), 12.0f, th.text2);
            Text(dc, e.title, D2D1::RectF(p.left + 14 + tw, y, p.right, y + 22), 12.5f, th.text);
            y += 24;
        }
        y += 12;
        dc->FillRectangle(D2D1::RectF(p.left, y - 7, p.right, y - 6.5f), Gfx::Get().Brush(th.separator));
    }

    // Notifications (MacClone's own notices; Windows doesn't let other apps read its notifications).
    {
        Text(dc, mc::T(L"Notifikasi", L"Notifications"), D2D1::RectF(p.left + 2, y, p.right - 80, y + 26), 13.5f, th.text,
             ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const auto& notes = App::Get().Notices();
        if (!notes.empty()) {
            const D2D1_RECT_F clr = D2D1::RectF(p.right - 70, y + 2, p.right, y + 24);
            Row(dc, kCalClear, clr, 11);
            Text(dc, mc::T(L"Hapus", L"Clear"), clr, 12.0f, th.accent, ui::kCenter);
        }
        y += 30;
        y += Notices(dc, p, y);
    }
    y += 8;
    const D2D1_RECT_F r = D2D1::RectF(p.left, y, p.right, y + 30);
    Row(dc, kCalSettings, r, 8);
    Text(dc, mc::T(L"Pengaturan Tanggal & Waktu…", L"Date & Time Settings…"), Inset(r, 10, 0), 12.5f, th.text);
}

void CalendarPanel::OnClick(int id) {
    switch (id) {
    case kCalPrev:
        Shift(-1);
        return;
    case kCalNext:
        Shift(1);
        return;
    case kCalToday:
        OnOpen();
        Repaint();
        return;
    case kCalClear:
        App::Get().ClearNotices();
        expanded_.clear();
        Resize();
        return;
    case kCalLess:
        expanded_.clear();
        Resize();
        return;
    case kCalSettings:
        Close();
        sys::OpenSettingsPage(L"ms-settings:dateandtime");
        return;
    default: {
        if (id > kCalDay0 && id <= kCalDay0 + 31) {
            selY_ = year_, selM_ = month_, selD_ = id - kCalDay0;
            Resize();
            Repaint();
            return;
        }
        const auto groups = Groups();
        if (id >= kCalGroup0 && id < kCalGroup0 + static_cast<int>(groups.size())) {
            const NoticeGroup& g = groups[id - kCalGroup0];
            if (g.items.size() > 1) {
                // Spread the stack out, the way the Mac does.
                expanded_ = g.key;
                for (int i = 0; i < static_cast<int>(kMaxOpen); ++i) SetSpring(70000 + i, 0.0f);
                Resize();
            }
            return;
        }
        if (id >= kCalGroupClear0 && id < kCalGroupClear0 + static_cast<int>(groups.size())) {
            const std::wstring key = groups[id - kCalGroupClear0].key;
            if (key == expanded_) expanded_.clear();
            App::Get().ClearNotices(key);
            Resize();
            return;
        }
        break;
    }
    }
}

void CalendarPanel::OnWheel(float notches) { Shift(notches > 0 ? -1 : 1); }

bool CalendarPanel::OnKey(WPARAM vk) {
    if (vk == VK_LEFT || vk == VK_PRIOR) {
        Shift(-1);
        return true;
    }
    if (vk == VK_RIGHT || vk == VK_NEXT) {
        Shift(1);
        return true;
    }
    return Panel::OnKey(vk);
}

// ---------------------------------------------------------------------------------------------
// MusicPanel

namespace {
enum : int { kMpPrev = 1, kMpPlay = 2, kMpNext = 3, kMpSeek = 4, kMpArt = 5, kMpPress = 6 };

D2D1_RECT_F Grown(const D2D1_RECT_F& r, float k) {
    const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, hw = (r.right - r.left) / 2 * k, hh = (r.bottom - r.top) / 2 * k;
    return D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
}
} // namespace

bool MusicPanel::Create() { return CreatePanel(L"MacClone.Music", L"MacClone Music"); }

float MusicPanel::PanelH() {
    // A row of app chips only when more than one app plays something.
    lastH_ = media::Sources().size() > 1 ? 204.0f : 170.0f;
    return lastH_;
}

void MusicPanel::OnMedia() {
    if (!IsOpen()) return;
    const float want = media::Sources().size() > 1 ? 204.0f : 170.0f;
    if (want != lastH_) Resize();
    else Repaint();
}

void MusicPanel::OnOpen() {
    seekPreview_ = -1;
    media::Refresh();
}

bool MusicPanel::ExtraAnimating() { return IsOpen() && moving_; }

void MusicPanel::OnClick(int id) {
    switch (id) {
    case kMpPrev: media::Send(media::Command::Prev); break;
    case kMpPlay:
        media::Send(media::Command::PlayPause);
        if (!App::Get().Cfg().reduceMotion) SetSpring(kMpPress, 0.82f);
        break;
    case kMpNext: media::Send(media::Command::Next); break;
    default:
        if (id >= kSourceChip0 && id <= kSourceChip0 + kMaxSourceApps) {
            const auto src = media::Sources();
            const int i = id - kSourceChip0 - 1;
            // Automatic, or the app tapped. Tapping the app already picked goes back to automatic.
            std::wstring app = i >= 0 && i < static_cast<int>(src.size()) ? src[static_cast<size_t>(i)].app : L"";
            if (app == media::Chosen()) app.clear();
            media::Choose(app);
        }
        break;
    }
    Repaint();
}

void MusicPanel::OnSlide(int id, float t, bool done) {
    if (id != kMpSeek) return;
    const media::NowPlaying n = media::Current();
    if (!n.canSeek || n.duration <= 0) return;
    seekPreview_ = done ? -1 : mc::Clamp(t, 0, 1);
    if (done) media::Seek(mc::Clamp(t, 0, 1) * n.duration);
    Repaint();
}

void MusicPanel::DrawUI(ID2D1DeviceContext* dc) {
    moving_ = false;
    DrawPanelGlass(dc);
    const auto& th = Th();
    const D2D1_RECT_F pr = PanelRect();
    const D2D1_RECT_F p = Inset(pr, 16, 16);
    const media::NowPlaying n = media::Current();
    media::Touch();
    art_.Update(dc);
    const D2D1_COLOR_F tint = art_.bmp ? art_.tint : th.accent;

    // A faint wash of the album's color, so the popup takes on the song's mood.
    if (auto wash = Gradient(dc, D2D1::Point2F(pr.left, pr.top), D2D1::Point2F(pr.right, pr.bottom), Alpha(tint, th.dark ? 0.16f : 0.12f),
                             Alpha(tint, 0.0f)))
        dc->FillRoundedRectangle(D2D1::RoundedRect(pr, 16, 16), wash.Get());

    // Album art. Like the Mac's, it sits a little smaller while paused and springs up on play.
    const float as = 64;
    const float k = Spring(kMpArt, n.playing ? 1.0f : 0.9f, 14.0f, 0.62f);
    if (std::abs(k - (n.playing ? 1.0f : 0.9f)) > 0.002f) moving_ = true;
    const D2D1_RECT_F art = Grown(D2D1::RectF(p.left, p.top, p.left + as, p.top + as), k);
    glass::Glass::DrawShadow(dc, art, 10, 8 * k, th.dark ? 0.40f : 0.18f);
    mediaui::DrawArt(dc, art_, art, 10);

    // Song, artist and the app it plays in.
    const float x0 = p.left + as + 14;
    const std::wstring title = n.has ? (n.title.empty() ? mc::T(L"Lagu tanpa judul", L"Unknown song") : n.title)
                                     : mc::T(L"Tidak Ada yang Diputar", L"Not Playing");
    const std::wstring sub = n.has ? (n.artist.empty() ? n.album : n.artist) : mc::T(L"Putar musik di app apa saja", L"Play music in any app");
    Text(dc, title, D2D1::RectF(x0, p.top + 2, p.right, p.top + 22), 14.0f, th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, sub, D2D1::RectF(x0, p.top + 22, p.right, p.top + 40), 12.5f, th.text2);
    if (n.has) {
        // Little bars that dance while it plays, then the app's name.
        if (bars_.Step(FrameDt(), FrameTime(), n.playing, false)) moving_ = true;
        mediaui::DrawBars(dc, bars_, D2D1::RectF(x0, p.top + 47, x0 + 14, p.top + 59), 3, tint, false);
        const std::wstring app = mediaui::FriendlyApp(n.app);
        Text(dc, app, D2D1::RectF(x0 + 20, p.top + 44, p.right, p.top + 62), 11.5f, th.text3);
    }

    // Where the song is, with the time played and the time left. Drag to jump.
    const float py = p.top + as + 22;
    if (n.has && n.duration > 0) {
        const double pos = seekPreview_ >= 0 ? seekPreview_ * n.duration : n.Position(Gfx::Get().FrameNow());
        const float frac = mc::Clamp(static_cast<float>(pos / n.duration), 0, 1);
        const D2D1_RECT_F track = D2D1::RectF(p.left, py - 2, p.right, py + 2);
        const bool sh = n.canSeek && HitArea(kMpSeek, D2D1::RectF(p.left - 4, py - 9, p.right + 4, py + 9), true);
        const float grow = Anim(kMpSeek, sh || seekPreview_ >= 0 ? 1.0f : 0.0f, 16.0f);
        const D2D1_RECT_F t2 = Inset(track, 0, -1.2f * grow);
        FillRR(dc, t2, 4, th.dark ? Rgba(255, 255, 255, 0.16f) : Rgba(0, 0, 0, 0.12f));
        FillRR(dc, D2D1::RectF(t2.left, t2.top, t2.left + (t2.right - t2.left) * frac, t2.bottom), 4, Alpha(th.text, 0.8f));
        if (grow > 0.01f) FillCircle(dc, t2.left + (t2.right - t2.left) * frac, py, 5.5f * grow, th.text);
        Text(dc, mediaui::Clock(pos), D2D1::RectF(p.left, py + 5, p.left + 80, py + 20), 10.5f, th.text3, kLeft);
        Text(dc, L"-" + mediaui::Clock(n.duration - pos), D2D1::RectF(p.right - 80, py + 5, p.right, py + 20), 10.5f, th.text3, kRight);
        if (n.playing) moving_ = true;
    } else {
        FillRR(dc, D2D1::RectF(p.left, py - 2, p.right, py + 2), 4, th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(0, 0, 0, 0.07f));
    }

    // Which app to control, when more than one plays: Automatic, then each app.
    const auto sources = media::Sources();
    float chipsH = 0;
    if (sources.size() > 1) {
        chipsH = 34;
        const std::wstring chosen = media::Chosen();
        const int count = 1 + std::min(static_cast<int>(sources.size()), kMaxSourceApps);
        const float gap = 6, w = (p.right - p.left - gap * (count - 1)) / count;
        const float top = p.bottom - 22;
        for (int i = 0; i < count; ++i) {
            const D2D1_RECT_F r = D2D1::RectF(p.left + i * (w + gap), top, p.left + i * (w + gap) + w, top + 22);
            const bool sel = i == 0 ? chosen.empty() : sources[static_cast<size_t>(i - 1)].app == chosen;
            const bool h = HitArea(kSourceChip0 + i, r);
            const float hv = Anim(kSourceChip0 + i + 100, h ? 1.0f : 0.0f, 18.0f);
            FillRR(dc, r, 11, sel ? Alpha(tint, th.dark ? 0.42f : 0.30f) : (th.dark ? Rgba(255, 255, 255, 0.08f) : Rgba(0, 0, 0, 0.05f)));
            if (hv > 0.01f) FillRR(dc, r, 11, Alpha(th.hover, hv));
            std::wstring label = i == 0 ? std::wstring(mc::T(L"Otomatis", L"Auto")) : mediaui::FriendlyApp(sources[static_cast<size_t>(i - 1)].app);
            float tx = r.left + 8;
            if (i > 0 && sources[static_cast<size_t>(i - 1)].playing) {
                FillCircle(dc, r.left + 10, (r.top + r.bottom) / 2, 3.0f, sel ? th.text : tint);
                tx = r.left + 16;
            }
            Text(dc, label, D2D1::RectF(tx, r.top, r.right - 6, r.bottom), 11.0f, sel ? th.text : th.text2, i > 0 && tx > r.left + 8 ? kLeft : kCenter,
                 sel ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        }
    }

    // Back, play or pause, next.
    const float cy = p.bottom - 14 - chipsH, cx = (p.left + p.right) / 2;
    const int ids[3] = {kMpPrev, kMpPlay, kMpNext};
    const float xs[3] = {cx - 58, cx, cx + 58};
    const float press = Spring(kMpPress, 1.0f, 22.0f, 0.5f);
    if (press < 0.995f) moving_ = true;
    for (int i = 0; i < 3; ++i) {
        const float r = i == 1 ? 18.0f : 15.0f;
        const D2D1_RECT_F hb = D2D1::RectF(xs[i] - r, cy - r, xs[i] + r, cy + r);
        const bool h = HitArea(ids[i], hb);
        const float hv = Anim(ids[i] + 100, h ? 1.0f : 0.0f, 18.0f);
        const bool enabled = i == 1 || !n.has || (i == 0 ? n.canPrev : n.canNext);
        const D2D1_COLOR_F gc = enabled ? th.text : th.text3;
        if (hv > 0.01f) FillCircle(dc, xs[i], cy, r, Alpha(th.hover, hv));
        if (i == 1) {
            const float g = 11.5f * press * (Pressed(ids[i]) ? 0.9f : 1.0f);
            if (n.playing) GPause(dc, D2D1::RectF(xs[i] - g, cy - g, xs[i] + g, cy + g), gc);
            else GPlay(dc, D2D1::RectF(xs[i] - g + 2, cy - g, xs[i] + g + 2, cy + g), gc);
        } else {
            const float g = (Pressed(ids[i]) ? 8.0f : 9.0f);
            GNext(dc, D2D1::RectF(xs[i] - g, cy - g, xs[i] + g, cy + g), gc, i == 0);
        }
    }
}
