#include "overlays.h"
#include "apps.h"

#include <psapi.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>

using namespace ui;

// ---------------------------------------------------------------------------------------------
// Banner

namespace {
const float kBanW = 344, kBanH = 66, kBanGap = 10, kBanMargin = 26;
const double kBanLife = 5.0, kBanIn = 0.42, kBanOut = 0.26, kBanMove = 0.34;
const UINT_PTR kTimerExpire = 1;
const int kIdBanner = 100, kIdBannerClose = 200;
const size_t kBanMax = 3;
} // namespace

bool BannerCard::Create(Content c, int id) {
    c_ = std::move(c);
    id_ = id;
    return CreateWindowFor(L"MacClone.BannerCard", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                           L"MacClone Notification");
}

void BannerCard::PlaceAt(int slot, bool arriving) {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const int w = static_cast<int>((kBanW + 2 * kBanMargin) * scale_);
    const int h = static_cast<int>((kBanH + 2 * kBanMargin) * scale_);
    const int top = mon.top + App::Get().MenuBarHeight() + static_cast<int>(2 * scale_) - static_cast<int>(kBanMargin * scale_) + 8;
    const int x = mon.right - w + static_cast<int>(10 * scale_);
    const int y = top + static_cast<int>(std::lround(slot * (kBanH + kBanGap) * scale_));
    const bool reduce = App::Get().Cfg().reduceMotion;
    if (arriving) {
        SetBounds(x, y, w, h);
        UpdateScale();
        const int m = static_cast<int>(kBanMargin * scale_), e = static_cast<int>(8 * scale_);
        SetHitRects({RECT{m - e, m - e, w - m, h - m}}); // the panel, plus the close button at its corner
        UseGlassRegion({RECT{m - e, m - e, m + e, m + e}});
        slot_ = slot;
        Show(true, false);
        // Slides in from the right edge of the screen on a spring.
        AnimateSlideIn(reduce ? 0.0f : (kBanW + kBanMargin) * scale_, 0.0f, reduce ? 0.2f : static_cast<float>(kBanIn), true);
        return;
    }
    if (slot == slot_) return;
    const int oldY = y_;
    slot_ = slot;
    SetBounds(x, y, w, h);
    // Glide from the old place to the new one.
    if (!reduce) AnimateSlideIn(0.0f, static_cast<float>(oldY - y), static_cast<float>(kBanMove), false);
}

void BannerCard::Leave() {
    if (leaving_) return;
    leaving_ = true;
    KillTimer(hwnd_, kTimerExpire);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateSlideOut(reduce ? 0.0f : (kBanW + kBanMargin) * scale_ * 0.6f, 0.0f, static_cast<float>(kBanOut));
    if (onLeave) onLeave(this);
}

void BannerCard::OnClick(int id) {
    if (id == kIdBanner) {
        if (!c_.aumid.empty()) apps::LaunchAsync(L"aumid:" + c_.aumid); // open the app that sent it
        else App::Get().ToggleCalendar();
    }
    if (id == kIdBanner || id == kIdBannerClose) Leave();
}

LRESULT BannerCard::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerExpire) {
        KillTimer(hwnd_, kTimerExpire);
        // Stay while the pointer rests on the banner, like on a Mac.
        if (Hover(kIdBanner) || Hover(kIdBannerClose)) SetTimer(hwnd_, kTimerExpire, 2000, nullptr);
        else Leave();
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return Surface::Handle(m, w, l);
}

