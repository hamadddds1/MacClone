#include "settings.h"
#include "crash.h"
#include "wall.h"

#include "tray.h"
#include "updater.h"
#include "notify.h"
#include "menu.h"

#include "dock.h"
#include "winanim.h"

#include <shobjidl.h>
#include <windowsx.h>

#include <cmath>

using namespace ui;

namespace {
const float kWinW = 880, kWinH = 600;
const float kShadow = 30;
const float kSide = 210;
const float kTitleH = 46;
const UINT kMsgApply = WM_APP + 70;
// Settings are applied a little after a change, once the toggle has finished sliding: applying
// rebuilds the theme, text and other windows, and doing that mid-animation made the knob jump.
// While a slider is dragged, changes are applied at most this often.
const UINT_PTR kApplyTimer = 71;
const UINT kApplyDelayMs = 260;

enum : int {
    kIdClose = 1,
    kIdMin = 2,
    kIdSide0 = 10,
    kIdModule0 = 40,      // module rows
    kIdModuleToggle0 = 60,
    kIdModuleOpen = 80,
    kIdW = 100,           // page widgets start here
};

struct ModuleInfo {
    const wchar_t* nameId;
    const wchar_t* nameEn;
    const wchar_t* descId;
    const wchar_t* descEn;
    int page;
};
const ModuleInfo kModulesInfo[] = {
    {L"Dock", L"Dock", L"App yang disematkan dan yang lagi jalan, folder Downloads dan Tong Sampah, dengan efek perbesar.",
     L"Pinned and running apps, Downloads and Trash, with magnification.", SettingsWindow::kDockPage},
    {L"Menu Bar", L"Menu Bar", L"Bar di atas: menu app yang aktif, Wi-Fi, baterai, volume dan jam.",
     L"The bar at the top: the active app's menus, Wi-Fi, battery, volume and the clock.", SettingsWindow::kMenuBarPage},
    {L"Control Center", L"Control Center", L"Wi-Fi, Bluetooth, Jangan Ganggu, mode gelap, kecerahan, volume dan media.",
     L"Wi-Fi, Bluetooth, Do Not Disturb, dark mode, brightness, volume and media.", SettingsWindow::kModules},
    {L"Launcher", L"Launcher", L"Alt+Spasi untuk cari app, file, web dan hitung cepat. Plus grid semua app.",
     L"Alt+Space to search apps, files, the web and do quick math. Plus a grid of every app.", SettingsWindow::kLauncherPage},
    {L"Notifikasi", L"Notifications", L"Banner ala Mac di kanan atas dan daftar notifikasi di bawah kalender.",
     L"Mac-style banners at the top right and a list under the calendar.", SettingsWindow::kNotifyPage},
    {L"Background Dock", L"Dock Background", L"GIF pilihanmu atau animasi bawaan (ASCII, bintang, aurora) di belakang dock.",
     L"Your own GIF or a built-in animation (ASCII, stars, aurora) behind the dock.", SettingsWindow::kDockPage},
    {L"Hot Corners", L"Hot Corners", L"Arahkan mouse ke pojok layar untuk membuka sesuatu.",
     L"Move the pointer into a screen corner to open something.", SettingsWindow::kCornersPage},
    {L"Animasi Jendela", L"Window Animations", L"Efek genie saat minimize dan buka dari dock. Eksperimen, mati otomatis di game.",
     L"Genie effect when minimizing and opening from the dock. Experimental, off in games.", SettingsWindow::kWinAnimPage},
    {L"Overlay Performa", L"Performance Overlay", L"FPS, waktu per frame, CPU dan RAM MacClone di pojok layar.",
     L"FPS, frame time, CPU and RAM of MacClone in a screen corner.", SettingsWindow::kSystemPage},
};
const int kModuleCount = static_cast<int>(std::size(kModulesInfo));

bool* ModuleFlag(Config& c, int m) {
    switch (m) {
    case 0: return &c.modDock;
    case 1: return &c.modMenuBar;
    case 2: return &c.modControlCenter;
    case 3: return &c.modLauncher;
    case 4: return &c.modNotifications;
    case 6: return &c.modHotCorners;
    case 8: return &c.modPerfOverlay;
    default: return nullptr;
    }
}

bool ModuleOn(const Config& c, int m) {
    if (m == 5) return c.dockBg != 0;
    if (m == 7) return c.winAnim;
    return *ModuleFlag(const_cast<Config&>(c), m);
}

const wchar_t* PageName(int p) {
    switch (p) {
    case SettingsWindow::kModules: return mc::T(L"Modul", L"Modules");
    case SettingsWindow::kLook: return mc::T(L"Tampilan", L"Appearance");
    case SettingsWindow::kDockPage: return L"Dock";
    case SettingsWindow::kMenuBarPage: return L"Menu Bar";
    case SettingsWindow::kLauncherPage: return L"Launcher";
    case SettingsWindow::kNotifyPage: return mc::T(L"Notifikasi", L"Notifications");
    case SettingsWindow::kCornersPage: return L"Hot Corners";
    case SettingsWindow::kWinAnimPage: return mc::T(L"Animasi Jendela", L"Window Animations");
    case SettingsWindow::kSystemPage: return mc::T(L"Sistem & Performa", L"System & Performance");
    case SettingsWindow::kAbout: return mc::T(L"Tentang", L"About");
    }
    return L"";
}

// One icon per feature, never shared between two different features (see the icon table in the
// README). Each is drawn by MacClone (ui.cpp), in the spirit of the matching macOS setting.
void PageGlyph(ID2D1DeviceContext* dc, int p, const D2D1_RECT_F& r, D2D1_COLOR_F c) {
    switch (p) {
    case SettingsWindow::kModules: GGrid(dc, r, c); break;        // all modules: tiles
    case SettingsWindow::kLook: GAppearance(dc, r, c); break;     // light / dark circle
    case SettingsWindow::kDockPage: GDock(dc, r, c); break;       // dock bar
    case SettingsWindow::kMenuBarPage: GMenuBar(dc, r, c); break; // bar along the top
    case SettingsWindow::kLauncherPage: GSearch(dc, r, c); break; // magnifier (search)
    case SettingsWindow::kNotifyPage: GBell(dc, r, c); break;     // bell
    case SettingsWindow::kCornersPage: GCorners(dc, r, c); break; // screen corners
    case SettingsWindow::kWinAnimPage: GGenie(dc, r, c); break;   // window pouring into the dock
    case SettingsWindow::kSystemPage: GGear(dc, r, c); break;     // gear: system
    default: GInfo(dc, r, c); break;                              // about
    }
}

// Module rows on the Modules page.
void ModuleGlyph(ID2D1DeviceContext* dc, int m, const D2D1_RECT_F& r, D2D1_COLOR_F c) {
    switch (m) {
    case 0: GDock(dc, r, c); break;
    case 1: GMenuBar(dc, r, c); break;
    case 2: GControlCenter(dc, r, c); break; // two toggles
    case 3: GSearch(dc, r, c); break;
    case 4: GBell(dc, r, c); break;
    case 5: GSparkles(dc, r, c); break;      // animated background
    case 6: GCorners(dc, r, c); break;
    case 7: GGenie(dc, r, c); break;
    default: GGauge(dc, r, c); break;        // performance overlay
    }
}

D2D1_COLOR_F ModuleColor(int m) {
    const D2D1_COLOR_F cols[] = {Rgba(48, 176, 199), Rgba(99, 99, 102), Rgba(142, 142, 147), Rgba(10, 132, 255), Rgba(255, 59, 48),
                                 Rgba(255, 159, 10), Rgba(52, 199, 89), Rgba(88, 86, 214), Rgba(255, 45, 85)};
    return cols[m % std::size(cols)];
}

D2D1_COLOR_F PageColor(int p) {
    // Each page its own color, like the tiles in macOS settings.
    const D2D1_COLOR_F cols[] = {Rgba(10, 132, 255), Rgba(28, 28, 30),  Rgba(48, 176, 199), Rgba(99, 99, 102),
                                 Rgba(0, 122, 255),  Rgba(255, 59, 48), Rgba(52, 199, 89),  Rgba(88, 86, 214),
                                 Rgba(142, 142, 147), Rgba(120, 120, 128)};
    return cols[p % std::size(cols)];
}

std::wstring PickFile(HWND owner, const wchar_t* filterName, const wchar_t* filter) {
    std::wstring out;
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return out;
    COMDLG_FILTERSPEC spec = {filterName, filter};
    dlg->SetFileTypes(1, &spec);
    if (SUCCEEDED(dlg->Show(owner))) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
            }
        }
    }
    return out;
}

// Wrapping text formats, made once (DirectWrite formats don't depend on the GPU device).
IDWriteTextFormat* WrapFont(float px) {
    static ComPtr<IDWriteTextFormat> f12, f125;
    static std::wstring family;
    if (family != ui::FontFamily()) {
        family = ui::FontFamily();
        f12.Reset();
        f125.Reset();
    }
    ComPtr<IDWriteTextFormat>& f = px < 12.25f ? f12 : f125;
    if (!f)
        Gfx::Get().DWrite()->CreateTextFormat(family.c_str(), ui::FontCollection(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, px, L"", &f);
    return f.Get();
}

const wchar_t* CornerAction(int a) {
    switch (a) {
    case 0: return mc::T(L"Tidak ada", L"Nothing");
    case 1: return mc::T(L"Grid Apps", L"Apps grid");
    case 2: return L"Control Center";
    case 3: return mc::T(L"Desktop", L"Desktop");
    case 4: return mc::T(L"Kunci", L"Lock");
    case 5: return mc::T(L"Notifikasi", L"Notifications");
    case 6: return L"Mission Control";
    case 7: return mc::T(L"Layar Mati", L"Screen Off");
    case 8: return L"Spotlight";
    case 9: return mc::T(L"Riwayat Clipboard", L"Clipboard History");
    case 10: return mc::T(L"Jangan Ganggu", L"Do Not Disturb");
    case 11: return mc::T(L"Screenshot", L"Screenshot");
    case 12: return L"Live Text";
    case 13: return L"Stage Manager";
    case 14: return mc::T(L"Screensaver", L"Screen Saver");
    }
    return L"";
}
} // namespace

bool SettingsWindow::Create() {
    return CreateWindowFor(L"MacClone.Settings", WS_EX_APPWINDOW, WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU, nullptr,
                           mc::T(L"Pengaturan MacClone", L"MacClone Settings"));
}

void SettingsWindow::Open(int page) {
    if (page >= 0 && page < kPageCount) {
        page_ = page;
        scroll_ = 0;
    }
    if (!Visible()) {
        scale_ = App::Get().MonitorScale();
        const RECT m = App::Get().WorkRect();
        const int w = static_cast<int>((kWinW + 2 * kShadow) * scale_), h = static_cast<int>((kWinH + 2 * kShadow) * scale_);
        SetBounds(m.left + ((m.right - m.left) - w) / 2, m.top + ((m.bottom - m.top) - h) / 2, w, h);
        UpdateScale();
        const int s = static_cast<int>(kShadow * scale_);
        SetHitRects({RECT{s, s, w - s, h - s}});
        UseGlassRegion();
        Show(true, true);
        AnimateOpen(0.94f, w / 2.0f, h / 2.0f, 0.22f);
    } else if (IsIconic(hwnd_)) {
        ShowWindow(hwnd_, SW_RESTORE);
    }
    SetForegroundWindow(hwnd_);
    Repaint();
}

