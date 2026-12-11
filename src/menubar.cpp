#include "menubar.h"
#include "focus.h"
#include "tile.h"

#include "media.h"
#include "stats.h"
#include "privacy.h"
#include "bt.h"
#include "taskbar.h"

#include "apps.h"
#include "settings.h"

#include <algorithm>
#include <thread>

using namespace ui;

namespace {
const float kBarH = 26.0f;
const UINT_PTR kClockTimer = 7;
const UINT_PTR kTrayFoldTimer = 8; // the shown hidden tray icons fold away again
const UINT_PTR kStatsTimer = 9;    // system stats, every 2 seconds while shown

const wchar_t* kDaysId[] = {L"Min", L"Sen", L"Sel", L"Rab", L"Kam", L"Jum", L"Sab"};
const wchar_t* kDaysEn[] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
const wchar_t* kMonId[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"Mei", L"Jun", L"Jul", L"Agu", L"Sep", L"Okt", L"Nov", L"Des"};
const wchar_t* kMonEn[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};

std::wstring CleanMenuText(const std::wstring& s, std::wstring* shortcut) {
    std::wstring out;
    std::wstring text = s;
    const size_t tab = text.find(L'\t');
    if (tab != std::wstring::npos) {
        if (shortcut) *shortcut = text.substr(tab + 1);
        text.resize(tab);
    }
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'&') {
            if (i + 1 < text.size() && text[i + 1] == L'&') {
                out += L'&';
                ++i;
            }
            continue;
        }
        out += text[i];
    }
    // "(&F)" style accelerators used by some apps.
    const size_t paren = out.rfind(L"(");
    if (paren != std::wstring::npos && out.size() - paren == 3 && out.back() == L')') out.resize(paren);
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

bool IsDesktop(HWND h) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    return !lstrcmpiW(cls, L"Progman") || !lstrcmpiW(cls, L"WorkerW");
}
bool taskbar_like(HWND h) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    return (!lstrcmpiW(cls, L"Shell_TrayWnd") || !lstrcmpiW(cls, L"Shell_SecondaryTrayWnd")) && !taskbar::IsOurTray(h);
}
} // namespace

bool MenuBar::Create() {
    if (!CreateWindowFor(L"MacClone.MenuBar", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                         L"MacClone Menu Bar"))
        return false;
    Relayout();
    clock_ = ClockText();
    ScheduleClock();
    OnForeground(GetForegroundWindow());
    Show(true);
    AnimateOpen(1.0f, w_ / 2.0f, 0, 0.35f, -kBarH * scale_);
    return true;
}

int MenuBar::HeightPx() const { return static_cast<int>(std::round(kBarH * App::Get().MonitorScale())); }

void MenuBar::Relayout() {
    const RECT m = App::Get().MonitorRect();
    SetBounds(m.left, m.top, m.right - m.left, HeightPx());
    UpdateScale();
    Repaint();
}

void MenuBar::SetSuppressed(bool s) {
    if (s == suppressed_) return;
    suppressed_ = s;
    Show(!s);
    App::Get().GlassChanged();
}

void MenuBar::GlassRects(std::vector<RECT>& out) {
    if (Visible() && !suppressed_ && App::Get().Cfg().menuBarGlass) out.push_back(ScreenRect());
}

// The bottom-left corner of a bar item: menus hang from it with no gap, as on a Mac.
POINT MenuBar::MenuAnchor(int id, float fallbackX) const {
    auto it = itemRects_.find(id);
    if (it != itemRects_.end()) return ToScreen(it->second.left, kBarH);
    if (fallbackX >= 0) return ToScreen(fallbackX, kBarH);
    POINT p;
    GetCursorPos(&p);
    return POINT{p.x, y_ + h_};
}

POINT MenuBar::PanelAnchor(int which) const {
    D2D1_RECT_F r = which == 0 ? ccRect_ : which == 1 ? clockRect_ : musicRect_;
    if (which == 2 && r.right <= r.left) r = ccRect_;
    return ToScreen(r.right, kBarH);
}

void MenuBar::OnForeground(HWND h) {
    if (!h || apps::IsOwnWindow(h)) return;
    HWND root = GetAncestor(h, GA_ROOTOWNER);
    if (!root) root = h;
    if (root == target_ && !appName_.empty()) return;
    if (IsDesktop(root) || taskbar_like(root)) {
        target_ = nullptr;
        appName_ = mc::T(L"Explorer", L"Explorer");
    } else {
        target_ = root;
        appName_ = apps::AppNameForWindow(root);
        if (appName_.empty()) {
            wchar_t title[128] = {};
            GetWindowTextW(root, title, 128);
            appName_ = title;
        }
    }
    BuildTitles();
    Repaint();
}

void MenuBar::BuildTitles() {
    titles_.clear();
    realMenu_ = nullptr;
    HMENU menu = target_ ? GetMenu(target_) : nullptr;
    if (menu && IsMenu(menu) && GetMenuItemCount(menu) > 0) {
        realMenu_ = menu;
        const int n = std::min(GetMenuItemCount(menu), 14);
        for (int i = 0; i < n; ++i) {
            wchar_t buf[128] = {};
            MENUITEMINFOW mi = {sizeof(mi)};
            mi.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STATE;
            mi.dwTypeData = buf;
            mi.cch = 127;
            if (!GetMenuItemInfoW(menu, i, TRUE, &mi)) continue;
            if (mi.fType & (MFT_SEPARATOR | MFT_OWNERDRAW | MFT_BITMAP)) continue;
            if (!mi.hSubMenu) continue;
            Title t;
            t.text = CleanMenuText(buf, nullptr);
            t.index = i;
            if (!t.text.empty()) titles_.push_back(t);
        }
    }
    if (titles_.empty()) {
        const wchar_t* names[] = {mc::T(L"File", L"File"), mc::T(L"Edit", L"Edit"), mc::T(L"Tampilan", L"View"),
                                  mc::T(L"Jendela", L"Window"), mc::T(L"Bantuan", L"Help")};
        for (int i = 0; i < 5; ++i) {
            Title t;
            t.text = names[i];
            t.index = i;
            titles_.push_back(t);
        }
        realMenu_ = nullptr;
    }
}

