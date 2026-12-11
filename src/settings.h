// The MacClone app window: every feature is a module you can switch on or off, with a live preview,
// plus the settings of each part. Drawn on MacClone's own glass with its own title bar.
#pragma once
#include "app.h"
#include "dockbg.h"

class SettingsWindow : public ImmSurface {
public:
    bool Create();
    void Open(int page = -1);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

    enum Page { kModules = 0, kLook, kDockPage, kMenuBarPage, kLauncherPage, kNotifyPage, kCornersPage, kWinAnimPage, kSystemPage, kAbout, kPageCount };

protected:
    void DropCaches() override { cache_ = glass::Cache(); previewCache_ = glass::Cache(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnSlide(int id, float t, bool done) override;
    void OnWheel(float notches) override;
    bool OnKey(WPARAM vk) override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;
    bool DragsWindow(float x, float y) override;
    void OnWindowMoved() override;

private:
    // Immediate-mode helpers: a click or slide is stored and handled by the widget on the next draw.
    bool Clicked(int id);
    bool Slid(int id, float& t);
    void Changed() { changed_ = true; }
    void OpenFontMenu();
    void PickWallFolder();
    void PasteCalendarLink();
    std::wstring calNote_;
    void OpenCornerMenu(int corner);

    void DrawSidebar(ID2D1DeviceContext* dc);
    void DrawPage(ID2D1DeviceContext* dc);
    void PageModules(ID2D1DeviceContext* dc);
    void PageLook(ID2D1DeviceContext* dc);
    void PageDock(ID2D1DeviceContext* dc);
    void PageMenuBar(ID2D1DeviceContext* dc);
    void PageLauncher(ID2D1DeviceContext* dc);
    void PageNotify(ID2D1DeviceContext* dc);
    void PageCorners(ID2D1DeviceContext* dc);
    void PageWinAnim(ID2D1DeviceContext* dc);
    void PageSystem(ID2D1DeviceContext* dc);
    void PageAbout(ID2D1DeviceContext* dc);

    // Layout helpers; ly_ moves down the page.
    void Heading(ID2D1DeviceContext* dc, const std::wstring& text);
    void Note(ID2D1DeviceContext* dc, const std::wstring& text, bool warning = false);
    void ToggleRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::wstring& sub, bool& value);
    void SliderRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, int& value, int lo, int hi, const std::wstring& unit = L"");
    void ChoiceRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::vector<std::wstring>& options, int& value);
    bool ButtonRow(ID2D1DeviceContext* dc, int id, const std::wstring& label, const std::wstring& button, bool primary = false);
    D2D1_RECT_F Card(ID2D1DeviceContext* dc, float height);
    bool InView(const D2D1_RECT_F& r) const;

    // Live previews.
    void Preview(ID2D1DeviceContext* dc, int module, const D2D1_RECT_F& r);

    void PickGif();
    void AddExclusion();

    int page_ = kModules;
    int module_ = 0;           // module selected on the Modules page
    float scroll_ = 0, scrollMax_ = 0;

public:
    void ScrollForTest(float y) { scroll_ = y; Repaint(); }

private:
    float ly_ = 0;             // layout cursor (content coordinates)
    D2D1_RECT_F content_ = {}; // the page area (window DIPs)
    int clicked_ = -1, slid_ = -1;
    float slideT_ = 0;
    bool changed_ = false;
    double changedAt_ = 0;
    glass::Cache cache_, previewCache_;
    dockbg::Background preview_;
    int previewAnim_ = -1, previewMode_ = -1;
    std::wstring previewGif_;
    ComPtr<ID2D1LinearGradientBrush> previewBrush_;
    uint64_t previewGen_ = ~0ull;
    // Page transitions: the new page slides and fades in; the sidebar highlight glides.
    double pageChangedAt_ = -10, moduleChangedAt_ = -10;
    bool applyPending_ = false;
    int shownPage_ = -1, shownModule_ = -1;
};
