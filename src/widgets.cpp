#include "widgets.h"
#include "app.h"
#include "apps.h"
#include "bt.h"
#include "media.h"
#include "sysinfo.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace {
const UINT_PTR kMinuteTimer = 1;
const float kSize = 158.0f, kGap = 16.0f, kMargin = 22.0f;
const float kPi = 3.14159265f;

int FirstDayMonday() {
    wchar_t buf[4] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, buf, 4)) return _wtoi(buf) == 0;
    return 1;
}

int DaysIn(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[(m - 1) % 12];
}

// 0 = Sunday.
int Weekday(int y, int m, int d) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

std::wstring MonthName(int m, bool shortName) {
    wchar_t buf[64] = {};
    SYSTEMTIME st = {};
    st.wYear = 2026;
    st.wMonth = static_cast<WORD>(m);
    st.wDay = 1;
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, shortName ? L"MMM" : L"MMMM", buf, 64, nullptr);
    return buf;
}

// A ring from the top, clockwise, `frac` of the way round.
void Arc(ID2D1DeviceContext* dc, float cx, float cy, float r, float frac, D2D1_COLOR_F c, float w) {
    frac = mc::Clamp(frac, 0, 1);
    if (frac <= 0.001f) return;
    if (frac >= 0.999f) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), Gfx::Get().Brush(c), w);
        return;
    }
    ComPtr<ID2D1PathGeometry> g;
    if (FAILED(Gfx::Get().Factory()->CreatePathGeometry(&g))) return;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(g->Open(&s))) return;
    const float a = frac * 2 * kPi;
    s->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + r * std::sin(a), cy - r * std::cos(a)), D2D1::SizeF(r, r), 0,
                               D2D1_SWEEP_DIRECTION_CLOCKWISE, frac > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    ComPtr<ID2D1StrokeStyle> round;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
    Gfx::Get().Factory()->CreateStrokeStyle(sp, nullptr, 0, &round);
    dc->DrawGeometry(g.Get(), Gfx::Get().Brush(c), w, round.Get());
}

D2D1_COLOR_F LevelColor(float level, bool charging) {
    if (charging) return Rgba(52, 199, 89);
    if (level <= 0.2f) return Rgba(255, 69, 58);
    return Rgba(52, 199, 89);
}
} // namespace

namespace widgets {
std::vector<D2D1_RECT_F> Grid(int n, int cols, float x, float y, float size, float gap) {
    std::vector<D2D1_RECT_F> out;
    cols = std::max(1, cols);
    for (int i = 0; i < n; ++i) {
        const float l = x + (i % cols) * (size + gap), t = y + (i / cols) * (size + gap);
        out.push_back(D2D1::RectF(l, t, l + size, t + size));
    }
    return out;
}

std::vector<int> MonthCells(int year, int month, bool mondayFirst) {
    const int lead = (Weekday(year, month, 1) + (mondayFirst ? 6 : 0)) % 7;
    std::vector<int> cells(lead, 0);
    for (int d = 1; d <= DaysIn(year, month); ++d) cells.push_back(d);
    while (cells.size() % 7) cells.push_back(0);
    return cells;
}
} // namespace widgets

DesktopWidgets::~DesktopWidgets() {
    if (hwnd_) KillTimer(hwnd_, kMinuteTimer);
}

bool DesktopWidgets::Create() {
    if (!CreateWindowFor(L"MacClone.Widgets", WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WS_POPUP, nullptr, L"MacClone Widgets")) return false;
    UseGlassRegion();
    return true;
}

