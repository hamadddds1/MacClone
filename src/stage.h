// Stage Manager: one app at a time in the middle of the screen, the apps used just before it as
// small live pictures in a strip on the left. A click on a picture brings that app back and sends
// the one in front to the strip. The other apps' windows are minimized, never closed, and come
// back when Stage Manager is turned off. The strip sits just above the desktop, so a window that
// covers it hides it; touching the left edge of the screen brings it forward.
#pragma once
#include "apps.h"
#include "imm.h"

#include <dwmapi.h>
#include <functional>

namespace stage {
// Moves `key` to the front of the recent-apps list.
void Touch(std::vector<std::wstring>& order, const std::wstring& key);
} // namespace stage

class StageManager : public ImmSurface {
public:
    ~StageManager() override;
    bool Create();
    // Turning it on tidies: every other app's windows on this screen go to the strip.
    // Turning it off brings back every window it sent there.
    void SetOn(bool on);
    bool On() const { return on_; }
    void ForegroundChanged(HWND h);
    void SetBlocked(bool b) { blocked_ = b; }

    // Self-test: work from this list of windows instead of every app's.
    void SetSourceForTest(std::function<std::vector<AppWindow>()> f) { source_ = std::move(f); }
    int CardsForTest() const { return static_cast<int>(cards_.size()); }
    std::wstring CardKeyForTest(int i) const { return i >= 0 && i < static_cast<int>(cards_.size()) ? cards_[i].key : L""; }
    void ClickForTest(int i) { OnClick(kCard0 + i); }
    std::wstring FrontForTest() const { return front_; }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnMouseLeave() override;
    void DropCaches() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum : int { kCard0 = 100 };
    struct Card {
        std::wstring key, name;
        HWND h = nullptr;
        HTHUMBNAIL thumb = nullptr;
        SIZE src = {};
        IconPixels iconPx;
        ComPtr<ID2D1Bitmap1> icon;
        uint64_t iconGen = 0;
    };
    std::vector<AppWindow> Windows() const;
    void SetAside(const std::wstring& key, const std::vector<AppWindow>& wins);
    void Bring(const std::wstring& key);
    void Rebuild();
    void ReleaseThumbs();
    void Place();
    void SinkToDesktop();
    void Raise();
    void CreateEdge();
    static LRESULT CALLBACK EdgeProc(HWND h, UINT m, WPARAM w, LPARAM l);

    bool on_ = false, blocked_ = false, raised_ = false;
    std::wstring front_;
    std::vector<std::wstring> order_; // recent apps, the one in front first
    std::vector<HWND> asleep_;        // windows this sent to the strip
    std::vector<Card> cards_;
    std::function<std::vector<AppWindow>()> source_;
    HWND edge_ = nullptr;
    glass::Cache cache_;
};