void BannerCard::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    if (leaveAt > 0) {
        // Start the life timer once the banner is on screen.
        SetTimer(hwnd_, kTimerExpire, static_cast<UINT>(std::max(0.05, leaveAt - mc::Now()) * 1000), nullptr);
        leaveAt = 0;
    }
    const D2D1_RECT_F r = D2D1::RectF(kBanMargin, kBanMargin, kBanMargin + kBanW, kBanMargin + kBanH);
    DrawGlass(dc, cache_, r, 16, true, 0.12f);
    if (!leaving_) HitArea(kIdBanner, r);
    if (!icon_ && !c_.iconPx.Empty()) {
        icon_ = Gfx::Get().MakeBitmap(c_.iconPx);
        c_.iconPx = IconPixels{};
    }
    const D2D1_RECT_F ir = D2D1::RectF(r.left + 12, r.top + 15, r.left + 48, r.top + 51);
    if (icon_) dc->DrawBitmap(icon_.Get(), ir, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    else IconMacClone(dc, ir);
    const std::wstring when = c_.app.empty() ? std::wstring(mc::T(L"sekarang", L"now")) : c_.app + L" · " + mc::T(L"sekarang", L"now");
    const float whenW = c_.app.empty() ? 56.0f : 120.0f;
    Text(dc, c_.title, D2D1::RectF(r.left + 58, r.top + 11, r.right - whenW - 18, r.top + 31), 13.0f, th.text, ui::kLeft,
         DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(dc, when, D2D1::RectF(r.right - whenW - 14, r.top + 11, r.right - 14, r.top + 31), 11.5f, th.text3, ui::kRight);
    Text(dc, c_.body, D2D1::RectF(r.left + 58, r.top + 31, r.right - 14, r.bottom - 10), 12.5f, th.text2);
    if (!leaving_ && (Hover(kIdBanner) || Hover(kIdBannerClose))) {
        const D2D1_RECT_F c = D2D1::RectF(r.left - 7, r.top - 7, r.left + 13, r.top + 13);
        HitArea(kIdBannerClose, c);
        FillCircle(dc, (c.left + c.right) / 2, (c.top + c.bottom) / 2, 10, th.dark ? Rgba(70, 70, 76) : Rgba(240, 240, 244));
        StrokeRR(dc, c, 10, th.separator);
        GClose(dc, Inset(c, 6, 6), th.text2);
    }
}

void Banner::Push(const std::wstring& title, const std::wstring& body, const std::wstring& app, const std::wstring& aumid,
                  const IconPixels* icon) {
    Collect();
    BannerCard::Content c;
    c.title = title;
    c.body = body;
    c.app = app;
    c.aumid = aumid;
    if (icon) c.iconPx = *icon;
    auto card = std::make_unique<BannerCard>();
    if (!card->Create(std::move(c), nextId_++)) return;
    card->leaveAt = mc::Now() + kBanLife;
    card->onLeave = [this](BannerCard*) { Restack(); };
    BannerCard* fresh = card.get();
    // Newest on top; at most three on screen.
    cards_.insert(cards_.begin(), std::move(card));
    size_t shown = 0;
    for (auto& k : cards_)
        if (!k->Leaving() && ++shown > kBanMax) k->Leave();
    Restack();
    fresh->PlaceAt(0, true);
}

void Banner::Restack() {
    int slot = 0;
    for (auto& k : cards_) {
        if (k->Leaving()) continue;
        if (k->Visible()) k->PlaceAt(slot, false);
        ++slot;
    }
}

void Banner::Collect() {
    cards_.erase(std::remove_if(cards_.begin(), cards_.end(), [](const std::unique_ptr<BannerCard>& k) { return !k->Visible(); }),
                 cards_.end());
}

bool Banner::Visible() const {
    for (const auto& k : cards_)
        if (k->Visible() && !k->Leaving()) return true;
    return false;
}

std::vector<RECT> Banner::CardRects() const {
    std::vector<RECT> out;
    for (const auto& k : cards_)
        if (k->Visible() && !k->Leaving()) out.push_back(k->ScreenRect());
    return out;
}

void Banner::Show(bool show) {
    if (show) return;
    for (auto& k : cards_) k->Show(false);
    cards_.clear();
}

// ---------------------------------------------------------------------------------------------
// Alert

namespace {
const float kAlertW = 290, kAlertMargin = 30;
const int kIdAlertBtn0 = 10;
} // namespace

bool Alert::Create(const std::wstring& title, const std::wstring& body, std::vector<std::wstring> buttons,
                   std::function<void(int)> onDone, bool warning) {
    title_ = title;
    body_ = body;
    buttons_ = std::move(buttons);
    if (buttons_.empty()) buttons_.push_back(L"OK");
    if (buttons_.size() > 3) buttons_.resize(3);
    onDone_ = std::move(onDone);
    warning_ = warning;
    if (!CreateWindowFor(L"MacClone.Alert", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, title.c_str())) return false;

    // Measure the text to size the window.
    // The layout is made once here and reused for every frame.
    bodyH_ = 20;
    bodyLayout_.Reset();
    if (SUCCEEDED(Gfx::Get().DWrite()->CreateTextLayout(body_.c_str(), static_cast<UINT32>(body_.size()), Font(12.0f), kAlertW - 40, 1000,
                                                        &bodyLayout_))) {
        bodyLayout_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP); // the shared font is single-line
        bodyLayout_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        DWRITE_TEXT_METRICS m;
        if (SUCCEEDED(bodyLayout_->GetMetrics(&m))) bodyH_ = m.height;
    }
    scale_ = App::Get().MonitorScale();
    const float hd = 20 + 54 + 12 + 24 + 6 + bodyH_ + 18 + buttons_.size() * 36.0f + 10;
    const int w = static_cast<int>((kAlertW + 2 * kAlertMargin) * scale_), h = static_cast<int>((hd + 2 * kAlertMargin) * scale_);
    const RECT mon = App::Get().MonitorRect();
    SetBounds(mon.left + (mon.right - mon.left - w) / 2, mon.top + (mon.bottom - mon.top - h) * 2 / 5, w, h);
    UpdateScale();
    const int m = static_cast<int>(kAlertMargin * scale_);
    SetHitRects({RECT{m, m, w - m, h - m}});
    UseGlassRegion();
    Show(true, true);
    AnimateOpen(1.08f, w / 2.0f, h / 2.0f, 0.2f);
    SetForegroundWindow(hwnd_);
    MessageBeep(warning ? MB_ICONWARNING : MB_OK);
    return true;
}

