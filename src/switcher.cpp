#include "switcher.h"
#include "app.h"
#include "apps.h"
#include "dock.h"
#include "quicklook.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

using namespace ui;

namespace switcher {
namespace {
std::atomic<HWND> g_target{nullptr};   // the app switcher
std::atomic<HWND> g_qlTarget{nullptr}; // Quick Look
std::atomic<bool> g_qlOpen{false};
std::atomic<bool> g_blocked{false};
std::thread g_thread;
std::atomic<DWORD> g_threadId{0};
bool g_active = false;  // hook thread only
bool g_altDown = false; // hook thread only: Alt as the keys said (some systems leave LLKHF_ALTDOWN off)
bool g_spaceHeld = false; // hook thread only: a Space that Quick Look took

bool IsAlt(DWORD vk) { return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU; }

LRESULT CALLBACK Proc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(l);
        HWND target = g_target.load();
        HWND ql = g_qlTarget.load();
        if (!(k->flags & LLKHF_INJECTED) && ql && !g_active && !IsAlt(k->vkCode)) {
            const bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            const bool open = g_qlOpen.load();
            const bool mods = g_altDown || (GetAsyncKeyState(VK_CONTROL) & 0x8000) || (GetAsyncKeyState(VK_SHIFT) & 0x8000) ||
                              (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000);
            // Only a plain Space in Explorer's file list is looked at (and only then is the focus checked).
            const bool explorer = !open && k->vkCode == VK_SPACE && down && !mods && !g_spaceHeld && !IsHungAppWindow(ql) &&
                                  ql::ExplorerFocused(GetForegroundWindow());
            switch (QuickLookKey(g_spaceHeld, open, k->vkCode, down, mods, explorer)) {
            case QlAction::Toggle: PostMessageW(ql, kMsgQuickLook, 0, 0); return 1;
            case QlAction::Close: PostMessageW(ql, kMsgQuickLookClose, 0, 0); return 1;
            case QlAction::Nav: PostMessageW(ql, kMsgQuickLookNav, 0, 0); break; // Explorer moves its selection as usual
            case QlAction::Swallow: return 1;
            case QlAction::Pass: break;
            }
        }
        if (!(k->flags & LLKHF_INJECTED) && target) {
            const bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            if (IsAlt(k->vkCode)) g_altDown = down;
            const bool starting = !g_active && k->vkCode == VK_TAB && down;
            // In a game, or while MacClone isn't answering, Windows' own Alt+Tab takes over.
            if (starting && (g_blocked.load() || IsHungAppWindow(target))) return CallNextHookEx(nullptr, code, w, l);
            const bool wasActive = g_active;
            const Action a = KeyAction(g_active, k->vkCode, down, (k->flags & LLKHF_ALTDOWN) != 0 || g_altDown, (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0,
                                       (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
            if (!wasActive && g_active) {
                // A harmless key between Alt down and up, so the app in front doesn't take the
                // lone Alt as "open my menu".
                INPUT in[2] = {};
                in[0].type = in[1].type = INPUT_KEYBOARD;
                in[0].ki.wVk = in[1].ki.wVk = 0xE8; // unassigned
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, in, sizeof(INPUT));
            }
            switch (a) {
            case Action::Next: PostMessageW(target, kMsgNext, 0, 0); return 1;
            case Action::Back: PostMessageW(target, kMsgNext, 1, 0); return 1;
            case Action::Commit: PostMessageW(target, kMsgCommit, 0, 0); break; // Alt up still reaches the app
            case Action::Cancel: PostMessageW(target, kMsgCancel, 0, 0); return 1;
            case Action::Swallow: return 1;
            case Action::Pass: break;
            }
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
} // namespace

Action KeyAction(bool& active, DWORD vk, bool down, bool alt, bool shift, bool ctrl) {
    if (!active) {
        if (vk == VK_TAB && down && alt && !ctrl) {
            active = true;
            return shift ? Action::Back : Action::Next;
        }
        return Action::Pass;
    }
    if (IsAlt(vk) && !down) {
        active = false;
        return Action::Commit;
    }
    if (vk == VK_TAB) return down ? (shift ? Action::Back : Action::Next) : Action::Swallow;
    if (vk == VK_RIGHT || vk == VK_DOWN) return down ? Action::Next : Action::Swallow;
    if (vk == VK_LEFT || vk == VK_UP) return down ? Action::Back : Action::Swallow;
    if (vk == VK_ESCAPE) {
        if (down) {
            active = false;
            return Action::Cancel;
        }
        return Action::Swallow;
    }
    return Action::Pass;
}

QlAction QuickLookKey(bool& spaceHeld, bool open, DWORD vk, bool down, bool mods, bool explorer) {
    if (vk == VK_SPACE) {
        if (!down) {
            if (!spaceHeld) return QlAction::Pass;
            spaceHeld = false;
            return QlAction::Swallow;
        }
        if (spaceHeld) return QlAction::Swallow; // the key repeating while held
        if (!mods && (open || explorer)) {
            spaceHeld = true;
            return QlAction::Toggle;
        }
        return QlAction::Pass;
    }
    if (!open || !down) return QlAction::Pass;
    if (vk == VK_ESCAPE) return QlAction::Close;
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT)
        return QlAction::Nav;
    return QlAction::Pass;
}

namespace {
bool StartThread() {
    if (g_thread.joinable()) return true;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> ok{false};
    g_thread = std::thread([ready, &ok] {
        g_threadId = GetCurrentThreadId();
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // make the queue before anyone posts to it
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, Proc, GetModuleHandleW(nullptr), 0);
        ok = hook != nullptr;
        SetEvent(ready);
        if (!hook) return;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        }
        UnhookWindowsHookEx(hook);
        g_active = false;
    });
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
    if (!ok) {
        g_thread.join();
        mc::Log(L"Keyboard hook refused; Windows' Alt+Tab and Space stay as they are");
        return false;
    }
    return true;
}

void StopThread() {
    if (!g_thread.joinable()) return;
    PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    g_thread.join();
}

// One hook serves both; it runs while either wants it.
bool Update() {
    if (!g_target.load() && !g_qlTarget.load()) {
        StopThread();
        return true;
    }
    return StartThread();
}
} // namespace

bool Install(HWND target) {
    g_target = target;
    if (Update()) return true;
    g_target = nullptr;
    return false;
}

void Uninstall() {
    g_target = nullptr;
    Update();
}

bool SetQuickLookTarget(HWND target) {
    g_qlTarget = target;
    if (!target) g_qlOpen = false;
    if (Update()) return true;
    g_qlTarget = nullptr;
    return false;
}

void SetQuickLookOpen(bool open) { g_qlOpen = open; }

bool Installed() { return g_thread.joinable(); }
void SetBlocked(bool blocked) { g_blocked = blocked; }
} // namespace switcher

