#include "menu.h"

using namespace ui;

namespace {
const float kPad = 5.0f;
const float kRowH = 22.0f;
const float kSepH = 9.0f;
const float kHeaderH = 20.0f;
const float kCheckCol = 22.0f; // check mark column
} // namespace

bool MenuPopup::Create(bool child) {
    child_ = child;
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    if (child) ex |= WS_EX_NOACTIVATE;
    if (!CreateWindowFor(L"MacClone.Menu", ex, WS_POPUP, nullptr, L"MacClone Menu")) return false;
    SetCloseOnDeactivate(!child);
    return true;
}

void MenuPopup::Layout() {
    rects_.clear();
    float y = kMargin + kPad;
    float maxText = 0, maxShort = 0;
    bool anySub = false;
    for (const auto& it : items_) {
        if (it.separator) continue;
        maxText = std::max(maxText, Measure(it.text, it.header ? 11.5f : 13.0f, DWRITE_FONT_WEIGHT_NORMAL).width);
        if (!it.shortcut.empty()) maxShort = std::max(maxShort, Measure(it.shortcut, 13.0f).width);
        if (!it.sub.empty()) anySub = true;
    }
    width_ = std::max(width_, std::min(460.0f, kCheckCol + maxText + (maxShort > 0 ? maxShort + 28 : 0) + (anySub ? 22 : 0) + 22));
    for (const auto& it : items_) {
        const float h = it.separator ? kSepH : it.header ? kHeaderH : kRowH;
        rects_.push_back(D2D1::RectF(kMargin + kPad, y, kMargin + width_ - kPad, y + h));
        y += h;
    }
    height_ = y + kPad - kMargin;
}

void MenuPopup::Open(std::vector<MenuItem> items, POINT at, bool up, float minWidth) {
    if (sub_) sub_->Close();
    items_ = std::move(items);
    width_ = std::max(180.0f, minWidth);
    keySel_ = -1;
    subOf_ = -1;
    // Size for the monitor under the point.
    HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static auto getDpi = reinterpret_cast<GetDpiForMonitorFn>(
        reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor")));
    if (getDpi) getDpi(mon, 0, &dx, &dy);
    scale_ = dx / 96.0f;
    Layout();
    const int w = static_cast<int>((width_ + 2 * kMargin) * scale_), h = static_cast<int>((height_ + 2 * kMargin) * scale_);
    const int m = static_cast<int>(kMargin * scale_);
    // The panel's top-left corner sits exactly on the anchor (the bar item's bottom-left).
    int x = at.x - m;
    int y = up ? at.y - h + m : at.y - m;
    // Keep it on the monitor. The whole monitor, not the work area: space that Windows still
    // keeps for a hidden taskbar or another bar would push the menu away from our menu bar.
    const RECT& r = mi.rcMonitor;
    x = std::max(static_cast<int>(r.left) - m, std::min(x, static_cast<int>(r.right) - w + m));
    y = std::max(static_cast<int>(r.top) - m, std::min(y, static_cast<int>(r.bottom) - h + m));
    SetBounds(x, y, w, h);
    UpdateScale();
    RECT hit = {m, m, w - m, h - m};
    SetHitRects({hit}); // until the first frame; then the rounded panel and its shadow
    UseGlassRegion();
    openedAt_ = mc::Now();
    Show(true, !child_);
    // Grow out of the point it hangs from, like a Mac menu.
    const float ox = static_cast<float>(std::clamp(static_cast<int>(at.x - x), m, w - m));
    AnimateOpen(0.94f, ox, up ? static_cast<float>(h - m) : static_cast<float>(m), 0.18f, 0.0f);
    Repaint();
}

void MenuPopup::Update(std::vector<MenuItem> items) {
    if (!IsOpen() || items.size() != items_.size()) return;
    const float w = width_;
    items_ = std::move(items);
    Layout();
    width_ = w;
    Repaint();
}

void MenuPopup::Close() {
    if (sub_ && sub_->Visible()) sub_->Close();
    if (Visible() && !Closing()) AnimateClose(0.97f, 0.12f);
}

void MenuPopup::OnHidden() {
    items_.clear();
    if (onClosed) onClosed();
}

void MenuPopup::OnDeactivated() {
    // A click on our own submenu keeps the menu open (it never takes focus).
    Close();
}

LRESULT MenuPopup::HandleMore(UINT m, WPARAM w, LPARAM l) { return Surface::Handle(m, w, l); }

void MenuPopup::DrawUI(ID2D1DeviceContext* dc) {
    const auto& th = Th();
    const D2D1_RECT_F panel = D2D1::RectF(kMargin, kMargin, kMargin + width_, kMargin + height_);
    DrawGlass(dc, cache_, panel, 10.0f, true, 0.18f);
    for (size_t i = 0; i < items_.size() && i < rects_.size(); ++i) {
        const auto& it = items_[i];
        const D2D1_RECT_F r = rects_[i];
        if (it.separator) {
            const float y = std::round((r.top + r.bottom) / 2);
            dc->FillRectangle(D2D1::RectF(r.left + 8, y - 0.5f, r.right - 8, y + 0.5f), Gfx::Get().Brush(th.separator));
            continue;
        }
        if (it.header) {
            Text(dc, it.text, D2D1::RectF(r.left + 9, r.top + 2, r.right - 8, r.bottom), 11.5f, th.text3, ui::kLeft,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD);
            continue;
        }
        const int id = static_cast<int>(i);
        bool hot = false;
        if (!it.disabled) hot = HitArea(id, r) || keySel_ == id || subOf_ == id;
        const float a = Anim(id + 50000, hot ? 1.0f : 0.0f, 40.0f);
        if (a > 0.01f) FillRR(dc, r, 5.0f, Alpha(th.accent, a));
        D2D1_COLOR_F tc = it.disabled ? (it.info ? th.text : th.text3) : th.text;
        if (hot) tc = th.onAccent;
        if (it.checked) GCheck(dc, D2D1::RectF(r.left + 5, r.top + 5, r.left + 17, r.top + 17), tc);
        Text(dc, it.text, D2D1::RectF(r.left + kCheckCol, r.top, r.right - 10, r.bottom), 13.0f, tc);
        if (!it.shortcut.empty())
            Text(dc, it.shortcut, D2D1::RectF(r.left, r.top, r.right - 10, r.bottom), 13.0f, hot ? th.onAccent : th.text3, ui::kRight);
        if (!it.sub.empty())
            GChevron(dc, D2D1::RectF(r.right - 18, r.top + 5, r.right - 6, r.top + 17), hot ? th.onAccent : th.text2, 0);
    }
}

void MenuPopup::OpenSub(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size()) || items_[index].sub.empty()) {
        if (sub_ && sub_->Visible()) sub_->Close();
        subOf_ = -1;
        return;
    }
    if (subOf_ == index && sub_ && sub_->IsOpen()) return;
    if (!sub_) {
        sub_ = std::make_unique<MenuPopup>();
        if (!sub_->Create(true)) {
            sub_.reset();
            return;
        }
        sub_->parent_ = this;
    }
    subOf_ = index;
    const D2D1_RECT_F r = rects_[index];
    POINT p = ToScreen(r.right + kPad, r.top - kPad);
    sub_->Open(items_[index].sub, p, false);
}