void SettingsWindow::Close() {
    if (applyPending_) {
        KillTimer(hwnd_, kApplyTimer);
        applyPending_ = false;
    }
    if (changed_) {
        changed_ = false;
        App::Get().SaveConfig();
        App::Get().ApplyConfig();
    }
    if (Visible() && !Closing()) AnimateClose(0.96f, 0.16f);
}

bool SettingsWindow::Clicked(int id) {
    if (clicked_ != id) return false;
    clicked_ = -1;
    return true;
}

bool SettingsWindow::Slid(int id, float& t) {
    if (slid_ != id) return false;
    t = slideT_;
    slid_ = -1;
    return true;
}

void SettingsWindow::OnClick(int id) {
    clicked_ = id;
    Repaint();
}

void SettingsWindow::OnSlide(int id, float t, bool done) {
    if (t < 0) return;
    slid_ = id;
    slideT_ = t;
    if (done) PostMessageW(hwnd_, kMsgApply, 0, 0);
    Repaint();
}

void SettingsWindow::OnWheel(float notches) {
    scroll_ = mc::Clamp(scroll_ - notches * 60, 0, std::max(0.0f, scrollMax_));
    Repaint();
}

bool SettingsWindow::OnKey(WPARAM vk) {
    if (vk == VK_ESCAPE || (vk == 'W' && GetKeyState(VK_CONTROL) < 0)) {
        Close();
        return true;
    }
    if (vk == VK_DOWN || vk == VK_UP) {
        page_ = (page_ + (vk == VK_DOWN ? 1 : kPageCount - 1)) % kPageCount;
        scroll_ = 0;
        return true;
    }
    return false;
}

bool SettingsWindow::ExtraAnimating() {
    // Frames run only while the window is on screen and something moves: a page or preview is
    // coming in, or a live preview is showing. Minimized or closed, it costs nothing.
    if (!Visible() || Closing() || IsIconic(hwnd_)) return false;
    const double now = Gfx::Get().FrameNow();
    if (now - pageChangedAt_ < 0.34 || now - moduleChangedAt_ < 0.32) return true;
    if (App::Get().Cfg().reduceMotion) return false;
    if (page_ == kModules) return true; // every module has a moving preview
    return page_ == kDockPage && App::Get().Cfg().dockBg != 0;
}

bool SettingsWindow::DragsWindow(float x, float y) {
    // The title bar, except over the traffic lights.
    return y >= kShadow && y < kShadow + kTitleH && x > kShadow + 80 && x < Dw() - kShadow;
}

void SettingsWindow::OnWindowMoved() { App::Get().GlassChanged(); }

LRESULT SettingsWindow::HandleMore(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(hwnd_, &p);
        const float x = p.x / scale_, y = p.y / scale_;
        // The title bar drags the window, except over the traffic lights.
        (void)x;
        (void)y;
        return HTCLIENT; // the title bar drag is MacClone's own (DragsWindow), so the glass keeps up

    }
    case WM_MOVE: {
        // Dragged by its title bar: keep our idea of the window position current.
        RECT r;
        GetWindowRect(hwnd_, &r);
        x_ = r.left;
        y_ = r.top;
        return 0;
    }
    case WM_TIMER:
        if (w == kApplyTimer) {
            KillTimer(hwnd_, kApplyTimer);
            applyPending_ = false;
            PostMessageW(hwnd_, kMsgApply, 0, 0);
            return 0;
        }
        break;
    case kMsgApply:
        if (changed_) {
            changed_ = false;
            App::Get().SaveConfig();
            App::Get().ApplyConfig();
        }
        return 0;
    case WM_MC_DOCKBG:
        preview_.OnLoaded();
        Repaint();
        return 0;
    case WM_CLOSE:
        Close();
        return 0;
    }
    return Surface::Handle(m, w, l);
}

// ---------------------------------------------------------------------------------------------
// Drawing

void SettingsWindow::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F win = D2D1::RectF(kShadow, kShadow, Dw() - kShadow, Dh() - kShadow);
    DrawGlass(dc, cache_, win, 14, true, 0.30f);
    // Sidebar is a touch lighter, like on a Mac.
    const D2D1_RECT_F side = D2D1::RectF(win.left, win.top, win.left + kSide, win.bottom);
    dc->PushAxisAlignedClip(side, D2D1_ANTIALIAS_MODE_ALIASED);
    FillRR(dc, D2D1::RectF(side.left, side.top, side.right + 20, side.bottom), 14, th.dark ? Rgba(255, 255, 255, 0.04f) : Rgba(255, 255, 255, 0.35f));
    dc->PopAxisAlignedClip();
    dc->FillRectangle(D2D1::RectF(side.right, win.top, side.right + 1, win.bottom), Gfx::Get().Brush(th.separator));

    // Traffic lights (our own drawing).
    {
        const float cy = win.top + 22;
        const D2D1_COLOR_F reds[3] = {Rgba(255, 95, 87), Rgba(254, 188, 46), Rgba(140, 140, 140, 0.5f)};
        const bool hot = MouseX() >= win.left + 10 && MouseX() <= win.left + 80 && MouseY() >= win.top && MouseY() <= win.top + 40;
        for (int i = 0; i < 3; ++i) {
            const float cx = win.left + 22 + i * 20;
            if (i < 2) HitArea(i == 0 ? kIdClose : kIdMin, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8));
            FillCircle(dc, cx, cy, 6.2f, reds[i]);
            if (hot && i == 0) GClose(dc, D2D1::RectF(cx - 3.2f, cy - 3.2f, cx + 3.2f, cy + 3.2f), Rgba(90, 0, 0, 0.8f));
            if (hot && i == 1)
                dc->FillRectangle(D2D1::RectF(cx - 3.5f, cy - 0.6f, cx + 3.5f, cy + 0.6f), Gfx::Get().Brush(Rgba(120, 70, 0, 0.9f)));
        }
    }
    if (Clicked(kIdClose)) {
        Close();
        return;
    }
    if (Clicked(kIdMin)) ShowWindow(hwnd_, SW_MINIMIZE);

    DrawSidebar(dc);

    // Title of the page.
    Text(dc, PageName(page_), D2D1::RectF(side.right + 24, win.top + 8, win.right - 20, win.top + kTitleH), 17.0f, th.text, ui::kLeft,
         DWRITE_FONT_WEIGHT_BOLD);
    content_ = D2D1::RectF(side.right + 1, win.top + kTitleH + 4, win.right, win.bottom - 6);
    DrawPage(dc);

    if (changed_ && !applyPending_) {
        // Apply a moment later, after the toggle has slid across, so the animation stays smooth.
        applyPending_ = true;
        SetTimer(hwnd_, kApplyTimer, kApplyDelayMs, nullptr);
    }
}

float SidebarRowY(int p) { return kShadow + kTitleH + 4 + p * 32 + (p > SettingsWindow::kModules ? 8 : 0); }

void SettingsWindow::DrawSidebar(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    {
        const float py = Spring(1000, SidebarRowY(page_), 26.0f, 0.86f);
        FillRR(dc, D2D1::RectF(kShadow + 10, py, kShadow + kSide - 10, py + 30), 7, th.accent);
    }
    float y = kShadow + kTitleH + 4;
    for (int p = 0; p < kPageCount; ++p) {
        const D2D1_RECT_F r = D2D1::RectF(kShadow + 10, y, kShadow + kSide - 10, y + 30);
        const int id = kIdSide0 + p;
        HitArea(id, r);
        if (Clicked(id)) {
            page_ = p;
            scroll_ = 0;
        }
        if (p != page_ && Hover(id)) FillRR(dc, r, 7, th.hover);
        const D2D1_RECT_F ic = D2D1::RectF(r.left + 6, r.top + 5, r.left + 26, r.top + 25);
        FillRR(dc, ic, 5, PageColor(p));
        PageGlyph(dc, p, Inset(ic, 3.5f, 3.5f), Rgba(255, 255, 255));
        Text(dc, PageName(p), D2D1::RectF(r.left + 34, r.top, r.right - 6, r.bottom), 13.0f,
             p == page_ ? th.onAccent : th.text, ui::kLeft, p == page_ ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        y += 32;
        if (p == kModules) y += 8;
    }
}

bool SettingsWindow::InView(const D2D1_RECT_F& r) const { return r.bottom > content_.top && r.top < content_.bottom; }

D2D1_RECT_F SettingsWindow::Card(ID2D1DeviceContext* dc, float height) {
    const auto& th = Th();
    const D2D1_RECT_F r = D2D1::RectF(content_.left + 24, content_.top + ly_ - scroll_, content_.right - 24, content_.top + ly_ - scroll_ + height);
    if (InView(r)) {
        FillRR(dc, r, 10, th.dark ? Rgba(255, 255, 255, 0.06f) : Rgba(255, 255, 255, 0.55f));
        StrokeRR(dc, r, 10, th.dark ? Rgba(255, 255, 255, 0.07f) : Rgba(0, 0, 0, 0.06f));
    }
    ly_ += height + 8;
    return r;
}

void SettingsWindow::Heading(ID2D1DeviceContext* dc, const std::wstring& text) {
    ly_ += 6;
    const D2D1_RECT_F r = D2D1::RectF(content_.left + 30, content_.top + ly_ - scroll_, content_.right - 24, content_.top + ly_ - scroll_ + 22);
    if (InView(r)) Text(dc, text, r, 13.0f, Th().text2, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    ly_ += 24;
}

void SettingsWindow::Note(ID2D1DeviceContext* dc, const std::wstring& text, bool warning) {
    const float w = content_.right - content_.left - 60;
    const float lines = std::max(1.0f, std::ceil(Measure(text, 12.0f).width / w));
    const float h = lines * 17 + 6;
    const D2D1_RECT_F r = D2D1::RectF(content_.left + 30, content_.top + ly_ - scroll_, content_.right - 30, content_.top + ly_ - scroll_ + h);
    if (InView(r)) {
        if (IDWriteTextFormat* f = WrapFont(12.0f))
            dc->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), f, r,
                          Gfx::Get().Brush(warning ? Th().danger : Th().text2));
    }
    ly_ += h + 6;
}

void SettingsWindow::ToggleRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::wstring& sub, bool& value) {
    const D2D1_RECT_F r = Card(dc, sub.empty() ? 44.0f : 56.0f);
    if (!InView(r)) return;
    const auto& th = Th();
    if (Clicked(id)) {
        value = !value;
        Changed();
    }
    HitArea(id, r);
    if (sub.empty()) {
        Text(dc, label, D2D1::RectF(r.left + 14, r.top, r.right - 70, r.bottom), 13.0f, th.text);
    } else {
        Text(dc, label, D2D1::RectF(r.left + 14, r.top + 9, r.right - 70, r.top + 28), 13.0f, th.text);
        Text(dc, sub, D2D1::RectF(r.left + 14, r.top + 28, r.right - 70, r.bottom - 8), 11.5f, th.text3);
    }
    const float cy = (r.top + r.bottom) / 2;
    Toggle(dc, id, D2D1::RectF(r.right - 54, cy - 11, r.right - 14, cy + 11), value);
}

void SettingsWindow::SliderRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, int& value, int lo, int hi,
                               const std::wstring& unit) {
    const D2D1_RECT_F r = Card(dc, 48.0f);
    if (!InView(r)) return;
    const auto& th = Th();
    float t;
    if (Slid(id, t)) {
        const int v = lo + static_cast<int>(std::round(t * (hi - lo)));
        if (v != value) {
            value = v;
            Changed();
        }
    }
    Text(dc, label, D2D1::RectF(r.left + 14, r.top, r.left + 210, r.bottom), 13.0f, th.text);
    Text(dc, std::to_wstring(value) + unit, D2D1::RectF(r.right - 70, r.top, r.right - 14, r.bottom), 12.5f, th.text2, ui::kRight);
    const float cy = (r.top + r.bottom) / 2;
    Slider(dc, id, D2D1::RectF(r.left + 220, cy - 10, r.right - 80, cy + 10), (value - lo) / static_cast<float>(std::max(1, hi - lo)));
}