std::wstring MenuBar::ClockText() const {
    const Config& c = App::Get().Cfg();
    SYSTEMTIME st;
    GetLocalTime(&st);
    const bool id = mc::Indonesian();
    std::wstring s;
    if (c.showDay) s += (id ? kDaysId : kDaysEn)[st.wDayOfWeek % 7];
    if (c.showDate) {
        if (!s.empty()) s += L" ";
        s += std::to_wstring(st.wDay) + L" " + (id ? kMonId : kMonEn)[(st.wMonth + 11) % 12];
    }
    wchar_t t[32];
    const wchar_t sep = id ? L'.' : L':';
    if (c.clock24) {
        if (c.showSeconds) swprintf(t, 32, L"%02d%lc%02d%lc%02d", st.wHour, sep, st.wMinute, sep, st.wSecond);
        else swprintf(t, 32, L"%02d%lc%02d", st.wHour, sep, st.wMinute);
    } else {
        const int h = st.wHour % 12 == 0 ? 12 : st.wHour % 12;
        if (c.showSeconds) swprintf(t, 32, L"%d%lc%02d%lc%02d %ls", h, sep, st.wMinute, sep, st.wSecond, st.wHour < 12 ? L"AM" : L"PM");
        else swprintf(t, 32, L"%d%lc%02d %ls", h, sep, st.wMinute, st.wHour < 12 ? L"AM" : L"PM");
    }
    if (!s.empty()) s += L"  ";
    s += t;
    return s;
}

void MenuBar::OnStatus() {
    Repaint();
    // An open Battery menu follows the level and the charger as they change.
    if (openId_ == kBarBattery && App::Get().Menu().IsOpen()) App::Get().Menu().Update(BatteryItems());
}

// Wakes up only when the clock text changes: at the next second if seconds are shown, otherwise
// at the next minute. Nothing runs in between.
void MenuBar::ScheduleClock() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    UINT ms = 1000 - st.wMilliseconds;
    if (!App::Get().Cfg().showSeconds) ms += (59 - st.wSecond) * 1000;
    SetTimer(hwnd_, kClockTimer, std::max(50u, ms + 20), nullptr);
}

void MenuBar::TickUI(double, float) {}

bool MenuBar::ExtraAnimating() { return wifiJoining_ && !suppressed_ && Visible(); }

float MenuBar::Pop(int key, int state) {
    auto it = iconState_.find(key);
    if (it == iconState_.end()) {
        iconState_[key] = state;
        return 1.0f;
    }
    if (it->second != state) {
        it->second = state;
        if (!App::Get().Cfg().reduceMotion) SetSpring(key, 0.72f);
    }
    return Spring(key, 1.0f, 18.0f, 0.45f);
}

namespace {
// A glyph box grown or shrunk around its center.
D2D1_RECT_F Scaled(const D2D1_RECT_F& r, float k) {
    const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, hw = (r.right - r.left) / 2 * k, hh = (r.bottom - r.top) / 2 * k;
    return D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
}
const int kPopVolume = 80001, kPopBattery = 80002, kPopWifi = 80003, kPopMusic = 80004, kLvlVolume = 80011, kLvlBattery = 80012, kLvlWifi = 80013,
          kLvlMusic = 80020; // +0..2, one per bar
} // namespace

LRESULT MenuBar::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTrayFoldTimer) {
        KillTimer(hwnd_, kTrayFoldTimer);
        trayOpen_ = false;
        Repaint();
        return 0;
    }
    if (m == WM_TIMER && w == kStatsTimer) {
        if (!App::Get().Cfg().barStats || suppressed_) {
            KillTimer(hwnd_, kStatsTimer);
            statsTimer_ = false;
            return 0;
        }
        // Redraw only when a shown number changes.
        const std::wstring before = StatsKey();
        stats::Poll();
        if (StatsKey() != before) Repaint();
        return 0;
    }
    if (m == WM_TIMER && w == kClockTimer) {
        const std::wstring c = ClockText();
        if (c != clock_) {
            clock_ = c;
            Repaint();
        }
        ScheduleClock();
        return 0;
    }
    return Surface::Handle(m, w, l);
}