void Alert::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F r = D2D1::RectF(kAlertMargin, kAlertMargin, Dw() - kAlertMargin, Dh() - kAlertMargin);
    DrawGlass(dc, cache_, r, 16, true, 0.3f);
    const float cx = (r.left + r.right) / 2;
    const D2D1_RECT_F ic = D2D1::RectF(cx - 27, r.top + 20, cx + 27, r.top + 74);
    IconMacClone(dc, ic);
    if (warning_) {
        // A small yellow sign on the icon.
        const D2D1_RECT_F wb = D2D1::RectF(ic.right - 20, ic.bottom - 20, ic.right + 4, ic.bottom + 4);
        FillCircle(dc, (wb.left + wb.right) / 2, (wb.top + wb.bottom) / 2, 12, Rgba(255, 204, 0));
        Text(dc, L"!", wb, 15.0f, Rgba(60, 40, 0), ui::kCenter, DWRITE_FONT_WEIGHT_BOLD);
    }
    float y = ic.bottom + 12;
    Text(dc, title_, D2D1::RectF(r.left + 16, y, r.right - 16, y + 24), 14.0f, th.text, ui::kCenter, DWRITE_FONT_WEIGHT_BOLD);
    y += 30;
    if (bodyLayout_) dc->DrawTextLayout(D2D1::Point2F(r.left + 20, y), bodyLayout_.Get(), Gfx::Get().Brush(th.text));
    y += bodyH_ + 18;
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const D2D1_RECT_F b = D2D1::RectF(r.left + 16, y, r.right - 16, y + 28);
        Button(dc, kIdAlertBtn0 + static_cast<int>(i), b, buttons_[i], i == 0);
        y += 36;
    }
}

void Alert::OnClick(int id) {
    if (id >= kIdAlertBtn0 && id < kIdAlertBtn0 + static_cast<int>(buttons_.size())) Finish(id - kIdAlertBtn0);
}

bool Alert::OnKey(WPARAM vk) {
    if (vk == VK_RETURN) {
        Finish(0);
        return true;
    }
    if (vk == VK_ESCAPE) {
        Finish(buttons_.size() > 1 ? static_cast<int>(buttons_.size()) - 1 : -1);
        return true;
    }
    return false;
}

void Alert::Finish(int button) {
    if (done_) return;
    done_ = true;
    result_ = button;
    AnimateClose(0.96f, 0.14f);
    // The callback runs after the window has gone, so it can open another alert safely.
    auto cb = onDone_;
    onDone_ = nullptr;
    if (cb) cb(button);
}

