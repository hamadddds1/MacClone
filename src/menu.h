// MacClone's own drop-down and right-click menus, drawn on glass (no Windows menus).
#pragma once
#include "imm.h"

#include <functional>
#include <memory>

struct MenuItem {
    std::wstring text;
    std::wstring shortcut;
    bool separator = false;
    bool disabled = false;
    bool checked = false;
    bool header = false;          // a small gray title line
    bool info = false;            // with disabled: a line to read, not to pick, in normal text
    std::function<void()> action;
    std::vector<MenuItem> sub;    // one level of submenu

    static MenuItem Sep() {
        MenuItem m;
        m.separator = true;
        return m;
    }
    static MenuItem Header(const std::wstring& t) {
        MenuItem m;
        m.text = t;
        m.header = true;
        m.disabled = true;
        return m;
    }
    static MenuItem Act(const std::wstring& t, std::function<void()> a, const std::wstring& sc = L"") {
        MenuItem m;
        m.text = t;
        m.action = std::move(a);
        m.shortcut = sc;
        return m;
    }
};

class MenuPopup : public ImmSurface {
public:
    bool Create(bool child = false);
    // Opens at a screen point (pixels). up: the menu grows upward from the point (dock menus).
    void Open(std::vector<MenuItem> items, POINT at, bool up = false, float minWidth = 0);
    void Close();
    // Replaces the items of an open menu in place (same size and place), e.g. a live battery level.
    void Update(std::vector<MenuItem> items);
    bool IsOpen() const { return Visible() && !Closing(); }
    // The menu panel on screen (pixels), without the room kept around it for the shadow.
    RECT PanelRect() const {
        const int m = static_cast<int>(kMargin * scale_);
        RECT r = ScreenRect();
        return RECT{r.left + m, r.top + m, r.right - m, r.bottom - m};
    }
    static constexpr float kMargin = 22;
    // Called when the menu closes (for the menu bar to clear its highlight).
    std::function<void()> onClosed;
    // Menu bar hook: while open, moving onto another menu title switches menus.
    std::function<bool(POINT)> onHoverOutside;
    // Keyboard left/right inside a menu bar menu.
    std::function<void(int dir)> onSwitch;

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnHover(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnDeactivated() override;
    void OnHidden() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void Layout();
    void Invoke(int index);
    void OpenSub(int index);

    std::vector<MenuItem> items_;
    std::vector<D2D1_RECT_F> rects_;
    float width_ = 200, height_ = 100;
    int keySel_ = -1;
    int subOf_ = -1;
    bool child_ = false;
    MenuPopup* parent_ = nullptr;
    std::unique_ptr<MenuPopup> sub_;
    glass::Cache cache_;
    double openedAt_ = 0;
};