void MenuBar::DrawUI(ID2D1DeviceContext* dc) {
    if (suppressed_) return;
    const Config& c = App::Get().Cfg();
    const bool dark = App::Get().Dark();
    const float W = Dw(), H = kBarH;
    if (c.menuBarGlass) {
        DrawGlass(dc, cache_, D2D1::RectF(0, 0, W, H), 0, false, -0.12f);
        dc->FillRectangle(D2D1::RectF(0, H - 0.5f, W, H), Gfx::Get().Brush(dark ? Rgba(0, 0, 0, 0.35f) : Rgba(0, 0, 0, 0.10f)));
    } else {
        // See-through: a faint shade so white text reads on light wallpapers.
        auto g = Gradient(dc, D2D1::Point2F(0, 0), D2D1::Point2F(0, H), Rgba(0, 0, 0, 0.22f), Rgba(0, 0, 0, 0.0f));
        if (g) dc->FillRectangle(D2D1::RectF(0, 0, W, H), g.Get());
    }
    const D2D1_COLOR_F fg = (c.menuBarGlass && !dark) ? Rgba(0, 0, 0, 0.88f) : Rgba(255, 255, 255, 0.96f);
    const D2D1_COLOR_F hiBg = (c.menuBarGlass && !dark) ? Rgba(0, 0, 0, 0.10f) : Rgba(255, 255, 255, 0.20f);
    const float pillY0 = 3, pillY1 = H - 3;

    auto pill = [&](int id, const D2D1_RECT_F& r) {
        itemRects_[id] = r;
        const bool on = openId_ == id || Pressed(id);
        const float a = Anim(id + 70000, on ? 1.0f : (Hover(id) ? 0.45f : 0.0f), 30.0f);
        if (a > 0.01f) FillRR(dc, D2D1::RectF(r.left, pillY0, r.right, pillY1), 5, Alpha(hiBg, a));
    };

    // Left side.
    float x = 10;
    {
        const D2D1_RECT_F r = D2D1::RectF(x, 0, x + 32, H);
        HitArea(kBarLogo, r);
        pill(kBarLogo, r);
        GLogo(dc, D2D1::RectF(r.left + 8, 5, r.left + 24, 21), fg);
        x = r.right + 2;
    }
    {
        const float tw = Measure(appName_, 13.5f, DWRITE_FONT_WEIGHT_BOLD).width;
        const D2D1_RECT_F r = D2D1::RectF(x, 0, x + std::min(tw, 220.0f) + 20, H);
        HitArea(kBarApp, r);
        pill(kBarApp, r);
        Text(dc, appName_, Inset(r, 10, 0), 13.5f, fg, ui::kLeft, DWRITE_FONT_WEIGHT_BOLD);
        x = r.right;
    }
    float leftLimit = W * 0.58f;
    // The Dynamic Island sits in the middle while music plays: the menus stop before it.
    if (c.island && media::Current().playing) leftLimit = std::min(leftLimit, W / 2 - 108);
    for (size_t i = 0; i < titles_.size(); ++i) {
        const float tw = Measure(titles_[i].text, 13.5f).width;
        if (x + tw + 18 > leftLimit) break;
        const int id = kBarTitle0 + static_cast<int>(i);
        const D2D1_RECT_F r = D2D1::RectF(x, 0, x + tw + 18, H);
        titles_[i].r = r;
        HitArea(id, r);
        pill(id, r);
        Text(dc, titles_[i].text, Inset(r, 9, 0), 13.5f, fg);
        x = r.right;
    }

    // Right side, from the right edge inward.
    const sys::Status st = sys::Get();
    float rx = W - 10;
    auto slot = [&](int id, float w) {
        const D2D1_RECT_F r = D2D1::RectF(rx - w, 0, rx, H);
        rx -= w + 2;
        HitArea(id, r);
        pill(id, r);
        return r;
    };
    {
        const float tw = Measure(clock_, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM).width;
        clockRect_ = slot(kBarClock, tw + 16);
        Text(dc, clock_, Inset(clockRect_, 8, 0), 13.5f, fg, ui::kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    }
    {
        ccRect_ = slot(kBarCC, 30);
        GControlCenter(dc, D2D1::RectF(ccRect_.left + 7, 5, ccRect_.left + 23, 21), fg);
    }
    // Camera or microphone in use: a green or orange dot, like the Mac's.
    if (c.privacyDot) {
        const bool cam = privacy::CameraOn(), mic = privacy::MicOn();
        if (cam || mic) {
            const D2D1_RECT_F r = slot(kBarPrivacy, 18);
            const float k = Pop(80050, cam ? 2 : 1);
            const float cx = (r.left + r.right) / 2, cy = H / 2;
            FillCircle(dc, cx, cy, 3.6f * k, cam ? Rgba(52, 199, 89) : Rgba(255, 159, 10));
        }
    }
    {
        const D2D1_RECT_F r = slot(kBarSearch, 28);
        GSearch(dc, D2D1::RectF(r.left + 6, 5, r.left + 22, 21), fg);
    }
    // The Focus that's on, with a pop when it changes.
    if (const int fm = App::Get().FocusMode()) {
        const D2D1_RECT_F r = slot(kBarFocus, 28);
        const float k = Pop(80040, fm);
        focus::Glyph(dc, Scaled(D2D1::RectF(r.left + 6, 5, r.left + 22, 21), k), fg, fm);
    }
    // The status icons move like the Mac's: levels glide to their new value, and a change of state
    // (muted, headphones, charging, Wi-Fi joined or lost) makes the icon pop.
    if (c.showVolume && st.hasAudio) {
        const D2D1_RECT_F r = slot(kBarVolume, 30);
        const bool muted = st.muted || st.volume < 0.005f;
        const bool phones = bt::OutputIsBluetooth();
        const float k = Pop(kPopVolume, (muted ? 1 : 0) | (phones ? 2 : 0));
        const D2D1_RECT_F g = Scaled(D2D1::RectF(r.left + 6, 4, r.left + 24, 22), k);
        if (phones) {
            GHeadphones(dc, Inset(g, 1, 1), muted ? Alpha(fg, 0.45f) : fg);
        } else {
            const float lvl = Spring(kLvlVolume, st.volume, 20.0f, 1.0f);
            GVolume(dc, g, fg, lvl, muted);
        }
    }
    if (c.showBattery && st.hasBattery) {
        const std::wstring pct = std::to_wstring(static_cast<int>(st.battery * 100 + 0.5f)) + L"%";
        const float tw = Measure(pct, 12.5f).width;
        const D2D1_RECT_F r = slot(kBarBattery, tw + 40);
        Text(dc, pct, D2D1::RectF(r.left + 7, 0, r.left + 9 + tw, H), 12.5f, fg);
        const float k = Pop(kPopBattery, st.charging ? 1 : 0);
        const float lvl = Spring(kLvlBattery, st.battery, 8.0f, 1.0f);
        GBattery(dc, Scaled(D2D1::RectF(r.right - 30, 3, r.right - 6, 23), k), fg, lvl, st.charging);
    }
    if (c.showWifi) {
        const D2D1_RECT_F r = slot(kBarWifi, 30);
        const int state = st.ethernet && !st.wifiConnected ? 1 : !st.wifiAdapter ? 2 : !st.wifiOn ? 3 : st.wifiConnected ? 4 : 5;
        const float k = Pop(kPopWifi, state);
        const D2D1_RECT_F g = Scaled(D2D1::RectF(r.left + 6, 4, r.left + 24, 22), k);
        wifiJoining_ = st.wifiConnecting && st.wifiOn && !App::Get().Cfg().reduceMotion;
        if (state == 1) GEthernet(dc, g, fg);
        else if (state == 2) GWifi(dc, g, Alpha(fg, 0.5f), -1);
        else if (state == 3) GWifiLevel(dc, g, fg, 0, -1, true);
        else if (wifiJoining_) GWifiLevel(dc, g, fg, 0, std::fmod(static_cast<float>(FrameTime()) * 0.9f, 1.0f), false);
        else GWifiLevel(dc, g, fg, Spring(kLvlWifi, st.wifiConnected ? static_cast<float>(st.wifiBars) : 0.0f, 12.0f, 1.0f), -1, false);
    }
    // System stats: processor and memory stacked, then the network speed if asked for.
    if (c.barStats) {
        if (!statsTimer_) {
            stats::Poll();
            SetTimer(hwnd_, kStatsTimer, 2000, nullptr);
            statsTimer_ = true;
        }
        const stats::Sample s = stats::Last();
        const D2D1_COLOR_F dim = Alpha(fg, 0.7f);
        auto pair = [&](int id, const std::wstring& a1, const std::wstring& v1, const std::wstring& a2, const std::wstring& v2, float vw, ui::Align al) {
            const float lw = std::max(Measure(a1, 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width, Measure(a2, 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD).width);
            const D2D1_RECT_F r = slot(id, lw + vw + 18);
            const float x0 = r.left + 8, mid = H / 2;
            Text(dc, a1, D2D1::RectF(x0, mid - 12, x0 + lw, mid), 9.0f, dim, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(dc, a2, D2D1::RectF(x0, mid, x0 + lw, mid + 12), 9.0f, dim, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(dc, v1, D2D1::RectF(x0 + lw + 3, mid - 12, r.right - 8, mid), 10.0f, fg, al, DWRITE_FONT_WEIGHT_MEDIUM);
            Text(dc, v2, D2D1::RectF(x0 + lw + 3, mid, r.right - 8, mid + 12), 10.0f, fg, al, DWRITE_FONT_WEIGHT_MEDIUM);
        };
        if (c.barStatsNet) pair(kBarNet, L"\u2193", stats::Rate(s.down), L"\u2191", stats::Rate(s.up), 54, ui::kLeft);
        pair(kBarStats, L"CPU", std::to_wstring(static_cast<int>(s.cpu * 100 + 0.5f)) + L"%", L"RAM",
             std::to_wstring(static_cast<int>(s.ram * 100 + 0.5f)) + L"%", 28, ui::kRight);
    } else if (statsTimer_) {
        KillTimer(hwnd_, kStatsTimer);
        statsTimer_ = false;
    }
    // Now Playing: three bars, standing tall while music plays and settling down when it pauses.
    musicRect_ = {};
    if (c.showNowPlaying) {
        const media::NowPlaying n = media::Current();
        if (n.has) {
            const D2D1_RECT_F r = slot(kBarMusic, 28);
            musicRect_ = r;
            const float k = Pop(kPopMusic, n.playing ? 1 : 0);
            const D2D1_RECT_F g = Scaled(D2D1::RectF(r.left + 7, 6, r.left + 21, 20), k);
            static const float kTall[3] = {0.55f, 1.0f, 0.75f};
            const float bw = 2.6f, gap = (g.right - g.left - 3 * bw) / 2;
            for (int i = 0; i < 3; ++i) {
                const float h = Spring(kLvlMusic + i, n.playing ? kTall[i] : 0.28f, 16.0f - i * 2.0f, 0.55f) * (g.bottom - g.top);
                const float x = g.left + i * (bw + gap);
                FillRR(dc, D2D1::RectF(x, g.bottom - std::max(bw, h), x + bw, g.bottom), bw / 2, fg);
            }
        }
    }
    // Other apps' tray icons, right to left in the order they came. The ones moved behind the arrow
    // show only while it is open.
    trayShown_ = 0;
    size_t hiddenCount = 0;
    const bool trayOn = c.trayIcons && !tray_.empty();
    if (trayOn) {
        const uint64_t dg = Gfx::Get().Generation();
        for (size_t i = 0; i < tray_.size(); ++i) {
            TrayIcon& t = tray_[i];
            t.r = {};
            if (t.hidden) ++hiddenCount;
            if (t.hidden && !trayOpen_) continue;
            if (rx - 26 < x + 24) break; // no room left beside the menus
            const int id = kBarTrayIcon0 + static_cast<int>(i);
            const float appear = Spring(90000 + id, 1.0f, 20.0f, 0.7f);
            t.r = slot(id, 24);
            if (!t.bmp || t.bmpGen != t.item.gen || t.devGen != dg) {
                t.bmp = Gfx::Get().MakeBitmap(t.item.icon);
                t.bmpGen = t.item.gen;
                t.devGen = dg;
            }
            if (t.bmp) {
                const D2D1_RECT_F g = Scaled(D2D1::RectF(t.r.left + 4, 5, t.r.left + 20, 21), 0.6f + 0.4f * appear);
                dc->DrawBitmap(t.bmp.Get(), g, (t.hidden ? 0.85f : 1.0f) * mc::Clamp(appear, 0, 1), D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
            ++trayShown_;
        }
    }
    {
        const D2D1_RECT_F r = slot(kBarTray, 24);
        // With hidden tray icons, the arrow shows or folds them, and flips (with a pop) to say which.
        const bool open = trayOn && trayOpen_;
        const float k = Pop(80030, open ? 1 : 0);
        const D2D1_RECT_F g = Scaled(D2D1::RectF(r.left + 5, 6, r.left + 19, 20), k);
        GChevron(dc, g, Alpha(fg, 0.9f), open ? 0 : 2);
    }
}

void MenuBar::SetOpen(int id) {
    openId_ = id;
    Repaint();
}

void MenuBar::OnHover(int id) {
    // While one of our menus is open, moving over another title switches to it, like on a Mac.
    if (openId_ >= 0 && id >= 0 && id != openId_ && (id == kBarLogo || id == kBarApp || id >= kBarTitle0) &&
        id < kBarClock && App::Get().Menu().IsOpen())
        OpenTitle(id);
}

void MenuBar::OnClick(int id) {
    if (openId_ == id && App::Get().Menu().IsOpen()) {
        App::Get().Menu().Close();
        return;
    }
    switch (id) {
    case kBarClock:
        App::Get().ToggleCalendar();
        return;
    case kBarCC:
    case kBarVolume:
        App::Get().ToggleControlCenter();
        return;
    case kBarSearch:
        App::Get().ToggleLauncher(false);
        return;
    case kBarMusic:
        App::Get().ToggleMusic(false);
        return;
    case kBarFocus:
        App::Get().OpenFocusPanel();
        return;
    case kBarTray: {
        const Config& c = App::Get().Cfg();
        bool anyHidden = false;
        for (const auto& t : tray_) anyHidden |= t.hidden;
        if (c.trayIcons && anyHidden) {
            trayOpen_ = !trayOpen_;
            if (trayOpen_) SetTimer(hwnd_, kTrayFoldTimer, 15000, nullptr);
            Repaint();
        } else {
            App::Get().PeekTray();
        }
        return;
    }
    case kBarWifi:
        OpenWifiMenu();
        return;
    case kBarBattery:
        OpenBatteryMenu();
        return;
    case kBarPrivacy: {
        std::vector<MenuItem> m;
        m.push_back(MenuItem::Header(mc::T(L"Kamera dan mikrofon", L"Camera and microphone")));
        for (const privacy::User& u : privacy::Users()) {
            MenuItem i = MenuItem::Act(u.app, nullptr);
            i.shortcut = u.camera && u.mic ? mc::T(L"Kamera, mikrofon", L"Camera, microphone")
                                           : u.camera ? mc::T(L"Kamera", L"Camera") : mc::T(L"Mikrofon", L"Microphone");
            i.disabled = i.info = true;
            m.push_back(i);
        }
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Pengaturan Privasi…", L"Privacy Settings…"),
                                  [] { sys::OpenSettingsPage(L"ms-settings:privacy-webcam"); }));
        MenuPopup& menu = App::Get().Menu();
        menu.onClosed = [this] { SetOpen(-1); };
        menu.onSwitch = nullptr;
        menu.Open(std::move(m), MenuAnchor(kBarPrivacy, -1), false, 260);
        SetOpen(kBarPrivacy);
        return;
    }
    case kBarStats:
    case kBarNet:
        OpenStatsMenu(id);
        return;
    default:
        if (id >= kBarTrayIcon0) {
            ClickTray(id, tray::Mouse::Left);
            return;
        }
        OpenTitle(id);
    }
}

void MenuBar::OnRightClick(int id) {
    if (id >= kBarTrayIcon0) ClickTray(id, tray::Mouse::Right);
}

void MenuBar::ClickTray(int id, tray::Mouse m) {
    const size_t i = static_cast<size_t>(id - kBarTrayIcon0);
    if (i >= tray_.size()) return;
    TrayIcon& t = tray_[i];
    // Alt+click moves an icon behind the arrow (or back), like Command-dragging on a Mac.
    if (m == tray::Mouse::Left && GetKeyState(VK_MENU) < 0) {
        Config& c = App::Get().Cfg();
        auto it = std::find(c.trayHidden.begin(), c.trayHidden.end(), t.item.key);
        if (it == c.trayHidden.end()) c.trayHidden.push_back(t.item.key);
        else c.trayHidden.erase(it);
        App::Get().SaveConfig();
        OnTray();
        return;
    }
    const POINT at = ToScreen((t.r.left + t.r.right) / 2, kBarH);
    tray::Click(t.item, m, at);
}

void MenuBar::OnTray() {
    const Config& c = App::Get().Cfg();
    std::vector<tray::Item> items = tray::Items();
    std::vector<TrayIcon> next;
    next.reserve(items.size());
    for (auto& it : items) {
        TrayIcon t;
        // Keep the bitmap of an icon that did not change.
        for (auto& old : tray_)
            if (old.item.key == it.key && old.item.gen == it.gen) {
                t.bmp = old.bmp;
                t.bmpGen = old.bmpGen;
                t.devGen = old.devGen;
            }
        t.hidden = std::find(c.trayHidden.begin(), c.trayHidden.end(), it.key) != c.trayHidden.end();
        t.item = std::move(it);
        next.push_back(std::move(t));
    }
    // Icons fill leftward in the order they came, so a new one shows up at the left, like on a Mac.
    tray_ = std::move(next);
    Repaint();
}

void MenuBar::OpenTitle(int id) {
    App::Get().CloseTransientPanels(&App::Get().Menu());
    MenuPopup& menu = App::Get().Menu();
    std::vector<MenuItem> items;
    D2D1_RECT_F r = {};
    if (id == kBarLogo) {
        OpenLogoMenu();
        return;
    }
    if (id == kBarApp) {
        OpenAppMenu();
        return;
    }
    const int i = id - kBarTitle0;
    if (i < 0 || i >= static_cast<int>(titles_.size())) return;
    r = titles_[i].r;
    if (realMenu_ && IsMenu(realMenu_) && target_) {
        HMENU sub = GetSubMenu(realMenu_, titles_[i].index);
        if (sub) {
            // Let the app fill in or update the menu, as it would before showing it.
            DWORD_PTR res = 0;
            SendMessageTimeoutW(target_, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(sub), titles_[i].index,
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &res);
            items = RealMenu(sub, 0);
        }
    } else {
        items = GenericMenu(titles_[i].index);
    }
    if (items.empty()) items.push_back(MenuItem::Header(mc::T(L"(kosong)", L"(empty)")));
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = [this, id](int dir) {
        int next = id + dir;
        if (next < kBarTitle0) next = kBarApp;
        if (next >= kBarTitle0 + static_cast<int>(titles_.size())) next = kBarLogo;
        OpenTitle(next);
    };
    menu.Open(std::move(items), ToScreen(r.left, kBarH));
    SetOpen(id);
}

std::vector<MenuItem> MenuBar::RealMenu(HMENU menu, int depth) {
    std::vector<MenuItem> out;
    const int n = std::min(GetMenuItemCount(menu), 60);
    HWND target = target_;
    for (int i = 0; i < n; ++i) {
        wchar_t buf[256] = {};
        MENUITEMINFOW mi = {sizeof(mi)};
        mi.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STATE | MIIM_ID;
        mi.dwTypeData = buf;
        mi.cch = 255;
        if (!GetMenuItemInfoW(menu, i, TRUE, &mi)) continue;
        if (mi.fType & MFT_SEPARATOR) {
            if (!out.empty() && !out.back().separator) out.push_back(MenuItem::Sep());
            continue;
        }
        if (mi.fType & (MFT_OWNERDRAW | MFT_BITMAP)) continue;
        MenuItem item;
        item.text = CleanMenuText(buf, &item.shortcut);
        if (item.text.empty()) continue;
        item.disabled = (mi.fState & (MFS_DISABLED | MFS_GRAYED)) != 0;
        item.checked = (mi.fState & MFS_CHECKED) != 0;
        if (mi.hSubMenu) {
            if (depth >= 1) continue; // one level of submenus
            DWORD_PTR res = 0;
            SendMessageTimeoutW(target, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(mi.hSubMenu), i,
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &res);
            item.sub = RealMenu(mi.hSubMenu, depth + 1);
            if (item.sub.empty()) item.disabled = true;
        } else {
            const UINT cmd = mi.wID;
            item.action = [target, cmd] {
                if (!IsWindow(target)) return;
                SetForegroundWindow(target);
                PostMessageW(target, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
            };
        }
        out.push_back(std::move(item));
    }
    while (!out.empty() && out.back().separator) out.pop_back();
    return out;
}

void MenuBar::SendKeys(std::vector<WORD> keys) {
    HWND target = target_;
    if (target) SetForegroundWindow(target);
    std::thread([keys] {
        ::Sleep(70);
        std::vector<INPUT> in;
        for (WORD k : keys) {
            INPUT i = {};
            i.type = INPUT_KEYBOARD;
            i.ki.wVk = k;
            in.push_back(i);
        }
        for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
            INPUT i = {};
            i.type = INPUT_KEYBOARD;
            i.ki.wVk = *it;
            i.ki.dwFlags = KEYEVENTF_KEYUP;
            in.push_back(i);
        }
        SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    }).detach();
}

std::vector<MenuItem> MenuBar::GenericMenu(int which) {
    std::vector<MenuItem> m;
    auto key = [this](std::vector<WORD> k) { return [this, k] { SendKeys(k); }; };
    HWND target = target_;
    switch (which) {
    case 0:
        m.push_back(MenuItem::Act(mc::T(L"Jendela Baru", L"New Window"), key({VK_CONTROL, 'N'}), L"Ctrl+N"));
        m.push_back(MenuItem::Act(mc::T(L"Buka…", L"Open…"), key({VK_CONTROL, 'O'}), L"Ctrl+O"));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Simpan", L"Save"), key({VK_CONTROL, 'S'}), L"Ctrl+S"));
        m.push_back(MenuItem::Act(mc::T(L"Cetak…", L"Print…"), key({VK_CONTROL, 'P'}), L"Ctrl+P"));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Tutup Jendela", L"Close Window"),
                                  [target] {
                                      if (target) PostMessageW(target, WM_CLOSE, 0, 0);
                                  },
                                  L"Alt+F4"));
        break;
    case 1:
        m.push_back(MenuItem::Act(mc::T(L"Urungkan", L"Undo"), key({VK_CONTROL, 'Z'}), L"Ctrl+Z"));
        m.push_back(MenuItem::Act(mc::T(L"Ulangi", L"Redo"), key({VK_CONTROL, 'Y'}), L"Ctrl+Y"));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Potong", L"Cut"), key({VK_CONTROL, 'X'}), L"Ctrl+X"));
        m.push_back(MenuItem::Act(mc::T(L"Salin", L"Copy"), key({VK_CONTROL, 'C'}), L"Ctrl+C"));
        m.push_back(MenuItem::Act(mc::T(L"Tempel", L"Paste"), key({VK_CONTROL, 'V'}), L"Ctrl+V"));
        m.push_back(MenuItem::Act(mc::T(L"Pilih Semua", L"Select All"), key({VK_CONTROL, 'A'}), L"Ctrl+A"));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Cari…", L"Find…"), key({VK_CONTROL, 'F'}), L"Ctrl+F"));
        m.push_back(MenuItem::Act(mc::T(L"Emoji & Simbol", L"Emoji & Symbols"), key({VK_LWIN, VK_OEM_PERIOD}), L"Win+."));
        break;
    case 2:
        m.push_back(MenuItem::Act(mc::T(L"Layar Penuh", L"Enter Full Screen"), key({VK_F11}), L"F11"));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Perbesar", L"Zoom In"), key({VK_CONTROL, VK_OEM_PLUS}), L"Ctrl+="));
        m.push_back(MenuItem::Act(mc::T(L"Perkecil", L"Zoom Out"), key({VK_CONTROL, VK_OEM_MINUS}), L"Ctrl+-"));
        m.push_back(MenuItem::Act(mc::T(L"Ukuran Asli", L"Actual Size"), key({VK_CONTROL, '0'}), L"Ctrl+0"));
        break;
    case 3: {
        m.push_back(MenuItem::Act(mc::T(L"Minimalkan", L"Minimize"),
                                  [target] {
                                      if (target) ShowWindowAsync(target, SW_MINIMIZE);
                                  },
                                  L"Win+↓"));
        m.push_back(MenuItem::Act(mc::T(L"Perbesar Jendela", L"Zoom"), [target] {
            if (!target) return;
            ShowWindowAsync(target, IsZoomed(target) ? SW_RESTORE : SW_MAXIMIZE);
        }));
        // Tiling, like the Mac's: Fill and Center, the rest under Move & Resize.
        auto tileTo = [target](tile::Where w) { return [target, w] { tile::Apply(target, w); }; };
        const bool keys = App::Get().Cfg().tileKeys;
        m.push_back(MenuItem::Act(mc::T(L"Isi Layar", L"Fill"), tileTo(tile::Where::Fill), keys ? L"Ctrl+Alt+Enter" : L""));
        m.push_back(MenuItem::Act(mc::T(L"Tengahkan", L"Center"), tileTo(tile::Where::Center)));
        {
            MenuItem mr = MenuItem::Act(mc::T(L"Pindah & Ubah Ukuran", L"Move & Resize"), nullptr);
            mr.sub.push_back(MenuItem::Header(mc::T(L"Setengah", L"Halves")));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kiri", L"Left"), tileTo(tile::Where::Left), keys ? L"Ctrl+Alt+←" : L""));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kanan", L"Right"), tileTo(tile::Where::Right), keys ? L"Ctrl+Alt+→" : L""));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Atas", L"Top"), tileTo(tile::Where::Top)));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Bawah", L"Bottom"), tileTo(tile::Where::Bottom)));
            mr.sub.push_back(MenuItem::Header(mc::T(L"Seperempat", L"Quarters")));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kiri Atas", L"Top Left"), tileTo(tile::Where::TopLeft)));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kanan Atas", L"Top Right"), tileTo(tile::Where::TopRight)));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kiri Bawah", L"Bottom Left"), tileTo(tile::Where::BottomLeft)));
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kanan Bawah", L"Bottom Right"), tileTo(tile::Where::BottomRight)));
            mr.sub.push_back(MenuItem::Sep());
            mr.sub.push_back(MenuItem::Act(mc::T(L"Kembali ke Ukuran Sebelumnya", L"Return to Previous Size"), tileTo(tile::Where::Restore),
                                           keys ? L"Ctrl+Alt+↓" : L""));
            m.push_back(mr);
        }
        // The app's windows.
        if (target) {
            const std::wstring key0 = apps::DescribeWindow(target).key;
            std::vector<HWND> wins;
            for (const auto& w : apps::EnumAppWindows())
                if (w.key == key0) wins.push_back(w.hwnd);
            if (!wins.empty()) m.push_back(MenuItem::Sep());
            for (HWND w : wins) {
                wchar_t title[200] = {};
                GetWindowTextW(w, title, 200);
                MenuItem it = MenuItem::Act(title, [w] { apps::Activate(w); });
                it.checked = w == target;
                m.push_back(it);
                if (m.size() > 16) break;
            }
        }
        break;
    }
    case 4:
        m.push_back(MenuItem::Act(mc::T(L"Bantuan ", L"") + appName_ + mc::T(L"", L" Help"), key({VK_F1}), L"F1"));
        m.push_back(MenuItem::Act(L"MacChat", [] { App::Get().OpenChat(); }));
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Act(mc::T(L"Pintasan Keyboard MacClone", L"MacClone Keyboard Shortcuts"), [] {
            App::Get().ShowAlert(mc::T(L"Pintasan MacClone", L"MacClone shortcuts"),
                                 mc::T(L"Alt+Spasi: cari app dan file\nAlt+Tab: pindah app\nCtrl+Alt+↑: Mission Control\n"
                                       L"Spasi di File Explorer: Quick Look\nCtrl+Alt+← →: jendela setengah layar\nCtrl+Alt+Enter: isi layar\n"
                                       L"Ctrl+Alt+↓: ukuran sebelumnya\nWin+Shift+T: salin teks dari layar (Live Text)\nWin+Alt+V: riwayat clipboard\nCtrl+Alt+Shift+M: berhenti darurat, taskbar Windows langsung balik",
                                       L"Alt+Space: search apps and files\nAlt+Tab: switch apps\nCtrl+Alt+↑: Mission Control\n"
                                       L"Space in File Explorer: Quick Look\nCtrl+Alt+← →: window on half the screen\nCtrl+Alt+Enter: fill the screen\n"
                                       L"Ctrl+Alt+↓: previous size\nWin+Shift+T: copy text from the screen (Live Text)\nWin+Alt+V: clipboard history\nCtrl+Alt+Shift+M: emergency stop, the Windows taskbar comes back"),
                                 {L"OK"}, nullptr);
        }));
        break;
    }
    return m;
}