void Alert::OnHidden() {
    if (!done_) {
        done_ = true;
        if (onDone_) {
            auto cb = onDone_;
            onDone_ = nullptr;
            cb(-1);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Intro

namespace {
const int kIdIntroNext = 10, kIdIntroSkip = 11;
}

bool Intro::Create() {
    return CreateWindowFor(L"MacClone.Intro", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, nullptr, L"MacClone");
}

void Intro::Play() {
    const RECT mon = App::Get().MonitorRect();
    scale_ = App::Get().MonitorScale();
    SetBounds(mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top);
    UpdateScale();
    ClearHitRects();
    step_ = 0;
    start_ = mc::Now();
    Show(true, true);
    AnimateOpen(1.0f, W() / 2.0f, H() / 2.0f, 0.4f);
    SetForegroundWindow(hwnd_);
}

void Intro::Close() {
    if (!IsOpen()) return;
    Config& c = App::Get().Cfg();
    if (!c.firstRunDone) {
        c.firstRunDone = true;
        App::Get().SaveConfig();
    }
    AnimateClose(1.04f, 0.35f);
}

bool Intro::OnKey(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_RETURN || vk == VK_SPACE || vk == VK_RIGHT) {
        OnClick(kIdIntroNext);
        return true;
    }
    return false;
}

void Intro::OnClick(int id) {
    if (id == kIdIntroSkip) Close();
    if (id == kIdIntroNext) {
        if (step_ >= 1) Close();
        else {
            step_ = 1;
            start_ = mc::Now();
        }
    }
    Repaint();
}

void Intro::DrawUI(ID2D1DeviceContext* dc) {
    const float W = Dw(), H = Dh();
    const float t = static_cast<float>(mc::Now() - start_);
    const D2D1_RECT_F all = D2D1::RectF(0, 0, W, H);
    // A deep backdrop with slowly drifting color light (all drawn here, no pictures).
    dc->FillRectangle(all, Gfx::Get().Brush(Rgba(10, 12, 24)));
    const D2D1_COLOR_F blobs[3] = {Rgba(40, 90, 255, 0.55f), Rgba(200, 60, 220, 0.45f), Rgba(20, 200, 190, 0.40f)};
    static ComPtr<ID2D1RadialGradientBrush> b[3];
    static uint64_t gen = ~0ull;
    if (gen != Gfx::Get().Generation()) {
        for (int i = 0; i < 3; ++i) {
            D2D1_GRADIENT_STOP st[2] = {{0.0f, blobs[i]}, {1.0f, Alpha(blobs[i], 0)}};
            ComPtr<ID2D1GradientStopCollection> col;
            dc->CreateGradientStopCollection(st, 2, &col);
            b[i].Reset();
            if (col) dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(), D2D1::Point2F(), 1, 1), col.Get(), &b[i]);
        }
        gen = Gfx::Get().Generation();
    }
    const float R = std::max(W, H) * 0.45f;
    for (int i = 0; i < 3; ++i) {
        if (Gfx::IsWine()) {
            // Wine draws gradient stops opaque: rings of fading color stand in (tests only).
            const float a = t * (0.13f + 0.05f * i) + i * 2.1f;
            const D2D1_POINT_2F c = D2D1::Point2F(W * (0.5f + 0.32f * std::cos(a)), H * (0.5f + 0.28f * std::sin(a * 1.3f)));
            for (int k = 10; k >= 1; --k)
                dc->FillEllipse(D2D1::Ellipse(c, R * k / 10, R * k / 10), Gfx::Get().Brush(Alpha(blobs[i], blobs[i].a * 0.16f)));
            continue;
        }
        if (!b[i]) continue;
        const float a = t * (0.13f + 0.05f * i) + i * 2.1f;
        b[i]->SetCenter(D2D1::Point2F(W * (0.5f + 0.32f * std::cos(a)), H * (0.5f + 0.28f * std::sin(a * 1.3f))));
        b[i]->SetRadiusX(R);
        b[i]->SetRadiusY(R);
        dc->FillRectangle(all, b[i].Get());
    }
    const D2D1_COLOR_F white = Rgba(255, 255, 255);
    const float cx = W / 2, cy = H / 2;
    if (step_ == 0) {
        const float k = mc::EaseOutBack(mc::Clamp(t / 0.9f, 0, 1));
        const float s = 120 * (0.6f + 0.4f * k);
        const float a = mc::Clamp(t / 0.6f, 0, 1);
        dc->PushLayer(D2D1::LayerParameters1(D2D1::RectF(cx - s, cy - 110 - s, cx + s, cy - 110 + s), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::IdentityMatrix(), a),
                      nullptr);
        IconMacClone(dc, D2D1::RectF(cx - s / 2, cy - 110 - s / 2, cx + s / 2, cy - 110 + s / 2));
        dc->PopLayer();
        // "hello" in a few languages, one after another.
        const wchar_t* hello[] = {L"halo", L"hello", L"hola", L"bonjour", L"ciao", L"hallo", L"olá"};
        const int n = static_cast<int>(std::size(hello));
        const float per = 1.6f;
        const float tt = std::max(0.0f, t - 0.6f);
        const int i = static_cast<int>(tt / per) % n;
        const float f = std::fmod(tt, per) / per;
        const float fa = f < 0.2f ? f / 0.2f : f > 0.8f ? (1 - f) / 0.2f : 1.0f;
        Text(dc, hello[i], D2D1::RectF(0, cy - 30, W, cy + 50), 64.0f, Alpha(white, fa * mc::Clamp(t - 0.4f, 0, 1)), ui::kCenter,
             DWRITE_FONT_WEIGHT_LIGHT);
        Text(dc, mc::T(L"Selamat datang di MacClone", L"Welcome to MacClone"), D2D1::RectF(0, cy + 60, W, cy + 90), 18.0f,
             Alpha(white, 0.8f * mc::Clamp((t - 1.0f) / 0.6f, 0, 1)), ui::kCenter);
    } else {
        const float a = mc::Clamp(t / 0.4f, 0, 1);
        Text(dc, mc::T(L"Yang perlu kamu tahu", L"Good to know"), D2D1::RectF(0, cy - 190, W, cy - 150), 28.0f, Alpha(white, a), ui::kCenter,
             DWRITE_FONT_WEIGHT_SEMI_BOLD);
        struct Tip {
            void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F);
            const wchar_t *id, *en;
        };
        const Tip tips[4] = {
            {GDock, L"Dock di bawah: klik untuk buka, klik kanan untuk sematkan, seret untuk mengatur.",
             L"The dock at the bottom: click to open, right-click to keep, drag to arrange."},
            {GMenuBar, L"Menu bar di atas: menu app yang aktif, Control Center dan kalender di kanan.",
             L"The menu bar at the top: the front app's menus, Control Center and the calendar on the right."},
            {GSearch, L"Alt+Spasi membuka launcher untuk cari app, file dan hitung cepat.",
             L"Alt+Space opens the launcher to find apps and files and do quick math."},
            {GShield, L"Darurat? Ctrl+Alt+Shift+M menghentikan MacClone dan taskbar Windows langsung kembali.",
             L"Emergency? Ctrl+Alt+Shift+M stops MacClone and the Windows taskbar comes right back."},
        };
        for (int i = 0; i < 4; ++i) {
            const float k = mc::EaseOutCubic(mc::Clamp((t - 0.1f * i) / 0.45f, 0, 1));
            const float y = cy - 120 + i * 62 + (1 - k) * 16;
            const D2D1_RECT_F row = D2D1::RectF(cx - 300, y, cx + 300, y + 52);
            dc->PushLayer(D2D1::LayerParameters1(Inset(row, -8, -8), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), k), nullptr);
            FillRR(dc, row, 12, Rgba(255, 255, 255, 0.08f));
            const D2D1_RECT_F ic = D2D1::RectF(row.left + 12, row.top + 10, row.left + 44, row.top + 42);
            FillRR(dc, ic, 8, Rgba(10, 132, 255));
            tips[i].glyph(dc, Inset(ic, 6, 6), white);
            Text(dc, mc::T(tips[i].id, tips[i].en), D2D1::RectF(row.left + 58, row.top, row.right - 12, row.bottom), 13.5f, white);
            dc->PopLayer();
        }
    }
    const bool ready = step_ == 1 ? t > 0.5f : t > 1.6f;
    const D2D1_RECT_F btn = D2D1::RectF(cx - 90, H - 150, cx + 90, H - 112);
    if (ready) {
        Button(dc, kIdIntroNext, btn, step_ == 1 ? mc::T(L"Mulai", L"Get Started") : mc::T(L"Lanjut", L"Continue"), true);
        HitArea(kIdIntroSkip, D2D1::RectF(W - 140, 30, W - 30, 60));
        Text(dc, mc::T(L"Lewati", L"Skip"), D2D1::RectF(W - 140, 30, W - 30, 60), 13.0f,
             Hover(kIdIntroSkip) ? white : Rgba(255, 255, 255, 0.6f), ui::kRight);
    }
}