void DesktopWidgets::Configure() {
    const Config& c = App::Get().Cfg();
    shown_.clear();
    if (c.widgetClock) shown_.push_back(kClock);
    if (c.widgetCalendar) shown_.push_back(kCalendar);
    if (c.widgetBatteries) shown_.push_back(kBatteries);
    if (c.widgetMusic) shown_.push_back(kMusic);
    if (shown_.empty()) {
        Show(false);
        KillTimer(hwnd_, kMinuteTimer);
        return;
    }
    // Two to a row, in the top corner of the screen under the menu bar.
    const int cols = std::min<int>(2, static_cast<int>(shown_.size()));
    const int rows = (static_cast<int>(shown_.size()) + cols - 1) / cols;
    const float pad = 24.0f; // room for the shadows
    const float W = cols * kSize + (cols - 1) * kGap + 2 * pad, H = rows * kSize + (rows - 1) * kGap + 2 * pad;
    rects_ = widgets::Grid(static_cast<int>(shown_.size()), cols, pad, pad, kSize, kGap);
    UpdateScale();
    const RECT m = App::Get().MonitorRect();
    const int w = static_cast<int>(std::lround(W * scale_)), h = static_cast<int>(std::lround(H * scale_));
    const int top = m.top + App::Get().MenuBarHeight() + static_cast<int>(std::lround((kMargin - pad) * scale_));
    const int left = c.widgetsLeft ? m.left + static_cast<int>(std::lround((kMargin - pad) * scale_))
                                   : m.right - w - static_cast<int>(std::lround((kMargin - pad) * scale_));
    SetBounds(left, top, w, h);
    if (!Visible()) Show(true, false);
    apps::SinkToDesktop(hwnd_);
    Arm();
    Repaint();
}

void DesktopWidgets::KeepDown() {
    if (Visible()) apps::SinkToDesktop(hwnd_);
}

// The clock's hands move once a minute: wake just after the next one starts.
void DesktopWidgets::Arm() {
    if (std::find(shown_.begin(), shown_.end(), kClock) == shown_.end() &&
        std::find(shown_.begin(), shown_.end(), kCalendar) == shown_.end()) {
        KillTimer(hwnd_, kMinuteTimer);
        return;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    const UINT ms = (60 - st.wSecond) * 1000 - st.wMilliseconds + 40;
    SetTimer(hwnd_, kMinuteTimer, std::max<UINT>(ms, 500), nullptr);
}

SYSTEMTIME DesktopWidgets::Now() const {
    if (useTestTime_) return testTime_;
    SYSTEMTIME st;
    GetLocalTime(&st);
    return st;
}

void DesktopWidgets::DropCaches() {
    for (auto& c : cache_) c = glass::Cache();
    art_ = mediaui::ArtImage();
}

void DesktopWidgets::OnClick(int id) {
    if (id == kIdPlay) {
        media::Send(media::Command::PlayPause);
        return;
    }
    const int i = id - kIdWidget0;
    if (i < 0 || i >= static_cast<int>(shown_.size())) return;
    switch (shown_[i]) {
    case kClock: apps::OpenAsync(L"ms-clock:"); break;
    case kCalendar: App::Get().ToggleCalendar(); break;
    case kBatteries: apps::OpenAsync(L"ms-settings:batterysaver"); break;
    case kMusic: App::Get().ToggleMusic(false); break;
    default: break;
    }
}

LRESULT DesktopWidgets::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kMinuteTimer) {
        Arm();
        Repaint();
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return ImmSurface::HandleMore(m, w, l);
}

void DesktopWidgets::DrawUI(ID2D1DeviceContext* dc) {
    for (size_t i = 0; i < shown_.size() && i < rects_.size(); ++i) {
        const D2D1_RECT_F r = rects_[i];
        DrawGlass(dc, cache_[shown_[i]], r, 24, true, 0.04f);
        HitArea(kIdWidget0 + static_cast<int>(i), r);
        switch (shown_[i]) {
        case kClock: DrawClock(dc, r); break;
        case kCalendar: DrawCalendar(dc, r); break;
        case kBatteries: DrawBatteries(dc, r); break;
        case kMusic: DrawMusic(dc, r); break;
        default: break;
        }
    }
}