void MenuBar::OpenLogoMenu() {
    std::vector<MenuItem> m;
    auto confirm = [](const wchar_t* title, const wchar_t* body, const wchar_t* button, void (*act)()) {
        return [title, body, button, act] {
            App::Get().ShowAlert(title, body, {button, mc::T(L"Batal", L"Cancel")}, [act](int b) {
                if (b == 0) act();
            });
        };
    };
    m.push_back(MenuItem::Act(mc::T(L"Tentang MacClone", L"About MacClone"), [] { App::Get().OpenSettings(SettingsWindow::kAbout); }));
    m.push_back(MenuItem::Act(mc::T(L"Cari Pembaruan…", L"Check for Updates…"), [] { App::Get().CheckForUpdates(); }));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Pengaturan Windows…", L"Windows Settings…"), [] { sys::OpenSettingsPage(L"ms-settings:"); }));
    m.push_back(MenuItem::Act(mc::T(L"Pengaturan MacClone…", L"MacClone Settings…"), [] { App::Get().OpenSettings(); }));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Paksa Keluar…", L"Force Quit…"), [] { apps::OpenAsync(L"taskmgr.exe"); },
                              L"Ctrl+Shift+Esc"));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Tidur", L"Sleep"), [] { sys::Sleep(); }));
    m.push_back(MenuItem::Act(mc::T(L"Mulai Ulang…", L"Restart…"),
                              confirm(mc::T(L"Mulai ulang komputer sekarang?", L"Restart your computer now?"),
                                      mc::T(L"App yang terbuka akan ditutup. Simpan pekerjaanmu dulu.",
                                            L"Open apps will close. Save your work first."),
                                      mc::T(L"Mulai Ulang", L"Restart"), [] { sys::Restart(); })));
    m.push_back(MenuItem::Act(mc::T(L"Matikan…", L"Shut Down…"),
                              confirm(mc::T(L"Matikan komputer sekarang?", L"Shut down your computer now?"),
                                      mc::T(L"App yang terbuka akan ditutup. Simpan pekerjaanmu dulu.",
                                            L"Open apps will close. Save your work first."),
                                      mc::T(L"Matikan", L"Shut Down"), [] { sys::ShutDown(); })));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Kunci Layar", L"Lock Screen"), [] { sys::Lock(); }, L"Win+L"));
    m.push_back(MenuItem::Act(mc::T(L"Keluar Akun…", L"Log Out…"),
                              confirm(mc::T(L"Keluar dari akun Windows?", L"Log out of Windows?"),
                                      mc::T(L"App yang terbuka akan ditutup.", L"Open apps will close."),
                                      mc::T(L"Keluar Akun", L"Log Out"), [] { sys::LogOff(); })));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Keluar dari MacClone", L"Quit MacClone"), [] { App::Get().Quit(0); }));
    MenuPopup& menu = App::Get().Menu();
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = [this](int dir) { OpenTitle(dir > 0 ? kBarApp : kBarTitle0 + static_cast<int>(titles_.size()) - 1); };
    menu.Open(std::move(m), MenuAnchor(kBarLogo, 10), false, 230);
    SetOpen(kBarLogo);
}