// ---------------------------------------------------------------------------------------------
// AppBarSlot

namespace {
const UINT kAppBarMsg = WM_APP + 80;
}

AppBarSlot::~AppBarSlot() { Remove(); }

LRESULT CALLBACK AppBarSlot::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<AppBarSlot*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (self && m == kAppBarMsg) {
        if (w == ABN_POSCHANGED) self->Apply();
        if (w == ABN_FULLSCREENAPP) App::Get().OnFullscreenNotice();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

bool AppBarSlot::Create(UINT edge) {
    edge_ = edge;
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"MacClone.AppBar";
        RegisterClassW(&wc);
        registered = true;
    }
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"MacClone.AppBar", L"MacClone", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) return false;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    return true;
}

void AppBarSlot::Listen(bool on) {
    listen_ = on;
    SetThickness(thickness_);
}

void AppBarSlot::SetThickness(int px) {
    if (!hwnd_) return;
    const bool wantReg = px > 0 || listen_;
    if (registered_ && reserving_ && px <= 0) {
        // Give the space back: the shell only forgets a reservation when the bar is removed.
        APPBARDATA abd = {sizeof(abd), hwnd_};
        SHAppBarMessage(ABM_REMOVE, &abd);
        registered_ = reserving_ = false;
    }
    if (wantReg && !registered_) {
        APPBARDATA abd = {sizeof(abd), hwnd_};
        abd.uCallbackMessage = kAppBarMsg;
        registered_ = SHAppBarMessage(ABM_NEW, &abd) != 0;
    } else if (!wantReg && registered_) {
        APPBARDATA abd = {sizeof(abd), hwnd_};
        SHAppBarMessage(ABM_REMOVE, &abd);
        registered_ = reserving_ = false;
    }
    thickness_ = px;
    if (px > 0) Apply();
}