void DesktopWidgets::DrawClock(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const SYSTEMTIME st = Now();
    const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const float R = (r.right - r.left) / 2 - 12;
    // The face: white by day, dark at night (6 PM to 6 AM), like the Mac's.
    const bool night = st.wHour >= 18 || st.wHour < 6;
    const D2D1_COLOR_F face = night ? Rgba(28, 28, 30) : Rgba(255, 255, 255);
    const D2D1_COLOR_F ink = night ? Rgba(255, 255, 255) : Rgba(28, 28, 30);
    FillCircle(dc, cx, cy, R, face);
    // Minute marks, the hours a little longer.
    for (int i = 0; i < 60; ++i) {
        const float a = i * kPi / 30;
        const bool hour = i % 5 == 0;
        const float r0 = R - (hour ? 7.5f : 4.0f), r1 = R - 2.5f;
        Line(dc, D2D1::Point2F(cx + r0 * std::sin(a), cy - r0 * std::cos(a)), D2D1::Point2F(cx + r1 * std::sin(a), cy - r1 * std::cos(a)),
             Alpha(ink, hour ? 0.75f : 0.25f), hour ? 1.6f : 1.0f);
    }
    for (int h = 1; h <= 12; ++h) {
        const float a = h * kPi / 6, rr = R - 18;
        const float x = cx + rr * std::sin(a), y = cy - rr * std::cos(a);
        Text(dc, std::to_wstring(h), D2D1::RectF(x - 12, y - 9, x + 12, y + 9), 12.5f, ink, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    // The day, small, under the middle.
    wchar_t day[32] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d", day, 32, nullptr);
    Text(dc, day, D2D1::RectF(cx - 40, cy + R * 0.28f, cx + 40, cy + R * 0.28f + 16), 10.5f, Alpha(ink, 0.55f), kCenter,
         DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float mins = st.wMinute + st.wSecond / 60.0f;
    const float hours = (st.wHour % 12) + mins / 60.0f;
    const float ha = hours * kPi / 6, ma = mins * kPi / 30;
    Line(dc, D2D1::Point2F(cx, cy), D2D1::Point2F(cx + R * 0.5f * std::sin(ha), cy - R * 0.5f * std::cos(ha)), ink, 4.2f);
    Line(dc, D2D1::Point2F(cx, cy), D2D1::Point2F(cx + R * 0.8f * std::sin(ma), cy - R * 0.8f * std::cos(ma)), ink, 3.0f);
    FillCircle(dc, cx, cy, 4.0f, th.accent);
    FillCircle(dc, cx, cy, 1.6f, face);
}

void DesktopWidgets::DrawCalendar(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const SYSTEMTIME st = Now();
    const bool monFirst = FirstDayMonday() != 0;
    const D2D1_RECT_F p = Inset(r, 14, 12);
    Text(dc, MonthName(st.wMonth, false), D2D1::RectF(p.left + 2, p.top, p.right, p.top + 18), 12.5f, Rgba(255, 69, 58), kLeft,
         DWRITE_FONT_WEIGHT_BOLD);
    const auto cells = widgets::MonthCells(st.wYear, st.wMonth, monFirst);
    const int rows = static_cast<int>(cells.size()) / 7;
    const float cw = (p.right - p.left) / 7;
    const float top = p.top + 22;
    // Weekday letters.
    const wchar_t* sun = L"SMTWTFS";
    for (int c = 0; c < 7; ++c) {
        const wchar_t letter[2] = {sun[(c + (monFirst ? 1 : 0)) % 7], 0};
        Text(dc, letter, D2D1::RectF(p.left + c * cw, top, p.left + (c + 1) * cw, top + 14), 9.0f, th.text3, kCenter,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    const float rh = std::min(17.0f, (p.bottom - top - 16) / rows);
    for (size_t i = 0; i < cells.size(); ++i) {
        const int d = cells[i];
        if (!d) continue;
        const int c = static_cast<int>(i % 7), row = static_cast<int>(i / 7);
        const D2D1_RECT_F cell = D2D1::RectF(p.left + c * cw, top + 16 + row * rh, p.left + (c + 1) * cw, top + 16 + (row + 1) * rh);
        const bool today = d == st.wDay;
        const bool weekend = monFirst ? c >= 5 : (c == 0 || c == 6);
        if (today) FillCircle(dc, (cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2, rh * 0.48f, Rgba(255, 69, 58));
        Text(dc, std::to_wstring(d), cell, 9.5f, today ? Rgba(255, 255, 255) : (weekend ? th.text2 : th.text), kCenter,
             today ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
}

void DesktopWidgets::DrawBatteries(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    struct Item {
        float level;
        bool charging;
        int kind; // -1 laptop, else bt::Kind
    };
    std::vector<Item> items;
    const sys::Status s = sys::Get();
    if (s.hasBattery) items.push_back({s.battery, s.charging, -1});
    for (const auto& d : bt::Devices())
        if (d.connected && d.battery >= 0 && items.size() < 4) items.push_back({d.battery / 100.0f, false, static_cast<int>(d.kind)});
    const D2D1_COLOR_F track = th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.08f);
    if (items.empty()) {
        const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2 - 10;
        GBattery(dc, D2D1::RectF(cx - 22, cy - 22, cx + 22, cy + 22), th.text2, 1.0f, true);
        Text(dc, mc::T(L"Tanpa baterai", L"No battery"), D2D1::RectF(r.left + 8, cy + 26, r.right - 8, cy + 44), 12.0f, th.text2, kCenter,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        return;
    }
    if (items.size() == 1) {
        // One battery: a big ring with the percent inside.
        const Item& it = items[0];
        const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2 - 4, R = 44;
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), Gfx::Get().Brush(track), 8);
        Arc(dc, cx, cy, R, it.level, LevelColor(it.level, it.charging), 8);
        if (it.kind < 0) GLaptop(dc, D2D1::RectF(cx - 13, cy - 24, cx + 13, cy - 2), th.text);
        else GDeviceKind(dc, D2D1::RectF(cx - 13, cy - 24, cx + 13, cy - 2), th.text, it.kind);
        Text(dc, std::to_wstring(static_cast<int>(std::lround(it.level * 100))) + L"%", D2D1::RectF(cx - 40, cy, cx + 40, cy + 22), 17.0f,
             th.text, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (it.charging) Text(dc, mc::T(L"Mengisi", L"Charging"), D2D1::RectF(r.left, r.bottom - 26, r.right, r.bottom - 10), 10.5f,
                              th.text2, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        return;
    }
    // Two to four: small rings in a square, each with its device and its percent.
    const auto cells = widgets::Grid(static_cast<int>(items.size()), 2, r.left + 12, r.top + 12, (r.right - r.left - 24 - 8) / 2, 8);
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        const D2D1_RECT_F c = cells[i];
        const float cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2 - 6, R = 22;
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), Gfx::Get().Brush(track), 5);
        Arc(dc, cx, cy, R, it.level, LevelColor(it.level, it.charging), 5);
        const D2D1_RECT_F g = D2D1::RectF(cx - 10, cy - 10, cx + 10, cy + 10);
        if (it.kind < 0) GLaptop(dc, g, th.text);
        else GDeviceKind(dc, g, th.text, it.kind);
        Text(dc, std::to_wstring(static_cast<int>(std::lround(it.level * 100))) + L"%", D2D1::RectF(c.left, cy + R + 2, c.right, cy + R + 16),
             10.0f, th.text2, kCenter, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
}

void DesktopWidgets::DrawMusic(ID2D1DeviceContext* dc, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const media::NowPlaying n = media::Current();
    const D2D1_RECT_F p = Inset(r, 14, 14);
    const D2D1_RECT_F artR = D2D1::RectF(p.left, p.top, p.left + 62, p.top + 62);
    art_.Update(dc);
    mediaui::DrawArt(dc, art_, artR, 10);
    if (!n.has) {
        Text(dc, mc::T(L"Tidak ada musik", L"Not Playing"), D2D1::RectF(p.left, p.bottom - 38, p.right, p.bottom - 20), 13.0f, th.text, kLeft,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, mc::T(L"Putar lagu di app mana saja", L"Play music in any app"), D2D1::RectF(p.left, p.bottom - 20, p.right, p.bottom - 4),
             10.5f, th.text2);
        return;
    }
    // Play or pause, in the corner across from the art.
    const D2D1_RECT_F btn = D2D1::RectF(p.right - 34, p.top + 2, p.right, p.top + 36);
    HitArea(kIdPlay, btn);
    FillCircle(dc, (btn.left + btn.right) / 2, (btn.top + btn.bottom) / 2, 17,
               Hover(kIdPlay) ? (th.dark ? Rgba(255, 255, 255, 0.24f) : Rgba(0, 0, 0, 0.12f))
                              : (th.dark ? Rgba(255, 255, 255, 0.14f) : Rgba(0, 0, 0, 0.07f)));
    if (n.playing) GPause(dc, Inset(btn, 10, 10), th.text);
    else GPlay(dc, Inset(btn, 10, 10), th.text);
    Text(dc, n.title.empty() ? mc::T(L"Tanpa judul", L"Untitled") : n.title, D2D1::RectF(p.left, p.bottom - 40, p.right, p.bottom - 22), 13.0f,
         th.text, kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, n.artist.empty() ? mediaui::FriendlyApp(n.app) : n.artist, D2D1::RectF(p.left, p.bottom - 21, p.right, p.bottom - 4), 11.0f, th.text2);
}