void MenuBar::OpenAppMenu() {
    std::vector<MenuItem> m;
    HWND target = target_;
    const std::wstring name = appName_;
    m.push_back(MenuItem::Act(mc::T(L"Tentang ", L"About ") + name, [target] {
        if (!target) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) return;
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD size = static_cast<DWORD>(std::size(buf));
        if (QueryFullProcessImageNameW(h, 0, buf, &size)) {
            SHELLEXECUTEINFOW sei = {sizeof(sei)};
            sei.fMask = SEE_MASK_INVOKEIDLIST;
            sei.lpVerb = L"properties";
            sei.lpFile = buf;
            sei.nShow = SW_SHOW;
            ShellExecuteExW(&sei);
        }
        CloseHandle(h);
    }));
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Sembunyikan ", L"Hide ") + name, [target] {
        if (!target) return;
        const std::wstring key = apps::DescribeWindow(target).key;
        for (const auto& w : apps::EnumAppWindows())
            if (w.key == key) ShowWindowAsync(w.hwnd, SW_MINIMIZE);
    }));
    m.push_back(MenuItem::Act(mc::T(L"Sembunyikan Lainnya", L"Hide Others"), [target] {
        const std::wstring key = target ? apps::DescribeWindow(target).key : L"";
        for (const auto& w : apps::EnumAppWindows())
            if (w.key != key) ShowWindowAsync(w.hwnd, SW_MINIMIZE);
    }));
    m.push_back(MenuItem::Sep());
    MenuItem quit = MenuItem::Act(mc::T(L"Keluar dari ", L"Quit ") + name, [target] {
        if (!target) return;
        const std::wstring key = apps::DescribeWindow(target).key;
        for (const auto& w : apps::EnumAppWindows())
            if (w.key == key) PostMessageW(w.hwnd, WM_CLOSE, 0, 0);
    });
    quit.shortcut = L"Alt+F4";
    quit.disabled = !target;
    m.push_back(quit);
    MenuPopup& menu = App::Get().Menu();
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = [this](int dir) { OpenTitle(dir > 0 ? kBarTitle0 : kBarLogo); };
    menu.Open(std::move(m), MenuAnchor(kBarApp, 44), false, 220);
    SetOpen(kBarApp);
}