void SettingsWindow::ChoiceRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::vector<std::wstring>& options,
                               int& value) {
    const D2D1_RECT_F r = Card(dc, 48.0f);
    if (!InView(r)) return;
    for (size_t i = 0; i < options.size(); ++i)
        if (Clicked(id + static_cast<int>(i)) && value != static_cast<int>(i)) {
            value = static_cast<int>(i);
            Changed();
        }
    Text(dc, label, D2D1::RectF(r.left + 14, r.top, r.left + 200, r.bottom), 13.0f, Th().text);
    float w = 0;
    for (const auto& o : options) w += Measure(o, 12.0f).width + 22;
    w = std::min(w, r.right - r.left - 220);
    const float cy = (r.top + r.bottom) / 2;
    Segmented(dc, id, D2D1::RectF(r.right - 14 - w, cy - 13, r.right - 14, cy + 13), options, value);
}

bool SettingsWindow::ButtonRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::wstring& button, bool primary) {
    const D2D1_RECT_F r = Card(dc, 48.0f);
    if (!InView(r)) return false;
    Text(dc, label, D2D1::RectF(r.left + 14, r.top, r.right - 200, r.bottom), 13.0f, Th().text);
    const float bw = Measure(button, 12.5f).width + 28;
    const float cy = (r.top + r.bottom) / 2;
    Button(dc, id, D2D1::RectF(r.right - 14 - bw, cy - 13, r.right - 14, cy + 13), button, primary);
    return Clicked(id);
}

void SettingsWindow::DrawPage(ID2D1DeviceContext* dc) {
    ly_ = 8;
    if (page_ != shownPage_) {
        shownPage_ = page_;
        pageChangedAt_ = Gfx::Get().FrameNow();
    }
    // The new page slides up a little and fades in (about 0.3 s, eased), drawn on the GPU.
    const float pk = App::Get().Cfg().reduceMotion ? 1.0f : mc::EaseOutCubic(static_cast<float>((Gfx::Get().FrameNow() - pageChangedAt_) / 0.32));
    dc->PushAxisAlignedClip(content_, D2D1_ANTIALIAS_MODE_ALIASED);
    D2D1_MATRIX_3X2_F base;
    dc->GetTransform(&base);
    const bool fading = pk < 1.0f;
    if (fading) {
        dc->SetTransform(D2D1::Matrix3x2F::Translation(0, (1 - pk) * 22) * base);
        dc->PushLayer(D2D1::LayerParameters1(content_, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), pk),
                      nullptr);
    }
    switch (page_) {
    case kModules: PageModules(dc); break;
    case kLook: PageLook(dc); break;
    case kDockPage: PageDock(dc); break;
    case kMenuBarPage: PageMenuBar(dc); break;
    case kLauncherPage: PageLauncher(dc); break;
    case kNotifyPage: PageNotify(dc); break;
    case kCornersPage: PageCorners(dc); break;
    case kWinAnimPage: PageWinAnim(dc); break;
    case kSystemPage: PageSystem(dc); break;
    case kAbout: PageAbout(dc); break;
    }
    if (fading) {
        dc->PopLayer();
        dc->SetTransform(base);
    }
    dc->PopAxisAlignedClip();
    scrollMax_ = std::max(0.0f, ly_ + 16 - (content_.bottom - content_.top));
    if (scroll_ > scrollMax_) scroll_ = scrollMax_;
    if (scrollMax_ > 0) {
        // A thin scroll indicator.
        const float H = content_.bottom - content_.top;
        const float bh = std::max(30.0f, H * H / (H + scrollMax_));
        const float by = content_.top + (H - bh) * (scroll_ / scrollMax_);
        FillRR(dc, D2D1::RectF(content_.right - 7, by, content_.right - 3, by + bh), 2, Th().text3);
    }
}

// ---------------------------------------------------------------------------------------------
// Pages

void SettingsWindow::PageModules(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    Config& c = App::Get().Cfg();
    // Left: the modules. Right: preview of the selected one.
    const float listW = 270;
    float y = content_.top + 8;
    for (int m = 0; m < kModuleCount; ++m) {
        const D2D1_RECT_F r = D2D1::RectF(content_.left + 16, y, content_.left + 16 + listW, y + 44);
        const int id = kIdModule0 + m;
        HitArea(id, r);
        if (Clicked(id)) module_ = m;
        if (m == 0) {
            const float py = Spring(1001, content_.top + 8 + module_ * 46.0f, 26.0f, 0.86f);
            FillRR(dc, D2D1::RectF(r.left, py, r.right, py + 44), 9, th.dark ? Rgba(255, 255, 255, 0.10f) : Rgba(255, 255, 255, 0.7f));
        }
        if (m != module_ && Hover(id)) FillRR(dc, r, 9, th.hover);
        const bool on = ModuleOn(c, m);
        const D2D1_RECT_F ic = D2D1::RectF(r.left + 8, r.top + 9, r.left + 34, r.top + 35);
        FillRR(dc, ic, 7, on ? ModuleColor(m) : Alpha(ModuleColor(m), 0.45f));
        ModuleGlyph(dc, m, Inset(ic, 5, 5), Rgba(255, 255, 255));
        Text(dc, mc::Indonesian() ? kModulesInfo[m].nameId : kModulesInfo[m].nameEn, D2D1::RectF(r.left + 44, r.top, r.right - 60, r.bottom),
             13.0f, th.text, ui::kLeft, m == module_ ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        const int tid = kIdModuleToggle0 + m;
        const float cy = (r.top + r.bottom) / 2;
        if (Clicked(tid)) {
            module_ = m;
            if (m == 5) {
                c.dockBg = c.dockBg ? 0 : 2;
                Changed();
            } else if (m == 7) {
                if (c.winAnim) {
                    c.winAnim = false;
                    Changed();
                } else {
                    page_ = kWinAnimPage; // turning it on goes through the warning there
                }
            } else {
                bool* f = ModuleFlag(c, m);
                *f = !*f;
                Changed();
            }
        }
        Toggle(dc, tid, D2D1::RectF(r.right - 48, cy - 10, r.right - 12, cy + 10), on);
        y += 46;
    }
    ly_ = y - content_.top + 8;

    // Preview pane.
    const D2D1_RECT_F pane = D2D1::RectF(content_.left + 16 + listW + 16, content_.top + 8, content_.right - 20, content_.bottom - 14);
    FillRR(dc, pane, 12, th.dark ? Rgba(0, 0, 0, 0.18f) : Rgba(255, 255, 255, 0.45f));
    const ModuleInfo& info = kModulesInfo[module_];
    Text(dc, mc::Indonesian() ? info.nameId : info.nameEn, D2D1::RectF(pane.left + 18, pane.top + 14, pane.right - 18, pane.top + 38), 16.0f,
         th.text, ui::kLeft, DWRITE_FONT_WEIGHT_BOLD);
    {
        const std::wstring d = mc::Indonesian() ? info.descId : info.descEn;
        if (IDWriteTextFormat* f = WrapFont(12.5f))
            dc->DrawTextW(d.c_str(), static_cast<UINT32>(d.size()), f,
                          D2D1::RectF(pane.left + 18, pane.top + 42, pane.right - 18, pane.top + 82), Gfx::Get().Brush(th.text2));
    }
    const D2D1_RECT_F pv = D2D1::RectF(pane.left + 18, pane.top + 90, pane.right - 18, pane.bottom - 66);
    if (module_ != shownModule_) {
        shownModule_ = module_;
        moduleChangedAt_ = Gfx::Get().FrameNow();
    }
    // Switching modules: the preview grows in from 96% and fades in.
    const float mk = App::Get().Cfg().reduceMotion ? 1.0f : mc::EaseOutCubic(static_cast<float>((Gfx::Get().FrameNow() - moduleChangedAt_) / 0.30));
    if (mk < 1.0f) {
        D2D1_MATRIX_3X2_F base;
        dc->GetTransform(&base);
        const float sc = 0.96f + 0.04f * mk;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F((pv.left + pv.right) / 2, (pv.top + pv.bottom) / 2)) * base);
        dc->PushLayer(D2D1::LayerParameters1(Inset(pv, -8, -8), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), mk),
                      nullptr);
        Preview(dc, module_, pv);
        dc->PopLayer();
        dc->SetTransform(base);
    } else {
        Preview(dc, module_, pv);
    }
    Text(dc, mc::T(L"Pratinjau langsung", L"Live preview"), D2D1::RectF(pv.left, pv.bottom + 4, pv.right, pv.bottom + 20), 11.0f, th.text3,
         ui::kCenter);
    if (info.page != kModules) {
        const D2D1_RECT_F b = D2D1::RectF(pane.right - 150, pane.bottom - 40, pane.right - 18, pane.bottom - 14);
        Button(dc, kIdModuleOpen, b, mc::T(L"Atur…", L"Settings…"));
        if (Clicked(kIdModuleOpen)) {
            page_ = info.page;
            scroll_ = 0;
        }
    }
}