// ---- the panel ---------------------------------------------------------------------------------

namespace {
const float kPad = 14, kM = 34, kNameH = 26;
const UINT_PTR kTimerReveal = 1;
const UINT kRevealMs = 130;
} // namespace

AppSwitcher::~AppSwitcher() { switcher::Uninstall(); }

bool AppSwitcher::Create() {
    if (!CreateWindowFor(L"MacClone.Switcher", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                         L"MacClone App Switcher"))
        return false;
    return switcher::Install(hwnd_);
}

const IconPixels& AppSwitcher::IconFor(const std::wstring& key) {
    auto it = icons_.find(key);
    if (it != icons_.end()) return it->second;
    if (icons_.size() > 48) icons_.clear();
    IconPixels px;
    if (Dock* d = App::Get().DockPtr()) px = d->IconForKey(key);
    if (px.Empty() && !key.empty()) {
        apps::LoadIcon(apps::IconSourceForEntry(key), 96, px);
        if (!px.Empty()) apps::RoundSquareCorners(px);
    }
    return icons_[key] = std::move(px);
}

void AppSwitcher::Begin(const std::vector<Entry>* only, bool back) {
    apps_.clear();
    if (only) {
        for (const auto& e : *only) apps_.push_back(App_{e});
    } else {
        // Windows come front to back, so the first window of each app gives the order apps were used in.
        for (const auto& w : apps::EnumAppWindows()) {
            if (std::any_of(apps_.begin(), apps_.end(), [&](const App_& a) { return a.e.key == w.key; })) continue;
            Entry e;
            e.h = w.hwnd;
            e.key = w.key;
            e.name = apps::AppNameForWindow(w.hwnd);
            apps_.push_back(App_{e});
            if (apps_.size() >= 24) break;
        }
    }
    if (apps_.empty()) {
        active_ = false;
        return;
    }
    active_ = true;
    shown_ = false;
    const int n = static_cast<int>(apps_.size());
    sel_ = back ? n - 1 : (n > 1 ? 1 : 0);
    if (!only) SetTimer(hwnd_, kTimerReveal, kRevealMs, nullptr);
}

void AppSwitcher::Step(bool back) {
    if (!active_) {
        Begin(nullptr, back);
        return;
    }
    const int n = static_cast<int>(apps_.size());
    sel_ = (sel_ + (back ? n - 1 : 1)) % n;
    if (!shown_) Reveal(); // a second Tab means they're looking for one
    Repaint();
}

void AppSwitcher::Reveal() {
    KillTimer(hwnd_, kTimerReveal);
    if (!active_ || shown_) return;
    shown_ = true;
    GetCursorPos(&revealAt_);
    pointerMoved_ = false;
    scale_ = App::Get().MonitorScale();
    const RECT mon = App::Get().MonitorRect();
    const float monW = (mon.right - mon.left) / scale_;
    const int n = static_cast<int>(apps_.size());
    // Big icons, smaller when many apps are open, so the row always fits the screen.
    icon_ = 88;
    cell_ = icon_ + 24;
    const float maxW = monW - 120;
    if (n * cell_ + 2 * kPad > maxW) {
        cell_ = std::max(48.0f, (maxW - 2 * kPad) / n);
        icon_ = cell_ - 18;
    }
    const float pw = n * cell_ + 2 * kPad, ph = cell_ + kNameH + 2 * kPad - 6;
    const int w = static_cast<int>(std::ceil((pw + 2 * kM) * scale_)), h = static_cast<int>(std::ceil((ph + 2 * kM) * scale_));
    const int x = mon.left + ((mon.right - mon.left) - w) / 2, y = mon.top + ((mon.bottom - mon.top) - h) / 2;
    SetBounds(x, y, w, h);
    UpdateScale();
    UseGlassRegion();
    Show(true, false);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateOpen(reduce ? 1.0f : 0.94f, w / 2.0f, h / 2.0f, reduce ? 0.12f : 0.2f);
    Repaint();
}