void MenuBar::OpenWifiMenu() {
    wifiMenuWanted_ = true;
    sys::ScanWifi(); // the list comes back in OnNetworks
}

void MenuBar::OnNetworks() {
    if (!wifiMenuWanted_) return;
    wifiMenuWanted_ = false;
    const sys::Status st = sys::Get();
    std::vector<MenuItem> m;
    MenuItem onoff = MenuItem::Act(L"Wi-Fi", [st] {
        if (!sys::SetWifiOn(!st.wifiOn)) sys::OpenSettingsPage(L"ms-settings:network-wifi");
        sys::Refresh();
    });
    onoff.checked = st.wifiOn;
    onoff.disabled = !st.wifiAdapter;
    m.push_back(onoff);
    if (st.wifiOn) {
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Header(mc::T(L"Jaringan", L"Networks")));
        for (const auto& n : sys::Networks()) {
            MenuItem it = MenuItem::Act(n.ssid, [n] {
                if (n.connected) return;
                if (!sys::Connect(n)) sys::OpenSettingsPage(L"ms-settings:network-wifi");
            });
            it.checked = n.connected;
            it.shortcut = std::wstring(std::max(1, n.bars), L'\x25CF') + (n.secured ? L" \x2022" : L"");
            m.push_back(it);
        }
        if (st.wifiConnected)
            m.push_back(MenuItem::Act(mc::T(L"Putuskan ", L"Disconnect ") + st.ssid, [] { sys::Disconnect(); }));
    }
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Pengaturan Wi-Fi…", L"Wi-Fi Settings…"),
                              [] { sys::OpenSettingsPage(L"ms-settings:network-wifi"); }));
    MenuPopup& menu = App::Get().Menu();
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = nullptr;
    menu.Open(std::move(m), MenuAnchor(kBarWifi, -1), false, 260);
    SetOpen(kBarWifi);
}