void SettingsWindow::Preview(ID2D1DeviceContext* dc, int module, const D2D1_RECT_F& r) {
    const auto& th = Th();
    const double now = Gfx::Get().FrameNow();
    const float t = static_cast<float>(std::fmod(now, 1000.0));
    Config& c = App::Get().Cfg();
    // A small desktop: a soft gradient, drawn by MacClone.
    // The brush is made once per GPU device and only moved here, so nothing is allocated per frame.
    if (previewGen_ != Gfx::Get().Generation() || !previewBrush_) {
        previewBrush_.Reset();
        Gradient(dc, D2D1::Point2F(0, 0), D2D1::Point2F(1, 1), Rgba(58, 74, 140), Rgba(150, 82, 140)).As(&previewBrush_);
        previewGen_ = Gfx::Get().Generation();
    }
    if (previewBrush_) {
        // The light drifts slowly so the little desktop feels alive.
        const float d = 0.25f * std::sin(t * 0.4f);
        previewBrush_->SetStartPoint(D2D1::Point2F(r.left + (r.right - r.left) * d, r.top));
        previewBrush_->SetEndPoint(D2D1::Point2F(r.right, r.bottom - (r.bottom - r.top) * d));
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, 10, 10), previewBrush_.Get());
    }
    const float W = r.right - r.left, H = r.bottom - r.top;
    const D2D1_COLOR_F white = Rgba(255, 255, 255, 0.95f);
    auto miniDock = [&](bool withBg) {
        const float dw = W * 0.72f, dh = 40;
        const D2D1_RECT_F d = D2D1::RectF(r.left + (W - dw) / 2, r.bottom - dh - 10, r.left + (W + dw) / 2, r.bottom - 10);
        FillRR(dc, d, 13, Rgba(255, 255, 255, 0.22f));
        if (withBg && c.dockBg != 0) {
            if (previewMode_ != c.dockBg || previewAnim_ != c.dockAnim || previewGif_ != c.dockGif) {
                Config pc = c;
                preview_.Configure(pc, hwnd_, static_cast<int>(dw * scale_), static_cast<int>(dh * scale_));
                previewMode_ = c.dockBg;
                previewAnim_ = c.dockAnim;
                previewGif_ = c.dockGif;
            }
            D2D1_MATRIX_3X2_F old;
            dc->GetTransform(&old);
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            const D2D1_RECT_F px = D2D1::RectF(d.left * scale_, d.top * scale_, d.right * scale_, d.bottom * scale_);
            preview_.Draw(dc, px, 13 * scale_, scale_, now, th.dark);
            dc->SetTransform(old);
        }
        StrokeRR(dc, d, 13, Rgba(255, 255, 255, 0.35f));
        const D2D1_COLOR_F cols[6] = {Rgba(10, 132, 255), Rgba(52, 199, 89), Rgba(255, 159, 10), Rgba(255, 69, 58), Rgba(191, 90, 242), Rgba(142, 142, 147)};
        const float n = 6, s = 28;
        const float gap = (dw - n * s) / (n + 1);
        const float hx = r.left + W / 2 + std::sin(t * 0.9f) * dw * 0.38f; // a pretend pointer sweeping
        for (int i = 0; i < 6; ++i) {
            const float cx = d.left + gap + i * (s + gap) + s / 2;
            const float dist = std::fabs(cx - hx);
            const float k = (module == 0 || module == 5) ? 1.0f + 0.45f * std::max(0.0f, 1.0f - dist / 70.0f) : 1.0f;
            const float sz = s * k;
            const D2D1_RECT_F ic = D2D1::RectF(cx - sz / 2, d.bottom - 6 - sz, cx + sz / 2, d.bottom - 6);
            FillRR(dc, ic, sz * 0.24f, cols[i]);
        }
    };
    auto miniBar = [&]() {
        const D2D1_RECT_F b = D2D1::RectF(r.left, r.top, r.right, r.top + 22);
        dc->PushAxisAlignedClip(b, D2D1_ANTIALIAS_MODE_ALIASED);
        FillRR(dc, D2D1::RectF(b.left, b.top, b.right, b.bottom + 12), 10, Rgba(255, 255, 255, 0.22f));
        dc->PopAxisAlignedClip();
        GLogo(dc, D2D1::RectF(b.left + 10, b.top + 4, b.left + 24, b.top + 18), white);
        Text(dc, L"Explorer   File   Edit   " + std::wstring(mc::T(L"Tampilan", L"View")), D2D1::RectF(b.left + 32, b.top, b.right - 150, b.bottom),
             11.0f, white);
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t clock[32];
        swprintf(clock, 32, L"%02d.%02d", st.wHour, st.wMinute);
        Text(dc, clock, D2D1::RectF(b.right - 60, b.top, b.right - 10, b.bottom), 11.0f, white, ui::kRight);
        GControlCenter(dc, D2D1::RectF(b.right - 80, b.top + 4, b.right - 66, b.top + 18), white);
        GWifi(dc, D2D1::RectF(b.right - 104, b.top + 3, b.right - 88, b.top + 19), white, 3);
    };

    switch (module) {
    case 0: miniBar(); miniDock(true); break;
    case 5: miniDock(true); break;
    case 1: {
        miniBar();
        // A menu opens under "File", an item lights up, then it closes, on a loop.
        const float ph = static_cast<float>(std::fmod(t, 3.2));
        const float open = ph < 0.25f ? mc::EaseOutCubic(ph / 0.25f) : ph < 2.4f ? 1.0f : 1.0f - mc::Clamp((ph - 2.4f) / 0.2f, 0, 1);
        if (open > 0) {
            const float mx = r.left + 32 + Measure(L"Explorer   ", 11.0f).width - 4;
            FillRR(dc, D2D1::RectF(mx - 4, r.top + 3, mx + 30, r.top + 19), 4, Rgba(255, 255, 255, 0.25f * open));
            const D2D1_RECT_F m = D2D1::RectF(mx - 4, r.top + 25, mx + 150, r.top + 25 + 110 * open);
            dc->PushLayer(D2D1::LayerParameters1(Inset(m, -6, -6), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), open),
                          nullptr);
            FillRR(dc, m, 8, Rgba(40, 40, 50, 0.6f));
            StrokeRR(dc, m, 8, Rgba(255, 255, 255, 0.2f));
            const int hi = static_cast<int>(mc::Clamp((ph - 0.4f) / 0.45f, 0, 3.99f));
            for (int i = 0; i < 4; ++i) {
                const D2D1_RECT_F row = D2D1::RectF(m.left + 5, m.top + 6 + i * 25, m.right - 5, m.top + 28 + i * 25);
                if (row.bottom > m.bottom) break;
                if (i == hi) FillRR(dc, row, 5, th.accent);
                FillRR(dc, D2D1::RectF(row.left + 8, row.top + 8, row.left + 8 + 50 + 18 * (i % 3), row.top + 13), 2,
                       Rgba(255, 255, 255, 0.8f));
            }
            dc->PopLayer();
        }
        break;
    }
    case 2: {
        miniBar();
        const D2D1_RECT_F p = D2D1::RectF(r.right - 170, r.top + 28, r.right - 10, r.top + 28 + std::min(H - 40, 170.0f));
        FillRR(dc, p, 12, Rgba(30, 30, 40, 0.55f));
        StrokeRR(dc, p, 12, Rgba(255, 255, 255, 0.2f));
        const D2D1_RECT_F t1 = D2D1::RectF(p.left + 8, p.top + 8, p.left + 76, p.top + 72);
        FillRR(dc, t1, 9, Rgba(255, 255, 255, 0.12f));
        for (int i = 0; i < 3; ++i) FillCircle(dc, t1.left + 14, t1.top + 11 + i * 21, 7, i == 0 ? th.accent : Rgba(255, 255, 255, 0.25f));
        FillRR(dc, D2D1::RectF(p.left + 84, p.top + 8, p.right - 8, p.top + 38), 9, Rgba(255, 255, 255, 0.12f));
        FillRR(dc, D2D1::RectF(p.left + 84, p.top + 42, p.right - 8, p.top + 72), 9, Rgba(255, 255, 255, 0.12f));
        for (int i = 0; i < 2; ++i) {
            const float sy = p.top + 82 + i * 30;
            if (sy + 20 > p.bottom) break;
            FillRR(dc, D2D1::RectF(p.left + 8, sy, p.right - 8, sy + 20), 10, Rgba(255, 255, 255, 0.15f));
            const float f = i ? 0.45f + 0.2f * std::sin(t * 1.3f) : 0.6f + 0.25f * std::sin(t * 0.9f + 1.0f);
            FillRR(dc, D2D1::RectF(p.left + 8, sy, p.left + 8 + (p.right - p.left - 16) * f, sy + 20), 10, white);
        }
        break;
    }
    case 3: {
        const D2D1_RECT_F s = D2D1::RectF(r.left + W * 0.15f, r.top + H * 0.22f, r.right - W * 0.15f, r.top + H * 0.22f + 34);
        FillRR(dc, s, 10, Rgba(40, 40, 50, 0.6f));
        GSearch(dc, D2D1::RectF(s.left + 10, s.top + 9, s.left + 26, s.top + 25), Rgba(255, 255, 255, 0.7f));
        const wchar_t* word = L"kalkulator";
        const int shown = static_cast<int>(std::fmod(t * 6, 16.0));
        Text(dc, std::wstring(word).substr(0, std::min<int>(shown, 10)), D2D1::RectF(s.left + 34, s.top, s.right, s.bottom), 14.0f, white);
        for (int i = 0; i < 3 && shown > 3; ++i) {
            const D2D1_RECT_F row = D2D1::RectF(s.left, s.bottom + 4 + i * 28, s.right, s.bottom + 30 + i * 28);
            FillRR(dc, row, 8, i == 0 ? th.accent : Rgba(40, 40, 50, 0.55f));
            FillRR(dc, D2D1::RectF(row.left + 8, row.top + 4, row.left + 26, row.top + 22), 5, Rgba(255, 255, 255, 0.5f));
            FillRR(dc, D2D1::RectF(row.left + 34, row.top + 9, row.left + 34 + 80 + i * 20, row.top + 16), 3, Rgba(255, 255, 255, 0.6f));
        }
        break;
    }
    case 4: {
        miniBar();
        const float k = mc::EaseOutCubic(mc::Clamp(static_cast<float>(std::fmod(t, 4.0)) / 0.5f, 0, 1));
        const D2D1_RECT_F n = D2D1::RectF(r.right - 210 + (1 - k) * 220, r.top + 30, r.right - 10 + (1 - k) * 220, r.top + 92);
        FillRR(dc, n, 13, Rgba(40, 40, 50, 0.62f));
        StrokeRR(dc, n, 13, Rgba(255, 255, 255, 0.22f));
        IconMacClone(dc, D2D1::RectF(n.left + 10, n.top + 12, n.left + 42, n.top + 44));
        Text(dc, L"MacClone", D2D1::RectF(n.left + 50, n.top + 10, n.right - 10, n.top + 28), 12.0f, white, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, mc::T(L"Hasil disalin: 1.250", L"Copied: 1,250"), D2D1::RectF(n.left + 50, n.top + 28, n.right - 10, n.top + 48), 11.5f,
             Rgba(255, 255, 255, 0.75f));
        break;
    }
    case 6: {
        const float pulse = 0.5f + 0.5f * std::sin(t * 3);
        const D2D1_POINT_2F pts[4] = {{r.left, r.top}, {r.right, r.top}, {r.left, r.bottom}, {r.right, r.bottom}};
        for (int i = 0; i < 4; ++i) {
            FillCircle(dc, pts[i].x + (i % 2 ? -14 : 14), pts[i].y + (i < 2 ? 14 : -14), 6 + pulse * 3, Alpha(th.accent, 0.9f));
            Text(dc, CornerAction(c.hotCorner[i]),
                 D2D1::RectF(i % 2 ? r.right - 160 : r.left + 28, i < 2 ? r.top + 6 : r.bottom - 26, i % 2 ? r.right - 28 : r.left + 160,
                             i < 2 ? r.top + 22 : r.bottom - 10),
                 11.0f, white, i % 2 ? ui::kRight : ui::kLeft);
        }
        break;
    }
    case 7: {
        // A window shrinking into the dock and back, on a loop.
        miniDock(false);
        float k = static_cast<float>(std::fmod(t, 3.0)) / 1.0f;
        k = k < 1 ? mc::EaseInOut(k) : k < 1.5f ? 1.0f : k < 2.5f ? 1.0f - mc::EaseInOut(k - 1.5f) : 0.0f;
        const D2D1_RECT_F full = D2D1::RectF(r.left + W * 0.2f, r.top + 20, r.right - W * 0.2f, r.bottom - 70);
        const float tx = r.left + W / 2 + 40, ty = r.bottom - 30;
        const float s = 1 - k * 0.93f;
        const float cx = mc::Lerp((full.left + full.right) / 2, tx, k), cy = mc::Lerp((full.top + full.bottom) / 2, ty, k);
        const float hw = (full.right - full.left) / 2 * s, hh = (full.bottom - full.top) / 2 * s;
        const D2D1_RECT_F w = D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
        FillRR(dc, w, 8 * s + 1, Rgba(245, 245, 250, 0.95f));
        FillRR(dc, D2D1::RectF(w.left, w.top, w.right, w.top + std::max(2.0f, 16 * s)), 8 * s + 1, Rgba(225, 225, 232));
        if (!c.winAnimWarned)
            Text(dc, mc::T(L"Butuh persetujuan peringatan dulu", L"Needs the warning accepted first"),
                 D2D1::RectF(r.left, r.top + 2, r.right, r.top + 18), 11.0f, white, ui::kCenter);
        break;
    }
    case 8: {
        const D2D1_RECT_F o = D2D1::RectF(r.left + 10, r.top + 10, r.left + 170, r.top + 74);
        FillRR(dc, o, 8, Rgba(0, 0, 0, 0.55f));
        const int fps = 60 - (static_cast<int>(t * 7) % 2);
        wchar_t buf[96];
        swprintf(buf, 96, L"%d FPS   %.1f ms", fps, 0.8 + 0.2 * std::sin(t));
        Text(dc, buf, D2D1::RectF(o.left + 8, o.top + 4, o.right, o.top + 22), 11.5f, Rgba(120, 255, 140), ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(dc, L"CPU 0.1%   RAM 38 MB", D2D1::RectF(o.left + 8, o.top + 22, o.right, o.top + 40), 11.0f, white);
        Text(dc, L"dock 0.3 ms  bar 0.1 ms", D2D1::RectF(o.left + 8, o.top + 40, o.right, o.top + 58), 11.0f, Rgba(255, 255, 255, 0.7f));
        break;
    }
    }
}