void AppBarSlot::Apply() {
    if (!registered_ || thickness_ <= 0) return;
    const RECT mon = App::Get().MonitorRect();
    APPBARDATA abd = {sizeof(abd), hwnd_};
    abd.uEdge = edge_;
    abd.rc = mon;
    if (edge_ == ABE_TOP) abd.rc.bottom = mon.top + thickness_;
    else abd.rc.top = mon.bottom - thickness_;
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    if (edge_ == ABE_TOP) abd.rc.bottom = abd.rc.top + thickness_;
    else abd.rc.top = abd.rc.bottom - thickness_;
    SHAppBarMessage(ABM_SETPOS, &abd);
    reserving_ = true;
}

void AppBarSlot::Remove() {
    if (registered_ && hwnd_) {
        APPBARDATA abd = {sizeof(abd), hwnd_};
        SHAppBarMessage(ABM_REMOVE, &abd);
    }
    registered_ = reserving_ = false;
    thickness_ = 0;
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
}

// ---------------------------------------------------------------------------------------------
// perf

namespace perf {
namespace {
struct Slot {
    const wchar_t* name;
    double ms;
};
std::array<Slot, 16> g_cur{}, g_last{};
int g_curN = 0, g_lastN = 0;
double g_frameStart = 0, g_frameCpu = 0;
double g_winStart = 0;
int g_frames = 0, g_lastFrames = 0;
double g_worst = 0, g_lastWorst = 0, g_total = 0, g_lastTotal = 0;
double g_prevFrameStart = 0, g_ivSum = 0, g_ivMax = 0;
int g_ivN = 0, g_late = 0;
Stats g_lastPace;
uint64_t g_blurAtWin = 0;
bool g_recording = false;
std::vector<double> g_record;
FILETIME g_prevK = {}, g_prevU = {};
double g_prevWall = 0;

uint64_t Ft(const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }
} // namespace

void BeginFrame() {
    g_frameStart = mc::Now();
    // Pacing: frames in a row (a gap over 100 ms means MacClone was idle in between, not late).
    const double iv = g_frameStart - g_prevFrameStart;
    if (g_prevFrameStart > 0 && iv < 0.1) {
        const double ms = iv * 1000.0;
        g_ivSum += ms;
        g_ivMax = std::max(g_ivMax, ms);
        ++g_ivN;
        const double refresh = Gfx::Get().Layered() ? 1000.0 / 60.0 : Gfx::Get().RefreshInterval() * 1000.0;
        if (ms > refresh * 1.5) ++g_late;
    }
    g_prevFrameStart = g_frameStart;
    g_frameCpu = 0;
    if (g_winStart == 0) g_winStart = g_frameStart;
}

void RecordRender(const wchar_t* module, double ms) {
    g_frameCpu += ms;
    for (int i = 0; i < g_curN; ++i)
        if (g_cur[i].name == module) {
            g_cur[i].ms += ms;
            return;
        }
    if (g_curN < static_cast<int>(g_cur.size())) g_cur[g_curN++] = Slot{module, ms};
}

void EndFrame(bool presented) {
    const double now = mc::Now();
    if (presented) {
        const double ms = (now - g_frameStart) * 1000.0;
        ++g_frames;
        g_total += ms;
        g_worst = std::max(g_worst, ms);
        if (g_recording && g_record.size() < g_record.capacity()) g_record.push_back(ms);
    }
    if (now - g_winStart >= 1.0) {
        g_last = g_cur;
        g_lastN = g_curN;
        g_lastFrames = g_frames;
        g_lastWorst = g_worst;
        g_lastTotal = g_total;
        g_lastPace.intervals = g_ivN;
        g_lastPace.intervalAvgMs = g_ivN ? g_ivSum / g_ivN : 0;
        g_lastPace.intervalMaxMs = g_ivMax;
        g_lastPace.late = g_late;
        g_lastPace.refreshHz = Gfx::Get().Layered() ? 60.0 : 1.0 / std::max(0.001, Gfx::Get().RefreshInterval());
        const uint64_t blurs = glass::Glass::Get().BlurCount();
        g_lastPace.blurs = blurs - g_blurAtWin;
        g_blurAtWin = blurs;
        g_ivN = g_late = 0;
        g_ivSum = g_ivMax = 0;
        g_curN = 0;
        g_frames = 0;
        g_worst = g_total = 0;
        g_winStart = now;
    }
}

Stats Last() {
    Stats s;
    s.frames = g_lastFrames;
    s.worstMs = g_lastWorst;
    s.totalMs = g_lastTotal;
    s.intervals = g_lastPace.intervals;
    s.intervalAvgMs = g_lastPace.intervalAvgMs;
    s.intervalMaxMs = g_lastPace.intervalMaxMs;
    s.late = g_lastPace.late;
    s.refreshHz = g_lastPace.refreshHz;
    s.blurs = g_lastPace.blurs;
    for (int i = 0; i < g_lastN; ++i) s.perModule.emplace_back(g_last[i].name, g_last[i].ms);
    return s;
}

void ProcessUsage(double& cpuPercent, double& workingSetMb, double& privateMb) {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const double wall = mc::Now();
    if (g_prevWall > 0 && wall > g_prevWall) {
        const double cpu = static_cast<double>((Ft(k) - Ft(g_prevK)) + (Ft(u) - Ft(g_prevU))) / 1e7;
        cpuPercent = 100.0 * cpu / (wall - g_prevWall);
    } else {
        cpuPercent = 0;
    }
    g_prevK = k;
    g_prevU = u;
    g_prevWall = wall;
    PROCESS_MEMORY_COUNTERS_EX pm = {};
    pm.cb = sizeof(pm);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof(pm))) {
        workingSetMb = pm.WorkingSetSize / 1048576.0;
        privateMb = pm.PrivateUsage / 1048576.0;
    }
}