std::vector<MenuItem> MenuBar::BatteryItems() {
    const sys::Status st = sys::Get();
    std::vector<MenuItem> m;
    m.push_back(MenuItem::Header(mc::T(L"Baterai", L"Battery")));
    MenuItem pct = MenuItem::Act(std::to_wstring(static_cast<int>(st.battery * 100 + 0.5f)) + L"%" +
                                     (st.charging ? mc::T(L"  (terhubung ke listrik)", L"  (plugged in)") : L""),
                                 nullptr);
    pct.disabled = true;
    m.push_back(pct);
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Pengaturan Baterai…", L"Battery Settings…"),
                              [] { sys::OpenSettingsPage(L"ms-settings:batterysaver"); }));
    return m;
}

std::wstring MenuBar::StatsKey() const {
    const stats::Sample s = stats::Last();
    std::wstring k = std::to_wstring(static_cast<int>(s.cpu * 100 + 0.5f)) + L"/" + std::to_wstring(static_cast<int>(s.ram * 100 + 0.5f));
    if (App::Get().Cfg().barStatsNet) k += L"/" + stats::Rate(s.down) + L"/" + stats::Rate(s.up);
    return k;
}

std::vector<MenuItem> MenuBar::StatsItems() {
    const stats::Sample s = stats::Poll();
    std::vector<MenuItem> m;
    auto line = [&](const std::wstring& t) {
        MenuItem i = MenuItem::Act(t, nullptr);
        i.disabled = i.info = true;
        m.push_back(i);
    };
    m.push_back(MenuItem::Header(mc::T(L"Sistem", L"System")));
    line(std::wstring(mc::T(L"Prosesor: ", L"Processor: ")) + std::to_wstring(static_cast<int>(s.cpu * 100 + 0.5f)) + L"%");
    line(std::wstring(mc::T(L"Memori: ", L"Memory: ")) + stats::Size(s.ramUsed) + mc::T(L" dari ", L" of ") + stats::Size(s.ramTotal) + L" (" +
         std::to_wstring(static_cast<int>(s.ram * 100 + 0.5f)) + L"%)");
    line(std::wstring(mc::T(L"Jaringan: ", L"Network: ")) + L"\u2193 " + stats::Rate(s.down) + L"   \u2191 " + stats::Rate(s.up));
    const auto top = stats::TopMemory(5);
    if (!top.empty()) {
        m.push_back(MenuItem::Sep());
        m.push_back(MenuItem::Header(mc::T(L"Paling banyak pakai memori", L"Using the most memory")));
        for (const auto& t : top) {
            MenuItem i = MenuItem::Act(t.first, nullptr);
            i.shortcut = stats::Size(t.second);
            i.disabled = i.info = true;
            m.push_back(i);
        }
    }
    m.push_back(MenuItem::Sep());
    m.push_back(MenuItem::Act(mc::T(L"Buka Task Manager…", L"Open Task Manager…"),
                              [] { ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL); }));
    return m;
}

void MenuBar::OpenStatsMenu(int id) {
    MenuPopup& menu = App::Get().Menu();
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = nullptr;
    menu.Open(StatsItems(), MenuAnchor(id, -1), false, 280);
    SetOpen(id);
}

void MenuBar::OpenBatteryMenu() {
    std::vector<MenuItem> m = BatteryItems();
    MenuPopup& menu = App::Get().Menu();
    menu.onClosed = [this] { SetOpen(-1); };
    menu.onSwitch = nullptr;
    menu.Open(std::move(m), MenuAnchor(kBarBattery, -1), false, 220);
    SetOpen(kBarBattery);
}

void MenuBar::OnMouseMove() {
    // The bar covers the two top hot corners: pass the pointer on when it reaches one.
    POINT p;
    GetCursorPos(&p);
    const RECT m = App::Get().MonitorRect();
    const bool top = p.y <= m.top + 1;
    if (top && p.x <= m.left + 1) App::Get().PokeHotCorner(0);
    else if (top && p.x >= m.right - 2) App::Get().PokeHotCorner(1);
    else App::Get().PokeHotCorner(-1);
}