void SettingsWindow::PageLook(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    const auto& th = Th();
    Heading(dc, mc::T(L"Tema", L"Theme"));
    ChoiceRow(dc, kIdW + 0, mc::T(L"Tampilan", L"Appearance"),
              {mc::T(L"Otomatis", L"Auto"), mc::T(L"Terang", L"Light"), mc::T(L"Gelap", L"Dark")}, c.theme);
    {
        const D2D1_RECT_F r = Card(dc, 56.0f);
        if (InView(r)) {
            Text(dc, mc::T(L"Warna aksen", L"Accent color"), D2D1::RectF(r.left + 14, r.top, r.left + 200, r.bottom), 13.0f, th.text);
            for (int i = 0; i < 9; ++i) {
                const float cx = r.right - 24 - (8 - i) * 30, cy = (r.top + r.bottom) / 2;
                const int id = kIdW + 10 + i;
                HitArea(id, D2D1::RectF(cx - 12, cy - 12, cx + 12, cy + 12));
                if (Clicked(id) && c.accent != i) {
                    c.accent = i;
                    ui::SetAccent(i);
                    if (i == 8) App::Get().UpdateWallpaperAccent();
                    Changed();
                }
                if (i == 8) {
                    // From the wallpaper: a ring of colors around the color it picked.
                    static const int kRing[6][3] = {{255, 69, 58}, {255, 159, 10}, {48, 209, 88}, {10, 132, 255}, {191, 90, 242}, {255, 55, 135}};
                    for (int k = 0; k < 6; ++k) ArcStroke(dc, cx, cy, 8.5f, k * 60.0f, k * 60.0f + 61, Rgba(kRing[k][0], kRing[k][1], kRing[k][2]), 3.0f);
                    FillCircle(dc, cx, cy, 5.5f, Accent(8));
                } else {
                    FillCircle(dc, cx, cy, 10, Accent(i));
                }
                if (c.accent == i) FillCircle(dc, cx, cy, 3.5f, Rgba(255, 255, 255));
            }
        }
    }
    {
        // Font: Inter (bundled), Windows' own, or any installed family.
        const std::wstring shown = c.uiFont.empty() ? std::wstring(L"Segoe UI") : ui::FontFamily();
        if (ButtonRow(dc, kIdW + 18, mc::T(L"Font", L"Font"), shown)) OpenFontMenu();
    }
    Heading(dc, mc::T(L"Kaca", L"Glass"));
    ChoiceRow(dc, kIdW + 20, mc::T(L"Jenis kaca", L"Glass type"),
              {mc::T(L"Live", L"Live"), mc::T(L"Wallpaper", L"Wallpaper"), mc::T(L"Solid", L"Solid")}, c.glass);
    Note(dc, mc::T(L"Live: blur dari apa pun di belakangnya (Print Screen dan Win+Shift+S tetap memotret MacClone). Wallpaper: blur dari "
                   L"wallpaper saja, paling ringan. Solid: tanpa blur.",
                   L"Live: blurs whatever is behind (Print Screen and Win+Shift+S still capture MacClone). Wallpaper: blurs only the wallpaper, "
                   L"the lightest. Solid: no blur."));
    if (c.glass == 0)
        ToggleRow(dc, kIdW + 21, mc::T(L"Tampil di rekaman layar", L"Show in screen recordings"),
                  mc::T(L"Live lalu memakai blur wallpaper", L"Live glass then blurs the wallpaper"), c.showInRecordings);
    SliderRow(dc, kIdW + 30, mc::T(L"Kekuatan blur", L"Blur strength"), c.blur, 4, 60);
    SliderRow(dc, kIdW + 31, mc::T(L"Warna kaca", L"Glass tint"), c.tint, 0, 100, L"%");
    Heading(dc, mc::T(L"Wallpaper", L"Wallpaper"));
    ChoiceRow(dc, kIdW + 70, mc::T(L"Wallpaper dinamis", L"Dynamic wallpaper"),
              {mc::T(L"Mati", L"Off"), mc::T(L"Langit", L"Sky"), mc::T(L"Folder", L"Folder")}, c.dynWall);
    if (c.dynWall == 2) {
        const size_t n = c.dynWallFolder.empty() ? 0 : wall::FolderPictures(c.dynWallFolder).size();
        const std::wstring name = c.dynWallFolder.empty() ? mc::T(L"Belum ada folder", L"No folder yet")
                                                          : c.dynWallFolder.substr(c.dynWallFolder.find_last_of(L"\\/") + 1);
        if (ButtonRow(dc, kIdW + 71, name, mc::T(L"Pilih folder…", L"Choose folder…"), true)) PickWallFolder();
        if (!c.dynWallFolder.empty())
            Note(dc, n == 0 ? mc::T(L"Tidak ada gambar (jpg, png, bmp) di folder ini.", L"No pictures (jpg, png, bmp) in this folder.")
                   : n == 1 ? mc::T(L"1 gambar: tidak berganti.", L"1 picture: it won't change.")
                            : std::to_wstring(n) + mc::T(L" gambar, berganti sepanjang hari.", L" pictures, changing through the day."));
    }
    Note(dc, mc::T(L"Langit: pagi, siang, senja sampai malam berbintang, mengikuti jam. Folder: gambarmu diurutkan "
                   L"menurut nama dan dibagi sepanjang hari, yang pertama mulai jam 06:00 (dua gambar = siang dan malam). "
                   L"Dimatikan, wallpaper lama kembali.",
                   L"Sky: a built-in sky from morning, through sunset to a starry night, following the clock. Folder: your pictures in name order, "
                   L"spread over the day, the first from 06:00 (two pictures make a day and a night). Turn it off and your old "
                   L"wallpaper comes back."));
    Heading(dc, mc::T(L"Widget desktop", L"Desktop widgets"));
    ToggleRow(dc, kIdW + 60, mc::T(L"Tampilkan widget", L"Show widgets"),
              mc::T(L"Di desktop, di bawah semua jendela", L"On the desktop, under every window"), c.widgets);
    if (c.widgets) {
        int side = c.widgetsLeft ? 0 : 1;
        ChoiceRow(dc, kIdW + 61, mc::T(L"Posisi", L"Position"), {mc::T(L"Kiri atas", L"Top left"), mc::T(L"Kanan atas", L"Top right")}, side);
        c.widgetsLeft = side == 0;
        ToggleRow(dc, kIdW + 62, mc::T(L"Jam", L"Clock"), L"", c.widgetClock);
        ToggleRow(dc, kIdW + 63, mc::T(L"Kalender", L"Calendar"), L"", c.widgetCalendar);
        ToggleRow(dc, kIdW + 64, mc::T(L"Baterai", L"Batteries"), mc::T(L"Laptop dan perangkat Bluetooth", L"Laptop and Bluetooth devices"),
                  c.widgetBatteries);
        ToggleRow(dc, kIdW + 65, mc::T(L"Musik", L"Music"), L"", c.widgetMusic);
    }
    Heading(dc, mc::T(L"Gerak", L"Motion"));
    ToggleRow(dc, kIdW + 40, mc::T(L"Kurangi gerakan", L"Reduce motion"),
              mc::T(L"Animasi lebih pendek, background dock berhenti", L"Shorter animations, the dock background stops"), c.reduceMotion);
    int lang = c.indonesian ? 0 : 1;
    ChoiceRow(dc, kIdW + 50, mc::T(L"Bahasa", L"Language"), {L"Indonesia", L"English"}, lang);
    if ((lang == 0) != c.indonesian) {
        c.indonesian = lang == 0;
        mc::SetIndonesian(c.indonesian);
    }
}

void SettingsWindow::OpenFontMenu() {
    Config& c = App::Get().Cfg();
    auto pick = [this](const std::wstring& family) {
        return [this, family] {
            Config& cfg = App::Get().Cfg();
            if (cfg.uiFont == family) return;
            cfg.uiFont = family;
            ui::SetFontFamily(family);
            Changed();
            for (Surface* s : Gfx::Get().Surfaces()) s->Invalidate();
        };
    };
    std::vector<MenuItem> items;
    if (ui::InterAvailable()) {
        MenuItem inter = MenuItem::Act(mc::T(L"Inter (bawaan)", L"Inter (built in)"), pick(L"Inter"));
        inter.checked = c.uiFont == L"Inter";
        items.push_back(inter);
    }
    MenuItem seg = MenuItem::Act(mc::T(L"Segoe UI (Windows)", L"Segoe UI (Windows)"), pick(L""));
    seg.checked = c.uiFont.empty();
    items.push_back(seg);
    items.push_back(MenuItem::Sep());
    items.push_back(MenuItem::Header(mc::T(L"Font terpasang", L"Installed fonts")));
    // Installed families, grouped by first letter so the menu stays short.
    const auto families = ui::SystemFontFamilies();
    std::vector<MenuItem> group;
    wchar_t letter = 0;
    auto flush = [&] {
        if (group.empty()) return;
        MenuItem g;
        g.text = std::wstring(1, letter);
        bool any = false;
        for (const auto& m : group) any = any || m.checked;
        g.checked = any;
        g.sub = std::move(group);
        group.clear();
        items.push_back(std::move(g));
    };
    for (const auto& f : families) {
        wchar_t l = static_cast<wchar_t>(towupper(f[0]));
        if (!iswalpha(l)) l = L'#';
        if (l != letter) {
            flush();
            letter = l;
        }
        MenuItem m = MenuItem::Act(f, pick(f));
        m.checked = c.uiFont == f;
        group.push_back(std::move(m));
        if (group.size() >= 28) { // a very long letter splits in two
            flush();
            letter = l;
        }
    }
    flush();
    POINT at;
    GetCursorPos(&at);
    App::Get().Menu().Open(std::move(items), at, false, 200);
}