void StartRecording() {
    g_record.clear();
    g_record.reserve(100000);
    g_recording = true;
}

std::vector<double> StopRecording() {
    g_recording = false;
    std::vector<double> out;
    out.swap(g_record);
    return out;
}
} // namespace perf

// ---------------------------------------------------------------------------------------------
// PerfOverlay

namespace {
const UINT_PTR kTimerPerf = 1;
}

bool PerfOverlay::Create() {
    if (!CreateWindowFor(L"MacClone.Perf", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, WS_POPUP, nullptr,
                         L"MacClone Performance"))
        return false;
    return true;
}

void PerfOverlay::Start() {
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    SetBounds(mon.left + static_cast<int>(10 * scale_), mon.top + App::Get().MenuBarHeight() + static_cast<int>(10 * scale_),
              static_cast<int>(280 * scale_), static_cast<int>(190 * scale_));
    UpdateScale();
    double a, b, c;
    perf::ProcessUsage(a, b, c);
    Show(true, false);
    SetTimer(hwnd_, kTimerPerf, 500, nullptr);
}

void PerfOverlay::Stop() {
    KillTimer(hwnd_, kTimerPerf);
    if (log_ != INVALID_HANDLE_VALUE) {
        CloseHandle(log_);
        log_ = INVALID_HANDLE_VALUE;
    }
    Show(false);
}

LRESULT PerfOverlay::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT; // never takes the mouse
    if (m == WM_TIMER && w == kTimerPerf) {
        stats_ = perf::Last();
        perf::ProcessUsage(cpu_, ws_, priv_);
        if (mc::Now() - lastLog_ >= 1.0) {
            lastLog_ = mc::Now();
            LogLine();
        }
        Repaint();
        return 0;
    }
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return Surface::Handle(m, w, l);
}

