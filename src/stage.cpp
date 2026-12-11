#include "stage.h"
#include "app.h"
#include "dock.h"

#include <algorithm>
#include <cmath>

using namespace ui;

namespace {
const int kSpringIn = 1;
const UINT_PTR kEdgeTimer = 1;
const float kStripW = 196.0f;   // DIPs
const float kBoxW = 150.0f, kBoxH = 98.0f, kGap = 26.0f;
const size_t kMaxCards = 5;

bool Ours(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

// Windows of other apps are told without waiting, so a frozen app can't freeze MacClone.
void ShowWin(HWND h, int cmd) {
    if (Ours(h)) ShowWindow(h, cmd);
    else ShowWindowAsync(h, cmd);
}

// The window that holds the desktop's icons (Progman, or the WorkerW that took them over).
HWND DesktopLayer() {
    HWND found = nullptr;
    EnumWindows(
        [](HWND h, LPARAM l) -> BOOL {
            if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) {
                *reinterpret_cast<HWND*>(l) = h;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found ? found : FindWindowW(L"Progman", nullptr);
}
} // namespace

namespace stage {
void Touch(std::vector<std::wstring>& order, const std::wstring& key) {
    if (key.empty()) return;
    order.erase(std::remove(order.begin(), order.end(), key), order.end());
    order.insert(order.begin(), key);
    if (order.size() > 24) order.resize(24);
}
} // namespace stage

StageManager::~StageManager() {
    if (on_) SetOn(false);
    ReleaseThumbs();
    if (edge_) DestroyWindow(edge_);
}

bool StageManager::Create() {
    if (!CreateWindowFor(L"MacClone.Stage", WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WS_POPUP, nullptr, L"MacClone Stage Manager")) return false;
    CreateEdge();
    return true;
}

std::vector<AppWindow> StageManager::Windows() const {
    std::vector<AppWindow> all = source_ ? source_() : apps::EnumAppWindows();
    // Only this screen's apps take part; windows on another monitor are left where they are.
    const RECT m = App::Get().MonitorRect();
    std::vector<AppWindow> out;
    for (auto& w : all) {
        if (!IsWindow(w.hwnd) || w.key.empty()) continue;
        if (!IsIconic(w.hwnd)) {
            RECT r = {}, on = {};
            GetWindowRect(w.hwnd, &r);
            if (!IntersectRect(&on, &r, &m)) continue;
        }
        out.push_back(std::move(w));
    }
    return out;
}

void StageManager::SetAside(const std::wstring& key, const std::vector<AppWindow>& wins) {
    if (key.empty()) return;
    for (const auto& w : wins) {
        if (w.key != key || !IsWindowVisible(w.hwnd) || IsIconic(w.hwnd) || IsHungAppWindow(w.hwnd)) continue;
        ShowWin(w.hwnd, SW_SHOWMINNOACTIVE);
        if (std::find(asleep_.begin(), asleep_.end(), w.hwnd) == asleep_.end()) asleep_.push_back(w.hwnd);
    }
}

void StageManager::SetOn(bool on) {
    if (on == on_) return;
    on_ = on;
    if (on) {
        const auto wins = Windows();
        order_.clear();
        for (const auto& w : wins)
            if (std::find(order_.begin(), order_.end(), w.key) == order_.end()) order_.push_back(w.key);
        // The app in front stays; the first visible one if the desktop has the focus.
        front_.clear();
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
        for (const auto& w : wins)
            if (w.hwnd == fg || w.hwnd == root) front_ = w.key;
        if (front_.empty())
            for (const auto& w : wins)
                if (!IsIconic(w.hwnd)) {
                    front_ = w.key;
                    break;
                }
        stage::Touch(order_, front_);
        for (const auto& k : order_)
            if (k != front_) SetAside(k, wins);
        SetSpring(kSpringIn, 0.0f);
        Rebuild();
    } else {
        HWND frontWin = nullptr;
        for (const auto& w : Windows())
            if (w.key == front_ && !IsIconic(w.hwnd)) {
                frontWin = w.hwnd;
                break;
            }
        for (HWND h : asleep_)
            if (IsWindow(h) && IsIconic(h)) ShowWin(h, SW_SHOWNOACTIVATE);
        asleep_.clear();
        order_.clear();
        front_.clear();
        ReleaseThumbs();
        cards_.clear();
        Show(false);
        if (edge_) ShowWindow(edge_, SW_HIDE);
        if (frontWin && !source_) apps::Activate(frontWin);
    }
}

void StageManager::ForegroundChanged(HWND h) {
    if (!on_ || blocked_ || !h) return;
    const auto wins = Windows();
    HWND root = GetAncestor(h, GA_ROOTOWNER);
    std::wstring key;
    for (const auto& w : wins)
        if (w.hwnd == h || w.hwnd == root) {
            key = w.key;
            break;
        }
    // The desktop, the Start menu or a window that isn't an app's: nothing moves.
    if (key.empty()) return;
    if (key != front_) {
        const std::wstring old = front_;
        front_ = key;
        stage::Touch(order_, key);
        // This app's windows come out of the strip together.
        for (auto it = asleep_.begin(); it != asleep_.end();) {
            bool mine = false;
            for (const auto& w : wins)
                if (w.hwnd == *it && w.key == key) mine = true;
            if (mine) {
                if (IsWindow(*it) && IsIconic(*it) && *it != h) ShowWin(*it, SW_SHOWNOACTIVATE);
                it = asleep_.erase(it);
            } else {
                ++it;
            }
        }
        SetAside(old, wins);
    }
    Rebuild();
}

void StageManager::Bring(const std::wstring& key) {
    const auto wins = Windows();
    HWND first = nullptr;
    for (const auto& w : wins)
        if (w.key == key) {
            first = w.hwnd;
            break;
        }
    if (!first) {
        Rebuild();
        return;
    }
    if (IsIconic(first)) ShowWin(first, SW_RESTORE);
    // The switch happens now; the focus change that follows finds it done.
    if (key != front_) {
        const std::wstring old = front_;
        front_ = key;
        stage::Touch(order_, key);
        for (auto it = asleep_.begin(); it != asleep_.end();) {
            bool mine = false;
            for (const auto& w : wins)
                if (w.hwnd == *it && w.key == key) mine = true;
            if (mine) {
                if (IsWindow(*it) && IsIconic(*it) && *it != first) ShowWin(*it, SW_SHOWNOACTIVATE);
                it = asleep_.erase(it);
            } else {
                ++it;
            }
        }
        SetAside(old, wins);
    }
    if (!source_) apps::Activate(first);
    Rebuild();
}

void StageManager::Rebuild() {
    const auto wins = Windows();
    // Apps that closed leave the list.
    order_.erase(std::remove_if(order_.begin(), order_.end(),
                                [&](const std::wstring& k) {
                                    return std::none_of(wins.begin(), wins.end(), [&](const AppWindow& w) { return w.key == k; });
                                }),
                 order_.end());
    std::vector<Card> next;
    for (const auto& k : order_) {
        if (k == front_) continue;
        if (next.size() >= kMaxCards) break;
        Card c;
        c.key = k;
        for (const auto& w : wins)
            if (w.key == k) {
                c.h = w.hwnd;
                break;
            }
        // Keep what the old card already had.
        for (auto& o : cards_)
            if (o.key == k && o.h == c.h) {
                c.name = o.name;
                c.iconPx = o.iconPx;
                c.icon = o.icon;
                c.iconGen = o.iconGen;
                c.thumb = o.thumb;
                c.src = o.src;
                o.thumb = nullptr;
            }
        if (c.name.empty()) {
            if (source_) {
                wchar_t t[128] = {};
                GetWindowTextW(c.h, t, 128);
                c.name = t;
            } else {
                c.name = apps::AppNameForWindow(c.h);
            }
        }
        if (c.iconPx.Empty()) {
            if (Dock* d = App::Get().DockPtr()) c.iconPx = d->IconForKey(k);
            if (c.iconPx.Empty()) {
                apps::LoadIcon(apps::IconSourceForEntry(k), 96, c.iconPx);
                if (!c.iconPx.Empty()) apps::RoundSquareCorners(c.iconPx);
            }
        }
        next.push_back(std::move(c));
    }
    ReleaseThumbs();
    cards_ = std::move(next);
    for (auto& c : cards_) {
        if (!c.thumb && FAILED(DwmRegisterThumbnail(hwnd_, c.h, &c.thumb))) c.thumb = nullptr;
        if (c.thumb) {
            SIZE s = {};
            if (SUCCEEDED(DwmQueryThumbnailSourceSize(c.thumb, &s))) c.src = s;
        }
        // A minimized window may report a tiny size; its normal size gives the shape.
        if (c.src.cx < 120 || c.src.cy < 80) {
            WINDOWPLACEMENT wp = {sizeof(wp)};
            if (GetWindowPlacement(c.h, &wp))
                c.src = SIZE{wp.rcNormalPosition.right - wp.rcNormalPosition.left, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top};
        }
        // Anything still odd (a title bar's shape) gets a usual window's.
        if (c.src.cx < 120 || c.src.cy < 80 || c.src.cx > c.src.cy * 3 || c.src.cy > c.src.cx * 3) c.src = SIZE{16, 10};
    }
    Place();
}

void StageManager::ReleaseThumbs() {
    for (auto& c : cards_)
        if (c.thumb) {
            DwmUnregisterThumbnail(c.thumb);
            c.thumb = nullptr;
        }
}

void StageManager::Place() {
    if (!on_ || cards_.empty()) {
        Show(false);
        if (edge_) ShowWindow(edge_, SW_HIDE);
        return;
    }
    const RECT m = App::Get().MonitorRect();
    const int top = m.top + App::Get().MenuBarHeight();
    int bottom = m.bottom;
    if (Dock* d = App::Get().DockPtr()) bottom -= d->ReservedHeight();
    UpdateScale();
    const int w = static_cast<int>(std::lround(kStripW * scale_));
    SetBounds(m.left, top, w, std::max(200, bottom - top));
    // Only the cards take clicks; the desktop around them stays usable.
    std::vector<RECT> hit;
    const float H = Dh();
    const float total = cards_.size() * (kBoxH + kGap) - kGap;
    float y = std::max(16.0f, (H - total) / 2);
    for (size_t i = 0; i < cards_.size(); ++i) {
        hit.push_back(RECT{0, static_cast<LONG>((y - 10) * scale_), w, static_cast<LONG>((y + kBoxH + 16) * scale_)});
        y += kBoxH + kGap;
    }
    UseGlassRegion(hit);
    if (!Visible()) Show(true, false);
    if (!raised_) SinkToDesktop();
    if (edge_) {
        SetWindowPos(edge_, HWND_TOPMOST, m.left, top + 40, 2, std::max(40, bottom - top - 80), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    Repaint();
}

void StageManager::SinkToDesktop() {
    raised_ = false;
    HWND desk = DesktopLayer();
    SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!desk) {
        SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    // Just above the desktop's icons: every app window covers it.
    HWND above = GetWindow(desk, GW_HWNDPREV);
    if (above == hwnd_) return;
    SetWindowPos(hwnd_, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void StageManager::Raise() {
    if (!on_ || cards_.empty() || raised_) return;
    raised_ = true;
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Repaint();
}

void StageManager::OnMouseLeave() {
    if (raised_) SinkToDesktop();
}

void StageManager::CreateEdge() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = EdgeProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"MacClone.StageEdge";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        reg = true;
    }
    edge_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"MacClone.StageEdge", L"", WS_POPUP, 0, 0,
                            2, 2, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!edge_) return;
    SetWindowLongPtrW(edge_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetLayeredWindowAttributes(edge_, 0, 1, LWA_ALPHA); // practically invisible, still gets the mouse
}

// The left edge of the screen: resting the pointer there a moment brings the strip forward.
LRESULT CALLBACK StageManager::EdgeProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<StageManager*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_MOUSEMOVE:
        if (!GetPropW(h, L"armed")) {
            SetPropW(h, L"armed", reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            SetTimer(h, kEdgeTimer, 160, nullptr);
        }
        return 0;
    case WM_MOUSELEAVE:
        KillTimer(h, kEdgeTimer);
        RemovePropW(h, L"armed");
        return 0;
    case WM_TIMER: {
        KillTimer(h, kEdgeTimer);
        POINT p;
        RECT r;
        GetCursorPos(&p);
        GetWindowRect(h, &r);
        InflateRect(&r, 3, 3);
        if (PtInRect(&r, p) && self) self->Raise();
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DESTROY:
        RemovePropW(h, L"armed");
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

void StageManager::DropCaches() {
    cache_ = glass::Cache();
    for (auto& c : cards_) c.icon.Reset();
}

void StageManager::OnClick(int id) {
    const int i = id - kCard0;
    if (i < 0 || i >= static_cast<int>(cards_.size())) return;
    const std::wstring key = cards_[i].key;
    if (raised_) SinkToDesktop();
    Bring(key);
}

void StageManager::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const bool reduce = App::Get().Cfg().reduceMotion;
    const float p = mc::Clamp(Spring(kSpringIn, 1.0f, reduce ? 40.0f : 14.0f, 0.85f), 0, 1.05f);
    const float H = Dh();
    const float total = cards_.size() * (kBoxH + kGap) - kGap;
    float y = std::max(16.0f, (H - total) / 2);
    for (size_t i = 0; i < cards_.size(); ++i, y += kBoxH + kGap) {
        Card& c = cards_[i];
        const int id = kCard0 + static_cast<int>(i);
        // The window's shape, as large as fits the box.
        const float aw = static_cast<float>(c.src.cx), ah = static_cast<float>(c.src.cy);
        const float k = std::min(kBoxW / aw, kBoxH / ah);
        const float w = aw * k, h = ah * k;
        // Cards slide in from the edge, one after another.
        const float lag = mc::Clamp(p * 1.4f - i * 0.08f, 0, 1);
        const float x0 = 22 - (1 - lag) * 60;
        D2D1_RECT_F r = D2D1::RectF(x0, y + (kBoxH - h) / 2, x0 + w, y + (kBoxH - h) / 2 + h);
        const bool hot = HitArea(id, D2D1::RectF(0, y - 10, Dw(), y + kBoxH + 16));
        const float hov = Anim(1000 + static_cast<int>(i), hot ? 1.0f : 0.0f, 18.0f);
        r = Inset(r, -6 * hov, -4 * hov);
        // A soft shadow under each picture.
        FillRR(dc, Inset(D2D1::RectF(r.left, r.top + 3, r.right, r.bottom + 4), -2, -2), 9, Rgba(0, 0, 0, 0.18f * lag));
        if (!c.thumb) {
            DrawGlass(dc, cache_, r, 8, false, 0.05f);
            StrokeRR(dc, r, 8, Rgba(255, 255, 255, 0.25f * lag));
        }
        if (c.thumb) {
            DWM_THUMBNAIL_PROPERTIES tp = {};
            tp.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            tp.fVisible = TRUE;
            tp.opacity = static_cast<BYTE>(255 * lag);
            tp.fSourceClientAreaOnly = FALSE;
            tp.rcDestination = RECT{static_cast<LONG>(std::lround(r.left * scale_)), static_cast<LONG>(std::lround(r.top * scale_)),
                                    static_cast<LONG>(std::lround(r.right * scale_)), static_cast<LONG>(std::lround(r.bottom * scale_))};
            DwmUpdateThumbnailProperties(c.thumb, &tp);
        }
        // The app's icon: in the corner of a picture, or in the middle of a card.
        if (!c.iconPx.Empty()) {
            if (!c.icon || c.iconGen != Gfx::Get().Generation()) {
                c.icon = Gfx::Get().MakeBitmap(c.iconPx);
                c.iconGen = Gfx::Get().Generation();
            }
            const float isz = c.thumb ? 30.0f : std::min(46.0f, (r.bottom - r.top) * 0.55f);
            const D2D1_RECT_F ir = c.thumb ? D2D1::RectF(r.left - 8, r.bottom - isz + 8, r.left - 8 + isz, r.bottom + 8)
                                           : D2D1::RectF((r.left + r.right - isz) / 2, (r.top + r.bottom - isz) / 2 - 6,
                                                         (r.left + r.right + isz) / 2, (r.top + r.bottom + isz) / 2 - 6);
            if (c.icon) dc->DrawBitmap(c.icon.Get(), ir, lag, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        // The app's name under the card while the pointer is on it (always on a card with no picture).
        const float na = c.thumb ? hov : std::max(hov, 0.85f);
        if (!c.name.empty() && na > 0.01f) {
            const D2D1_RECT_F nr = c.thumb ? D2D1::RectF(r.left + 26, r.bottom + 2, r.right + 30, r.bottom + 18)
                                           : D2D1::RectF(r.left + 4, r.bottom - 22, r.right - 4, r.bottom - 6);
            Text(dc, c.name, nr, 11.5f, Alpha(c.thumb ? th.text : th.text, na * lag), c.thumb ? kLeft : kCenter,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }
    }
}

LRESULT StageManager::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return ImmSurface::HandleMore(m, w, l);
}