void SettingsWindow::PageDock(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    ToggleRow(dc, kIdW + 0, mc::T(L"Tampilkan dock", L"Show the dock"), L"", c.modDock);
    {
        // With more than one screen: which one the dock and menu bar live on.
        const auto screens = mc::Screens();
        if (screens.size() > 1) {
            std::vector<std::wstring> names;
            int sel = 0;
            for (size_t i = 0; i < screens.size() && i < 4; ++i) {
                names.push_back(i == 0 ? mc::T(L"Layar utama", L"Main screen") : mc::T(L"Layar ", L"Screen ") + std::to_wstring(i + 1));
                if (!c.display.empty() && !lstrcmpiW(screens[i].device.c_str(), c.display.c_str())) sel = static_cast<int>(i);
            }
            const int was = sel;
            ChoiceRow(dc, kIdW + 42, mc::T(L"Tampil di layar", L"Show on"), names, sel);
            if (sel != was) c.display = sel == 0 ? L"" : screens[static_cast<size_t>(sel)].device;
        }
    }
    Heading(dc, mc::T(L"Ukuran", L"Size"));
    SliderRow(dc, kIdW + 10, mc::T(L"Ukuran ikon", L"Icon size"), c.iconSize, 28, 72, L" px");
    ToggleRow(dc, kIdW + 11, mc::T(L"Perbesar saat disorot", L"Magnification"), L"", c.magnify);
    if (c.maxIconSize < c.iconSize) c.maxIconSize = c.iconSize;
    SliderRow(dc, kIdW + 12, mc::T(L"Ukuran maksimal", L"Largest size"), c.maxIconSize, c.iconSize, 128, L" px");
    Heading(dc, mc::T(L"Perilaku", L"Behavior"));
    ToggleRow(dc, kIdW + 20, mc::T(L"Sembunyikan otomatis", L"Hide automatically"), L"", c.autoHide);
    ToggleRow(dc, kIdW + 21, mc::T(L"Ikon memantul saat app dibuka", L"Bounce opening apps"), L"", c.bounce);
    {
        const bool was = c.badges;
        ToggleRow(dc, kIdW + 27, mc::T(L"Angka notifikasi di ikon", L"Notification badges"), L"", c.badges);
        if (was != c.badges && App::Get().DockPtr()) App::Get().DockPtr()->UpdateBadges();
    }
    ToggleRow(dc, kIdW + 22, mc::T(L"Klik app yang aktif untuk minimize", L"Click the front app to minimize"), L"", c.clickToMinimize);
    ToggleRow(dc, kIdW + 23, mc::T(L"Jendela maksimal berhenti di atas dock", L"Maximized windows stop above the dock"), L"", c.reserveSpace);
    ToggleRow(dc, kIdW + 24, mc::T(L"Ikon Apps", L"Apps icon"), L"", c.showApps);
    ToggleRow(dc, kIdW + 25, mc::T(L"Folder Downloads", L"Downloads folder"), L"", c.showDownloads);
    ToggleRow(dc, kIdW + 26, mc::T(L"Tong Sampah", L"Trash"), L"", c.showTrash);

    Heading(dc, mc::T(L"Background animasi", L"Animated background"));
    ChoiceRow(dc, kIdW + 30, mc::T(L"Background", L"Background"),
              {mc::T(L"Kaca saja", L"Glass only"), L"GIF", mc::T(L"Animasi bawaan", L"Built-in")}, c.dockBg);
    if (c.dockBg == 1) {
        const std::wstring name = c.dockGif.empty() ? mc::T(L"Belum ada file", L"No file yet") : c.dockGif.substr(c.dockGif.find_last_of(L"\\/") + 1);
        if (ButtonRow(dc, kIdW + 31, name, mc::T(L"Pilih GIF…", L"Choose GIF…"), true)) PickGif();
        const std::wstring st = App::Get().DockPtr() ? App::Get().DockPtr()->BackgroundStatus() : L"";
        if (!st.empty()) Note(dc, st);
    }
    if (c.dockBg == 2) {
        std::vector<std::wstring> names;
        for (int i = 0; i < dockbg::kAnimCount; ++i) names.push_back(dockbg::AnimName(i));
        ChoiceRow(dc, kIdW + 40, mc::T(L"Animasi", L"Animation"), names, c.dockAnim);
    }
    if (c.dockBg != 0) {
        SliderRow(dc, kIdW + 50, mc::T(L"Kepekatan", L"Opacity"), c.dockBgOpacity, 10, 100, L"%");
        int fpsIdx = c.dockBgFps <= 12 ? 0 : c.dockBgFps <= 24 ? 1 : 2;
        const int before = fpsIdx;
        ChoiceRow(dc, kIdW + 51, mc::T(L"Batas frame", L"Frame cap"), {L"12 fps", L"24 fps", L"30 fps"}, fpsIdx);
        if (fpsIdx != before) c.dockBgFps = fpsIdx == 0 ? 12 : fpsIdx == 1 ? 24 : 30;
        ToggleRow(dc, kIdW + 52, mc::T(L"Berhenti saat penghemat baterai", L"Pause on battery saver"), L"", c.dockBgPauseOnBattery);
        Note(dc, mc::T(L"Animasi berhenti total saat dock tersembunyi, saat game layar penuh, dan saat “kurangi gerakan” nyala.",
                       L"The animation stops completely while the dock is hidden, during full-screen games and with “reduce motion”."));
        const D2D1_RECT_F r = Card(dc, 110.0f);
        if (InView(r)) Preview(dc, 5, Inset(r, 10, 10));
    }
}

void SettingsWindow::PageMenuBar(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    ToggleRow(dc, kIdW + 0, mc::T(L"Tampilkan menu bar", L"Show the menu bar"), L"", c.modMenuBar);
    ToggleRow(dc, kIdW + 1, mc::T(L"Kaca", L"Glass"), mc::T(L"Mati: bar tembus pandang", L"Off: see-through bar"), c.menuBarGlass);
    Heading(dc, mc::T(L"Jam", L"Clock"));
    ToggleRow(dc, kIdW + 10, mc::T(L"Format 24 jam", L"24-hour clock"), L"", c.clock24);
    ToggleRow(dc, kIdW + 11, mc::T(L"Tampilkan detik", L"Show seconds"), mc::T(L"Bangun tiap detik, bukan tiap menit", L"Wakes every second instead of every minute"), c.showSeconds);
    ToggleRow(dc, kIdW + 12, mc::T(L"Tampilkan hari", L"Show the day"), L"", c.showDay);
    ToggleRow(dc, kIdW + 13, mc::T(L"Tampilkan tanggal", L"Show the date"), L"", c.showDate);
    Heading(dc, L"Dynamic Island");
    ToggleRow(dc, kIdW + 14, L"Dynamic Island",
              mc::T(L"Pil hitam di tengah atas: musik, headphone, charger dan Focus", L"A black pill at the top: music, headphones, charger and Focus"),
              c.island);
    Heading(dc, mc::T(L"Ikon", L"Icons"));
    ToggleRow(dc, kIdW + 20, L"Wi-Fi", L"", c.showWifi);
    ToggleRow(dc, kIdW + 21, mc::T(L"Baterai", L"Battery"), L"", c.showBattery);
    ToggleRow(dc, kIdW + 22, mc::T(L"Volume", L"Volume"), L"", c.showVolume);
    ToggleRow(dc, kIdW + 28, mc::T(L"Titik kamera dan mikrofon", L"Camera and microphone dot"),
              mc::T(L"Hijau: kamera dipakai. Oranye: mikrofon dipakai.", L"Green: the camera is in use. Orange: the microphone is."), c.privacyDot);
    ToggleRow(dc, kIdW + 26, mc::T(L"CPU dan RAM", L"CPU and memory"), mc::T(L"Klik untuk detail dan app yang paling berat", L"Click for details and the heaviest apps"), c.barStats);
    if (c.barStats) ToggleRow(dc, kIdW + 27, mc::T(L"Kecepatan internet", L"Network speed"), L"", c.barStatsNet);
    ToggleRow(dc, kIdW + 23, mc::T(L"Musik yang diputar", L"Now Playing"), mc::T(L"Muncul saat ada musik, klik untuk kontrol", L"Shows while music plays; click for controls"), c.showNowPlaying);
    Heading(dc, mc::T(L"Kalender", L"Calendar"));
    ToggleRow(dc, kIdW + 40, mc::T(L"Hari libur Indonesia", L"Indonesian holidays"),
              mc::T(L"Diambil dari kalender libur publik Google", L"From Google's public holiday calendar"), c.calHolidays);
    {
        std::wstring host;
        if (!c.calLink.empty()) {
            const size_t a = c.calLink.find(L"://");
            host = c.calLink.substr(a == std::wstring::npos ? 0 : a + 3);
            host = host.substr(0, host.find(L'/'));
        }
        const std::wstring label = host.empty() ? mc::T(L"Link kalender (iCal)", L"Calendar link (iCal)") : mc::T(L"Tersambung: ", L"Linked: ") + host;
        if (ButtonRow(dc, kIdW + 41, label, host.empty() ? mc::T(L"Tempel link", L"Paste link") : mc::T(L"Hapus", L"Remove"), true)) {
            if (host.empty()) PasteCalendarLink();
            else {
                c.calLink.clear();
                changed_ = true;
                PostMessageW(hwnd_, kMsgApply, 0, 0);
            }
        }
        const std::wstring err = App::Get().CalFeed().LastError();
        if (!calNote_.empty()) Note(dc, calNote_);
        else if (!host.empty() && !err.empty()) Note(dc, err);
        else Note(dc, mc::T(L"Salin “alamat rahasia format iCal” dari Google Calendar (Setelan kalender), Outlook atau iCloud, lalu tekan Tempel link. Acaranya muncul saat kamu klik jam.",
                            L"Copy the “Secret address in iCal format” from Google Calendar (the calendar's settings), Outlook or iCloud, then press Paste link. Events show when you click the clock."));
    }
    Heading(dc, mc::T(L"Ikon app lain", L"Other apps' icons"));
    ToggleRow(dc, kIdW + 30, mc::T(L"Tampilkan ikon tray app lain (uji coba)", L"Show other apps' tray icons (experimental)"),
              mc::T(L"Ikon di samping jam Windows pindah ke menu bar. Alt+klik ikon untuk menyembunyikannya di balik panah.",
                    L"The icons by the Windows clock move to the menu bar. Alt+click one to tuck it behind the arrow."),
              c.trayIcons);
    if (c.trayIcons) {
        // The icon manager: every app icon, shown in the bar or tucked behind the arrow.
        const auto items = tray::Items();
        if (items.empty()) {
            Note(dc, mc::T(L"Belum ada ikon. App yang baru dibuka akan muncul di sini.", L"No icons yet. Apps you open will show up here."));
        }
        int n = 0;
        for (const auto& it : items) {
            if (n >= 40) break;
            auto pos = std::find(c.trayHidden.begin(), c.trayHidden.end(), it.key);
            bool shown = pos == c.trayHidden.end();
            const bool was = shown;
            std::wstring name = it.tip.empty() ? it.exe : it.tip;
            ToggleRow(dc, kIdW + 100 + n, name, it.exe.empty() ? L"" : it.exe, shown);
            if (shown != was) {
                if (shown) c.trayHidden.erase(pos);
                else c.trayHidden.push_back(it.key);
            }
            ++n;
        }
    }
}