HWND AppSwitcher::Choice() const { return active_ && sel_ >= 0 && sel_ < static_cast<int>(apps_.size()) ? apps_[sel_].e.h : nullptr; }

void AppSwitcher::End(bool activate) {
    KillTimer(hwnd_, kTimerReveal);
    HWND h = activate ? Choice() : nullptr;
    active_ = false;
    if (shown_) {
        shown_ = false;
        Show(false); // at once: the app they picked comes up in its place
    }
    if (h && IsWindow(h)) apps::Activate(h);
}

void AppSwitcher::OnClick(int id) {
    if (id >= kCell0 && id < kCell0 + static_cast<int>(apps_.size())) {
        sel_ = id - kCell0;
        End(true);
    }
}

void AppSwitcher::OnHover(int id) {
    if (!pointerMoved_) {
        POINT p = {};
        GetCursorPos(&p);
        if (std::abs(p.x - revealAt_.x) + std::abs(p.y - revealAt_.y) < 4) return;
        pointerMoved_ = true;
    }
    if (id >= kCell0 && id < kCell0 + static_cast<int>(apps_.size()) && sel_ != id - kCell0) {
        sel_ = id - kCell0;
        Repaint();
    }
}

void AppSwitcher::DropCaches() {
    cache_ = glass::Cache();
    for (auto& a : apps_) a.bmp.Reset();
}

void AppSwitcher::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const int n = static_cast<int>(apps_.size());
    const float pw = n * cell_ + 2 * kPad, ph = cell_ + kNameH + 2 * kPad - 6;
    const D2D1_RECT_F panel = D2D1::RectF(kM, kM, kM + pw, kM + ph);
    DrawGlass(dc, cache_, panel, 22, true, 0.06f);
    for (int i = 0; i < n; ++i) {
        App_& a = apps_[i];
        const D2D1_RECT_F cell = D2D1::RectF(panel.left + kPad + i * cell_, panel.top + kPad, panel.left + kPad + (i + 1) * cell_,
                                             panel.top + kPad + cell_);
        HitArea(kCell0 + i, cell);
        const float s = Anim(2000 + i, i == sel_ ? 1.0f : 0.0f, 30.0f);
        if (s > 0.01f) FillRR(dc, Inset(cell, 3, 3), 16, Alpha(th.dark ? Rgba(255, 255, 255) : Rgba(0, 0, 0), (th.dark ? 0.2f : 0.1f) * s));
        const IconPixels& px = IconFor(a.e.key);
        if (!a.bmp || a.gen != Gfx::Get().Generation()) {
            a.bmp = px.Empty() ? nullptr : Gfx::Get().MakeBitmap(px);
            a.gen = Gfx::Get().Generation();
        }
        const float cx = (cell.left + cell.right) / 2, cy = (cell.top + cell.bottom) / 2;
        const D2D1_RECT_F ir = D2D1::RectF(cx - icon_ / 2, cy - icon_ / 2, cx + icon_ / 2, cy + icon_ / 2);
        if (a.bmp) {
            dc->DrawBitmap(a.bmp.Get(), ir, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        } else {
            // No icon: the app's initial on a tile.
            FillRR(dc, ir, icon_ * 0.22f, Alpha(th.accent, 0.9f));
            Text(dc, a.e.name.empty() ? L"?" : a.e.name.substr(0, 1), ir, icon_ * 0.42f, Rgba(255, 255, 255), kCenter,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }
    }
    if (sel_ >= 0 && sel_ < n) {
        const float cx = panel.left + kPad + (sel_ + 0.5f) * cell_;
        const std::wstring& name = apps_[sel_].e.name;
        const float w = std::min(pw - 16, Measure(name, 13.0f, DWRITE_FONT_WEIGHT_MEDIUM).width + 8);
        const float l = std::clamp(cx - w / 2, panel.left + 8, panel.right - 8 - w);
        Text(dc, name, D2D1::RectF(l, panel.top + kPad + cell_ + 2, l + w, panel.bottom - 6), 13.0f, th.text, kCenter, DWRITE_FONT_WEIGHT_MEDIUM);
    }
}

LRESULT AppSwitcher::HandleMore(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case switcher::kMsgNext: Step(w != 0); return 0;
    case switcher::kMsgCommit:
        if (active_) End(true);
        return 0;
    case switcher::kMsgCancel:
        if (active_) End(false);
        return 0;
    case WM_TIMER:
        if (w == kTimerReveal) {
            Reveal();
            return 0;
        }
        break;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    }
    return ImmSurface::HandleMore(m, w, l);
}