// One line per second while the overlay is on: %APPDATA%\MacClone\logs\frametimes.csv, so the
// numbers can be sent along with a report of stutter.
void PerfOverlay::LogLine() {
    if (log_ == INVALID_HANDLE_VALUE) {
        const std::wstring dir = mc::LogDir();
        if (dir.empty()) return;
        const std::wstring path = dir + L"\\frametimes.csv";
        log_ = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log_ == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER size = {};
        if (GetFileSizeEx(log_, &size) && size.QuadPart > 8 * 1024 * 1024) { // keep it small: start over past 8 MB
            SetFilePointer(log_, 0, nullptr, FILE_BEGIN);
            SetEndOfFile(log_);
            size.QuadPart = 0;
        }
        if (size.QuadPart == 0) {
            const char head[] = "time,fps,refresh_hz,clock,interval_avg_ms,interval_max_ms,late_frames,draw_avg_ms,draw_max_ms,blurs,cpu_pct,ram_mb\r\n";
            DWORD wr;
            WriteFile(log_, head, sizeof(head) - 1, &wr, nullptr);
        }
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    char clock[16] = {};
    WideCharToMultiByte(CP_UTF8, 0, Gfx::Get().Layered() ? L"layered" : Gfx::Get().ClockName(), -1, clock, 15, nullptr, nullptr);
    char line[256];
    const double avg = stats_.frames ? stats_.totalMs / stats_.frames : 0;
    const int n = snprintf(line, sizeof(line), "%02d:%02d:%02d,%d,%.1f,%s,%.2f,%.2f,%d,%.2f,%.2f,%llu,%.1f,%.0f\r\n", st.wHour, st.wMinute,
                           st.wSecond, stats_.frames, stats_.refreshHz, clock, stats_.intervalAvgMs, stats_.intervalMaxMs, stats_.late, avg,
                           stats_.worstMs, static_cast<unsigned long long>(stats_.blurs), cpu_, priv_ > 0 ? priv_ : ws_);
    DWORD wr;
    if (n > 0) WriteFile(log_, line, static_cast<DWORD>(n), &wr, nullptr);
}

void PerfOverlay::DrawUI(ID2D1DeviceContext* dc) {
    const D2D1_COLOR_F white = Rgba(255, 255, 255), dim = Rgba(255, 255, 255, 0.65f);
    const float lines = 5.0f + std::min<size_t>(stats_.perModule.size(), 5);
    const D2D1_RECT_F r = D2D1::RectF(0, 0, Dw(), 12 + lines * 17);
    // The window shows only its rounded card (an empty region would hide it on Windows, which
    // clips what a window draws to its region); the mouse passes through it (WM_NCHITTEST).
    SetHitShapes({HitShape{RECT{0, 0, w_, static_cast<LONG>(std::ceil(r.bottom * scale_))}, 8 * scale_, 0}});
    FillRR(dc, r, 8, Rgba(0, 0, 0, 0.62f));
    wchar_t buf[160];
    const double avg = stats_.frames ? stats_.totalMs / stats_.frames : 0;
    // FPS here counts frames MacClone actually drew. 0 means it is idle (nothing changed), which is
    // what it should be most of the time.
    const D2D1_COLOR_F fpsColor = stats_.late > 0 || stats_.worstMs > 8 ? Rgba(255, 90, 80)
                                  : stats_.worstMs > 4               ? Rgba(255, 204, 0)
                                                                     : Rgba(110, 255, 140);
    swprintf(buf, 160, L"%d FPS%ls   draw avg %.2f ms   max %.2f ms", stats_.frames, stats_.frames ? L"" : mc::T(L" (diam)", L" (idle)"), avg,
             stats_.worstMs);
    Text(dc, buf, D2D1::RectF(10, 6, r.right - 6, 23), 11.5f, fpsColor, ui::kLeft, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    swprintf(buf, 160, L"Pace %.1f ms avg, %.1f max, %d late   (%.0f Hz %ls)", stats_.intervalAvgMs, stats_.intervalMaxMs, stats_.late,
             stats_.refreshHz, Gfx::Get().Layered() ? L"layered" : Gfx::Get().ClockName());
    Text(dc, buf, D2D1::RectF(10, 23, r.right - 6, 40), 11.0f, stats_.late ? Rgba(255, 150, 130) : white);
    swprintf(buf, 160, L"CPU %.1f%%   RAM %.0f MB   glass blurs %llu/s", cpu_, priv_ > 0 ? priv_ : ws_,
             static_cast<unsigned long long>(stats_.blurs));
    Text(dc, buf, D2D1::RectF(10, 40, r.right - 6, 57), 11.0f, white);
    Text(dc, L"Log: %APPDATA%\\MacClone\\logs\\frametimes.csv", D2D1::RectF(10, 57, r.right - 6, 74), 10.0f, dim);
    Text(dc, mc::T(L"waktu gambar per modul (per detik):", L"draw time per module (per second):"), D2D1::RectF(10, 74, r.right - 6, 91), 10.5f, dim);
    float y = 91;
    int shown = 0;
    for (const auto& pm : stats_.perModule) {
        if (shown++ >= 5) break;
        swprintf(buf, 128, L"%ls  %.2f ms", pm.first.c_str(), pm.second);
        Text(dc, buf, D2D1::RectF(16, y, r.right - 6, y + 17), 10.5f, dim);
        y += 17;
    }
}