void SettingsWindow::PageLauncher(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    ToggleRow(dc, kIdW + 0, mc::T(L"Nyalakan launcher", L"Turn on the launcher"), L"", c.modLauncher);
    ChoiceRow(dc, kIdW + 10, mc::T(L"Pintasan", L"Shortcut"), {L"Alt+Space", L"Ctrl+Space"}, c.launcherHotkey);
    ToggleRow(dc, kIdW + 20, mc::T(L"Hitung cepat", L"Quick math"), mc::T(L"Ketik 12*8+5 untuk langsung lihat hasilnya", L"Type 12*8+5 to see the result"), c.calculator);
    ToggleRow(dc, kIdW + 21, mc::T(L"Cari file juga", L"Find files too"),
              mc::T(L"Desktop, Downloads, Documents, Pictures, Videos, Music dan file terbaru",
                    L"Desktop, Downloads, Documents, Pictures, Videos, Music and recent files"),
              c.spotlightFiles);
    Heading(dc, mc::T(L"Pintasan ala Mac", L"Mac-style shortcuts"));
    ToggleRow(dc, kIdW + 25, mc::T(L"Alt+Tab ala Mac", L"Mac-style Alt+Tab"),
              mc::T(L"Ikon app besar berjajar; di game tetap Alt+Tab Windows", L"Big app icons in a row; games keep Windows' own"),
              c.switcher);
    ToggleRow(dc, kIdW + 26, L"Quick Look",
              mc::T(L"Pilih file di File Explorer lalu tekan Spasi untuk lihat isinya", L"Select a file in File Explorer and press Space to see it"),
              c.quickLook);
    ToggleRow(dc, kIdW + 28, mc::T(L"Pintasan atur jendela", L"Window tiling shortcuts"),
              mc::T(L"Ctrl+Alt+← →: setengah layar, Ctrl+Alt+Enter: penuh, Ctrl+Alt+↓: ukuran sebelumnya",
                    L"Ctrl+Alt+← →: half the screen, Ctrl+Alt+Enter: fill, Ctrl+Alt+↓: previous size"),
              c.tileKeys);
    ToggleRow(dc, kIdW + 29, L"Live Text",
              mc::T(L"Win+Shift+T: tarik kotak di layar, teks di dalamnya langsung tersalin. Juga di Quick Look",
                    L"Win+Shift+T: drag over the screen and the text in it is copied. Also in Quick Look"),
              c.liveText);
    ToggleRow(dc, kIdW + 31, mc::T(L"Gambar kecil screenshot", L"Screenshot thumbnail"),
              mc::T(L"Habis screenshot, gambarnya muncul di pojok: klik buat buka, tarik ke app lain, disimpan di Pictures\\Screenshots",
                    L"After a screenshot its picture shows in the corner: click to open, drag into any app; saved in Pictures\\Screenshots"),
              c.shotThumb);
    ToggleRow(dc, kIdW + 34, mc::T(L"Screenshot panjang (scroll)", L"Scrolling screenshot"),
              mc::T(L"Win+Alt+S: tarik kotak di atas halaman, MacClone scroll sendiri dan gabung jadi satu gambar panjang. Esc atau gerakkan mouse untuk berhenti",
                    L"Win+Alt+S: drag over a page and MacClone scrolls it for you into one tall picture. Esc or move the mouse to stop"),
              c.scrollShot);
    ToggleRow(dc, kIdW + 35, mc::T(L"Ambil warna", L"Color picker"),
              mc::T(L"Win+Shift+C: klik titik mana saja di layar, kode warnanya (HEX) langsung tersalin",
                    L"Win+Shift+C: click any spot on the screen and its color (HEX) is copied"),
              c.colorPicker);
    ToggleRow(dc, kIdW + 32, mc::T(L"Riwayat clipboard", L"Clipboard history"),
              mc::T(L"Win+Alt+V: semua yang lu salin, tinggal pilih buat tempel. Cuma di memori, gak disimpan ke disk",
                    L"Win+Alt+V: everything you copied, pick one to paste. Kept in memory only, never saved to disk"),
              c.clipHistory);
    ToggleRow(dc, kIdW + 33, mc::T(L"Pintasan musik", L"Music shortcuts"),
              mc::T(L"Ctrl+Alt+Spasi: putar/jeda, Ctrl+Alt+, dan Ctrl+Alt+.: lagu sebelum/berikutnya, di app apa saja",
                    L"Ctrl+Alt+Space: play or pause, Ctrl+Alt+, and Ctrl+Alt+.: previous or next song, in any app"),
              c.musicKeys);
    ToggleRow(dc, kIdW + 27, L"Stage Manager",
              mc::T(L"Satu app di tengah, app lain jadi gambar kecil di kiri. Bisa juga dari Control Center",
                    L"One app in the middle, the others as small pictures on the left. Also in Control Center"),
              c.stageManager);
    if (ButtonRow(dc, kIdW + 30, mc::T(L"App baru belum muncul?", L"New app missing?"), mc::T(L"Muat ulang daftar", L"Reload list")))
        App::Get().ReindexApps();
}

void SettingsWindow::PageNotify(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    ToggleRow(dc, kIdW + 0, mc::T(L"Banner notifikasi MacClone", L"MacClone notification banners"),
              mc::T(L"Muncul di kanan atas, hilang sendiri setelah 5 detik", L"Top right, gone after 5 seconds"), c.modNotifications);
    if (ButtonRow(dc, kIdW + 10, mc::T(L"Coba kirim satu notifikasi", L"Send a test notification"), mc::T(L"Kirim", L"Send"), true))
        App::Get().Notify(L"MacClone", mc::T(L"Ini contoh notifikasi ala Mac.", L"This is a sample Mac-style notification."));
    Heading(dc, mc::T(L"Notifikasi dari app lain", L"Notifications from other apps"));
    ToggleRow(dc, kIdW + 20, mc::T(L"Tampilkan notifikasi semua app", L"Show notifications from all apps"),
              mc::T(L"Discord, WhatsApp, browser, email\u2026 dibaca dari daftar notifikasi Windows milikmu",
                    L"Discord, WhatsApp, browsers, mail\u2026 read from your own Windows notification list"),
              c.notifyOtherApps);
    if (c.modNotifications && c.notifyOtherApps) Note(dc, notify::Feed::Get().Status());
    ToggleRow(dc, kIdW + 30, mc::T(L"Sembunyikan banner Windows", L"Hide Windows' own banners"),
              mc::T(L"Biar tidak muncul dua kali. Kembali seperti semula saat MacClone ditutup",
                    L"So each one shows once. Put back as it was when MacClone quits"),
              c.hideWindowsBanners);
    Note(dc, mc::T(L"MacClone hanya membaca (tidak mengubah) daftar notifikasi Windows, tanpa admin dan tanpa masuk ke app lain. "
                   L"Notifikasi tetap tersimpan di pusat notifikasi Windows. Pemberitahuan sistem Windows (baterai, keamanan) tetap "
                   L"memakai banner Windows.",
                   L"MacClone only reads your Windows notification list (it never changes it), with no admin rights and nothing "
                   L"injected into other apps. Notifications still stay in Windows' notification center. Windows' own system "
                   L"alerts (battery, security) keep Windows' banners."));
}

void SettingsWindow::PageCorners(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    ToggleRow(dc, kIdW + 0, mc::T(L"Nyalakan Hot Corners", L"Turn on Hot Corners"),
              mc::T(L"Diam sebentar di pojok untuk menjalankan aksinya", L"Rest in a corner briefly to run its action"), c.modHotCorners);
    ChoiceRow(dc, kIdW + 5, mc::T(L"Pintasan Mission Control", L"Mission Control shortcut"),
              {mc::T(L"Mati", L"Off"), L"Ctrl+Alt+\u2191", L"F3", L"Ctrl+\u2191"}, c.missionHotkey);
    const wchar_t* names[4] = {mc::T(L"Kiri atas", L"Top left"), mc::T(L"Kanan atas", L"Top right"), mc::T(L"Kiri bawah", L"Bottom left"),
                               mc::T(L"Kanan bawah", L"Bottom right")};
    for (int i = 0; i < 4; ++i) {
        Heading(dc, names[i]);
        if (ButtonRow(dc, kIdW + 10 + i * 20, mc::T(L"Aksi", L"Action"), CornerAction(c.hotCorner[i]))) OpenCornerMenu(i);
        ChoiceRow(dc, kIdW + 11 + i * 20, mc::T(L"Hanya sambil menahan", L"Only while holding"),
                  {mc::T(L"Tanpa", L"None"), L"Ctrl", L"Alt", L"Shift"}, c.hotCornerMod[i]);
    }
    Note(dc, mc::T(L"Dengan tombol, pojok hanya berjalan selama tombol itu ditahan, jadi mouse yang lewat tidak membukanya. "
                   L"Hot Corners diam saat game layar penuh.",
                   L"With a key, the corner only runs while that key is held, so a pointer passing by won't set it off. "
                   L"Hot Corners rest during full-screen games."));
}

void SettingsWindow::OpenCornerMenu(int corner) {
    Config& c = App::Get().Cfg();
    auto item = [this, corner, &c](int a) {
        MenuItem m = MenuItem::Act(CornerAction(a), [this, corner, a] {
            App::Get().Cfg().hotCorner[corner] = a;
            Changed();
            Repaint();
        });
        m.checked = c.hotCorner[corner] == a;
        return m;
    };
    // Grouped: opening things, capturing, quiet, the screen.
    const int groups[][7] = {{0, -1}, {1, 8, 2, 5, 6, 3, 13}, {9, 11, 12, -1}, {10, -1}, {4, 14, 7, -1}};
    std::vector<MenuItem> items;
    for (const auto& g : groups) {
        if (!items.empty()) items.push_back(MenuItem::Sep());
        for (int a : g) {
            if (a < 0) break;
            items.push_back(item(a));
        }
    }
    POINT at;
    GetCursorPos(&at);
    App::Get().Menu().Open(std::move(items), at, false, 200);
}

void SettingsWindow::PageWinAnim(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    const auto& th = Th();
    bool want = c.winAnim;
    ToggleRow(dc, kIdW + 0, mc::T(L"Nyalakan animasi jendela", L"Turn on window animations"), mc::T(L"Eksperimen", L"Experimental"), want);
    if (want && !c.winAnim) {
        // Turning it on always shows the warning first (every time, not only the first).
        changed_ = false;
        App::Get().ShowAlert(
            mc::T(L"Nyalakan animasi jendela?", L"Turn on window animations?"),
            mc::T(L"MacClone akan menggambar animasi di atas jendela app lain tanpa menyuntik kode ke app itu. Tetap saja, sebagian "
                  L"anti-cheat game atau antivirus bisa menganggap program yang mengamati jendela lain mencurigakan. MacClone mematikannya "
                  L"otomatis saat game layar penuh atau proses anti-cheat terdeteksi, tapi risikonya tetap ada di kamu. Kalau ragu, biarkan mati.",
                  L"MacClone will draw animations over other apps' windows without injecting code into them. Even so, some game anti-cheat "
                  L"or antivirus software may treat a program that watches other windows as suspicious. MacClone turns it off for full-screen "
                  L"games and when anti-cheat is detected, but the risk is yours. If unsure, leave it off."),
            {mc::T(L"Nyalakan", L"Turn On"), mc::T(L"Batal", L"Cancel")},
            [](int b) {
                if (b != 0) return;
                Config& cfg = App::Get().Cfg();
                cfg.winAnimWarned = true;
                cfg.winAnim = true;
                App::Get().SaveConfig();
                App::Get().ApplyConfig();
            },
            true);
    } else if (!want && c.winAnim) {
        c.winAnim = false;
        Changed();
    }
    if (c.winAnim && App::Get().Anim()) {
        const std::wstring why = App::Get().Anim()->PausedReason();
        if (!why.empty()) Note(dc, mc::T(L"Sedang berhenti: ", L"Paused: ") + why, true);
    }
    ChoiceRow(dc, kIdW + 10, mc::T(L"Efek minimize", L"Minimize effect"), {L"Genie", mc::T(L"Skala", L"Scale")}, c.winAnimEffect);
    Heading(dc, mc::T(L"Jangan animasikan app ini", L"Never animate these apps"));
    int remove = -1;
    for (size_t i = 0; i < c.winAnimExclude.size(); ++i) {
        const D2D1_RECT_F r = Card(dc, 38.0f);
        if (!InView(r)) continue;
        Text(dc, c.winAnimExclude[i], D2D1::RectF(r.left + 14, r.top, r.right - 60, r.bottom), 12.5f, th.text);
        const int id = kIdW + 100 + static_cast<int>(i);
        const D2D1_RECT_F x = D2D1::RectF(r.right - 36, r.top + 8, r.right - 14, r.top + 30);
        HitArea(id, x);
        if (Hover(id)) FillCircle(dc, (x.left + x.right) / 2, (x.top + x.bottom) / 2, 11, th.hover);
        GClose(dc, Inset(x, 6, 6), th.text2);
        if (Clicked(id)) remove = static_cast<int>(i);
    }
    if (remove >= 0) {
        c.winAnimExclude.erase(c.winAnimExclude.begin() + remove);
        Changed();
    }
    if (ButtonRow(dc, kIdW + 30, mc::T(L"Tambah app", L"Add an app"), mc::T(L"Pilih .exe…", L"Choose .exe…"))) AddExclusion();
    Note(dc, mc::T(L"Game layar penuh dan proses anti-cheat yang dikenal (EasyAntiCheat, BattlEye, Vanguard, FACEIT dan lainnya) selalu dilewati.",
                   L"Full-screen games and known anti-cheat processes (EasyAntiCheat, BattlEye, Vanguard, FACEIT and others) are always skipped."));
}