void MenuPopup::OnHover(int id) {
    if (id >= 0) {
        keySel_ = -1;
        if (id < static_cast<int>(items_.size())) {
            if (!items_[id].sub.empty()) OpenSub(id);
            else if (subOf_ >= 0) OpenSub(-1);
        }
    }
}

void MenuPopup::Invoke(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return;
    const MenuItem& it = items_[index];
    if (it.disabled || it.separator || it.header) return;
    if (!it.sub.empty()) {
        OpenSub(index);
        return;
    }
    std::function<void()> action = it.action;
    MenuPopup* root = this;
    while (root->parent_) root = root->parent_;
    root->Close();
    if (action) action();
}

void MenuPopup::OnClick(int id) {
    if (mc::Now() - openedAt_ < 0.12) return; // the release of the click that opened the menu
    Invoke(id);
}

bool MenuPopup::OnKey(WPARAM vk) {
    MenuPopup* target = (sub_ && sub_->IsOpen()) ? sub_.get() : this;
    auto step = [&](MenuPopup* m, int dir) {
        const int n = static_cast<int>(m->items_.size());
        int i = m->keySel_;
        for (int k = 0; k < n; ++k) {
            i = (i + dir + n) % n;
            const auto& it = m->items_[i];
            if (!it.separator && !it.header && !it.disabled) break;
        }
        m->keySel_ = i;
        m->Repaint();
    };
    switch (vk) {
    case VK_ESCAPE:
        if (target != this) {
            sub_->Close();
            subOf_ = -1;
        } else {
            Close();
        }
        return true;
    case VK_DOWN:
        step(target, 1);
        return true;
    case VK_UP:
        step(target, -1);
        return true;
    case VK_RIGHT:
        if (target == this && keySel_ >= 0 && !items_[keySel_].sub.empty()) {
            OpenSub(keySel_);
            if (sub_) step(sub_.get(), 1);
        } else if (onSwitch) {
            onSwitch(1);
        }
        return true;
    case VK_LEFT:
        if (target != this) {
            sub_->Close();
            subOf_ = -1;
        } else if (onSwitch) {
            onSwitch(-1);
        }
        return true;
    case VK_RETURN:
    case VK_SPACE:
        target->Invoke(target->keySel_);
        return true;
    }
    return false;
}
