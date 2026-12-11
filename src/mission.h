// Mission Control: every open window on MacClone's screen, side by side, as live pictures (the
// same DWM thumbnails Alt+Tab uses), over the blurred desktop. The windows glide from where they
// are into a grid and back; a click brings one to the front. Ctrl+Alt+Up (or F3, or a hot corner)
// opens it. Nothing is loaded into other apps and no window is moved: only pictures move.
#pragma once
#include "imm.h"

#include <dwmapi.h>

// Places items of the given sizes in `area` (DIPs), a few to a row, each as large as fits but
// never larger than it is, rows centred. Returns one rectangle per item, in order.
std::vector<D2D1_RECT_F> MissionGrid(const std::vector<D2D1_SIZE_F>& sizes, const D2D1_RECT_F& area, float gap, float labelH);

class MissionControl : public ImmSurface {
public:
    bool Create();
    void Toggle();
    void Open(const std::vector<HWND>* only = nullptr);
    // Glides the windows back; `front` comes to the front as they land.
    void Close(HWND front = nullptr);
    bool IsOpen() const { return open_; }

    // Self-test: open with these windows, what is shown, and a click on window i.
    void OpenForTest(const std::vector<HWND>& wins) { Open(&wins); }
    int CountForTest() const { return static_cast<int>(wins_.size()); }
    void ClickForTest(int i) { OnClick(kWin0 + i); }
    HWND ChosenForTest() const { return front_; }
    void FinishForTest() { Finish(); }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnDeactivated() override {
        if (open_) Close();
    }
    void DropCaches() override;
    void OnHidden() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum : int { kBack = 1, kWin0 = 100 };
    struct Win {
        HWND h = nullptr;
        std::wstring title, key;
        D2D1_RECT_F from = {}, slot = {}; // DIPs, window-relative
        RECT source = {};                 // the part of the thumbnail that is the window (no invisible borders)
        HTHUMBNAIL thumb = nullptr;
        IconPixels iconPx;
        ComPtr<ID2D1Bitmap1> icon;
        uint64_t iconGen = 0;
    };
    void Layout();
    void ReleaseThumbs();
    void Finish();

    std::vector<Win> wins_;
    bool open_ = false, finishing_ = false;
    HWND front_ = nullptr;
    int sel_ = -1;
    glass::Cache cache_;
};