void SettingsWindow::PageSystem(ID2D1DeviceContext* dc) {
    Config& c = App::Get().Cfg();
    Heading(dc, mc::T(L"Layar penuh", L"Full screen"));
    ToggleRow(dc, kIdW + 0, mc::T(L"Sembunyikan untuk semua app layar penuh", L"Hide for every full-screen app"),
              mc::T(L"Mati: dock dan menu bar tetap tampil, seperti taskbar Windows", L"Off: the dock and menu bar stay, like the Windows taskbar"),
              c.hideInFullscreen);
    ToggleRow(dc, kIdW + 1, mc::T(L"Sembunyikan saat main game layar penuh", L"Hide during full-screen games"),
              mc::T(L"Disarankan nyala, supaya game tidak terganggu", L"Recommended, so games aren't disturbed"), c.hideInGames);
    Heading(dc, mc::T(L"Windows", L"Windows"));
    ToggleRow(dc, kIdW + 10, mc::T(L"Sembunyikan taskbar Windows", L"Hide the Windows taskbar"),
              mc::T(L"Kembali otomatis saat MacClone berhenti", L"Comes back by itself when MacClone stops"), c.hideTaskbar);
    {
        static bool autostart = startup::IsEnabled();
        static double readAt = 0;
        if (mc::Now() - readAt > 5) {
            autostart = startup::IsEnabled();
            readAt = mc::Now();
        }
        bool v = autostart;
        ToggleRow(dc, kIdW + 11, mc::T(L"Jalan otomatis saat Windows mulai", L"Start with Windows"), L"", v);
        if (v != autostart) {
            startup::Set(v, mc::ExePath());
            autostart = v;
            changed_ = false;
        }
    }
    if (ButtonRow(dc, kIdW + 12, mc::T(L"Taskbar Windows hilang?", L"Windows taskbar missing?"), mc::T(L"Pulihkan sekarang", L"Restore now")))
        App::Get().RestoreTaskbarNow();
    Heading(dc, mc::T(L"Pemulihan", L"Recovery"));
    ToggleRow(dc, kIdW + 20, mc::T(L"Penjaga (watchdog)", L"Watchdog"),
              mc::T(L"Kalau MacClone crash: taskbar balik, lalu MacClone dibuka lagi", L"If MacClone crashes: the taskbar returns, then MacClone restarts"),
              c.watchdog);
    Note(dc, mc::T(L"Darurat: Ctrl+Alt+Shift+M menghentikan MacClone dan langsung mengembalikan taskbar.",
                   L"Emergency: Ctrl+Alt+Shift+M stops MacClone and brings the taskbar straight back."));
    Heading(dc, mc::T(L"Performa", L"Performance"));
    ToggleRow(dc, kIdW + 30, mc::T(L"Overlay performa", L"Performance overlay"), mc::T(L"FPS, waktu frame, CPU dan RAM di pojok kiri atas", L"FPS, frame time, CPU and RAM at the top left"), c.modPerfOverlay);
    if (ButtonRow(dc, kIdW + 31, mc::T(L"Uji performa (sekitar 20 detik)", L"Benchmark (about 20 seconds)"), mc::T(L"Jalankan", L"Run"), true))
        App::Get().RunBenchmark();
    Note(dc, mc::T(L"Hasilnya disimpan sebagai teks di folder MacClone dan dibuka otomatis.", L"The result is saved as text in MacClone's folder and opened."));
}

void SettingsWindow::PageAbout(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F r = Card(dc, 150.0f);
    if (InView(r)) {
        IconMacClone(dc, D2D1::RectF(r.left + 20, r.top + 20, r.left + 120, r.top + 120));
        Text(dc, L"MacClone", D2D1::RectF(r.left + 140, r.top + 28, r.right - 20, r.top + 60), 24.0f, th.text, ui::kLeft, DWRITE_FONT_WEIGHT_BOLD);
        Text(dc, std::wstring(mc::T(L"Versi ", L"Version ")) + MACCLONE_VERSION, D2D1::RectF(r.left + 140, r.top + 62, r.right - 20, r.top + 82),
             13.0f, th.text2);
        Text(dc, mc::T(L"Dibuat dari nol dengan C++ dan Direct2D", L"Built from scratch in C++ and Direct2D"),
             D2D1::RectF(r.left + 140, r.top + 84, r.right - 20, r.top + 104), 12.0f, th.text3);
    }
    Note(dc, mc::T(L"MacClone adalah proyek pribadi yang terinspirasi tampilan macOS. Semua ikon, glyph dan animasi digambar sendiri; "
                   L"tidak ada ikon, font, wallpaper atau suara milik Apple. “Mac” dan “macOS” adalah merek dagang Apple Inc.; "
                   L"proyek ini tidak berafiliasi dengan Apple.",
                   L"MacClone is a personal project inspired by the look of macOS. Every icon, glyph and animation is drawn from scratch; "
                   L"no Apple icons, fonts, wallpapers or sounds are used. “Mac” and “macOS” are trademarks of Apple Inc.; "
                   L"this project isn't affiliated with Apple."));
    Heading(dc, mc::T(L"Pembaruan", L"Software Update"));
    Config& uc = App::Get().Cfg();
    ToggleRow(dc, kIdW + 40, mc::T(L"Cari pembaruan otomatis", L"Check for updates automatically"),
              mc::T(L"Saat MacClone mulai dan tiap 6 jam, dari GitHub", L"When MacClone starts and every 6 hours, from GitHub"),
              uc.updateAutoCheck);
    if (ButtonRow(dc, kIdW + 41, mc::T(L"Cari pembaruan sekarang", L"Check for updates now"), mc::T(L"Cari", L"Check Now"), false))
        App::Get().CheckForUpdates();
    {
        const update::Status us = update::Updater::Get().State();
        std::wstring line;
        if (us.phase == update::Phase::UpToDate) line = std::wstring(mc::T(L"Versi ini yang terbaru.", L"This is the newest version."));
        else if (!us.rel.version.empty() && update::Compare(us.rel.version, MACCLONE_VERSION) > 0)
            line = std::wstring(mc::T(L"Versi ", L"Version ")) + us.rel.version + mc::T(L" tersedia.", L" is available.");
        if (!uc.updateSkip.empty() && update::Compare(uc.updateSkip, MACCLONE_VERSION) > 0)
            line += (line.empty() ? L"" : L" ") + std::wstring(mc::T(L"Kamu melewati versi ", L"You skipped version ")) + uc.updateSkip +
                    mc::T(L"; Cari tetap menampilkannya.", L"; Check Now still shows it.");
        Note(dc, (line.empty() ? L"" : line + L" ") +
                     mc::T(L"Pembaruan diunduh dari rilis GitHub MacClone dan dicek SHA-256-nya sebelum dipasang.",
                           L"Updates come from MacClone's GitHub releases, and each download's SHA-256 is checked before it is installed."));
    }
    if (ButtonRow(dc, kIdW + 10, mc::T(L"Lihat intro lagi", L"See the intro again"), mc::T(L"Putar", L"Play"))) {
        Close();
        App::Get().ShowIntro();
    }
    if (ButtonRow(dc, kIdW + 11, mc::T(L"Folder pengaturan dan log", L"Settings and logs folder"), mc::T(L"Buka", L"Open")))
        apps::OpenAsync(mc::DataDir());
    {
        const std::vector<std::wstring> off = crash::OffNames();
        if (!off.empty()) {
            std::wstring list;
            for (const std::wstring& n : off) list += (list.empty() ? L"" : L", ") + n;
            if (ButtonRow(dc, kIdW + 12, mc::T(L"Dimatikan setelah error: ", L"Turned off after an error: ") + list,
                          mc::T(L"Nyalakan lagi", L"Turn parts back on"), true)) {
                crash::ResetOff();
                App::Get().Notify(mc::T(L"Dinyalakan lagi", L"Turned back on"),
                                  mc::T(L"Kalau error lagi, MacClone mematikannya lagi tanpa ikut berhenti.",
                                        L"If one crashes again, MacClone turns it off again and keeps running."));
            }
        }
    }
    Note(dc, mc::T(L"Untuk menghapus MacClone: Pengaturan Windows > Aplikasi > MacClone > Copot, atau jalankan Uninstall.exe di folder instalnya.",
                   L"To remove MacClone: Windows Settings > Apps > MacClone > Uninstall, or run Uninstall.exe in its install folder."));
}

void SettingsWindow::PickGif() {
    const std::wstring p = PickFile(hwnd_, L"GIF", L"*.gif");
    if (p.empty()) return;
    App::Get().Cfg().dockGif = p;
    App::Get().Cfg().dockBg = 1;
    Changed();
}

void SettingsWindow::PasteCalendarLink() {
    std::wstring text;
    if (OpenClipboard(hwnd_)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                text = p;
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    while (!text.empty() && iswspace(text.back())) text.pop_back();
    while (!text.empty() && iswspace(text.front())) text.erase(text.begin());
    if (text.rfind(L"webcal://", 0) == 0) text = L"https://" + text.substr(9);
    if (text.rfind(L"https://", 0) != 0 || text.find(L' ') != std::wstring::npos || text.size() > 2000) {
        calNote_ = mc::T(L"Di clipboard belum ada link kalender (harus diawali https:// atau webcal://).",
                         L"There's no calendar link on the clipboard (it should start with https:// or webcal://).");
        Repaint();
        return;
    }
    calNote_.clear();
    Config& c = App::Get().Cfg();
    c.calLink = text;
    changed_ = true;
    PostMessageW(hwnd_, kMsgApply, 0, 0);
    Repaint();
}

void SettingsWindow::PickWallFolder() {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (FAILED(dlg->Show(hwnd_))) return;
    ComPtr<IShellItem> item;
    PWSTR p = nullptr;
    if (FAILED(dlg->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return;
    App::Get().Cfg().dynWallFolder = p;
    CoTaskMemFree(p);
    App::Get().Cfg().dynWall = 2;
    Changed();
}

void SettingsWindow::AddExclusion() {
    std::wstring p = PickFile(hwnd_, mc::T(L"Program", L"Programs"), L"*.exe");
    if (p.empty()) return;
    p = mc::ToLower(p.substr(p.find_last_of(L"\\/") + 1));
    auto& list = App::Get().Cfg().winAnimExclude;
    if (std::find(list.begin(), list.end(), p) == list.end()) list.push_back(p);
    Changed();
}
