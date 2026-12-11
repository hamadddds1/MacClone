// The panels that hang under the menu bar: Control Center and the calendar with notifications.
#pragma once
#include "app.h"
#include "bt.h"
#include "player.h"
#include "sysinfo.h"

#include <map>

// A glass popup anchored under the right side of the menu bar. Closes when it loses focus.
class Panel : public ImmSurface {
public:
    bool CreatePanel(const wchar_t* cls, const wchar_t* title);
    // Opens with its top-right corner under the given screen point.
    void OpenAt(POINT anchor);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

protected:
    void DropCaches() override { cache_ = glass::Cache(); }
    virtual float PanelW() const = 0;
    virtual float PanelH() = 0;
    virtual void OnOpen() {}
    // Size changed (content grew or shrank): keep the top-right corner where it is.
    void Resize();
    D2D1_RECT_F PanelRect() const;
    void DrawPanelGlass(ID2D1DeviceContext* dc);
    void OnDeactivated() override { Close(); }
    bool OnKey(WPARAM vk) override;

    static constexpr float kMargin = 24.0f; // room for the shadow (DIPs)
    POINT anchor_ = {};
    glass::Cache cache_;
};

class ControlCenter : public Panel {
public:
    bool Create();
    void OnStatus();
    void OnNetworks();
    void OnMedia() { if (IsOpen()) Repaint(); }
    // Bluetooth devices changed (WM_MC_BT).
    void OnBluetooth();
    // Snapshots and the self-test: 1 Wi-Fi, 2 Bluetooth.
    void OpenPageForTest(int page);
    int PageForTest() const { return page_; }
    size_t BtRowsForTest() const { return bt_.size(); }
    size_t OutRowsForTest() const { return outs_.size(); }
    void ClickForTest(int id) { OnClick(id); }

protected:
    float PanelW() const override { return 320.0f; }
    float PanelH() override;
    const char* CrashPart() const override { return "controlcenter"; }
    const wchar_t* CrashName() const override { return L"Control Center"; }
    void OnOpen() override;
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnSlide(int id, float t, bool done) override;
    void OnWheel(float notches) override;
    bool ExtraAnimating() override;

private:
    void DrawMain(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void DrawWifiPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void DrawBtPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void DrawSoundPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void DrawFocusPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void PageHeader(ID2D1DeviceContext* dc, const D2D1_RECT_F& p, const wchar_t* title);
    void Tile(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void Circle(ID2D1DeviceContext* dc, int id, float cx, float cy, float d, bool on,
                void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F), bool enabled = true);

public:
    enum Page { kMain, kWifi, kBt, kSound, kFocus };
    // Opens straight on the Focus page (the menu bar's Focus symbol).
    void OpenFocus(POINT anchor);

private:
    int page_ = kMain;
    std::vector<bt::Device> bt_;
    bool scanning_ = false;
    std::vector<sys::Network> nets_;
    sys::Status st_;
    float bright_ = -1, vol_ = 0.5f;
    static constexpr float kMusicH = 74.0f;
    mediaui::ArtImage art_;
    mediaui::Bars bars_;
    bool playing_ = false;
    bool dragBright_ = false, dragVol_ = false;
    bool dnd_ = false, dark_ = false;
    int night_ = -1, saver_ = -1, airplane_ = -1; // -1: not available here
    std::vector<sys::AudioOut> outs_;
    static constexpr float kSwitchH = 76.0f;
    static constexpr float kStageH = 54.0f;
};

class CalendarPanel : public Panel {
public:
    bool Create();
    // A notice was added or removed.
    void Refresh();

protected:
    float PanelW() const override { return 300.0f; }
    float PanelH() override;
    void OnOpen() override;
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnWheel(float notches) override;
    bool OnKey(WPARAM vk) override;

public:
    // Self-test: how the list looks now (groups shown, the one opened) and a click on a group.
    size_t GroupsShownForTest() { return Groups().size(); }
    void SelectDayForTest(int y, int m, int d) { selY_ = y, selM_ = m, selD_ = d, year_ = y, month_ = m; Resize(); }
    size_t EventsShownForTest() const { return SelectedEvents().size(); }
    const std::wstring& ExpandedForTest() const { return expanded_; }
    void ClickGroupForTest(size_t i) { OnClick(100 + static_cast<int>(i)); }

private:
    void Shift(int months);
    // The notification list: groups by app, at most 4. Measures when dc is null.
    float Notices(ID2D1DeviceContext* dc, const D2D1_RECT_F& p, float y);
    std::vector<NoticeGroup> Groups();
    ID2D1Bitmap1* GroupIcon(const NoticeGroup& g);
    int year_ = 2026, month_ = 1; // month shown, 1..12
    int selY_ = 2026, selM_ = 1, selD_ = 1; // the day whose events show
    std::vector<ical::Event> SelectedEvents() const;
    float EventsH() const;
    std::wstring expanded_;       // the app whose notices are spread out ("" none)
    struct Icon {
        ComPtr<ID2D1Bitmap1> bmp;
        uint64_t gen = 0;
        bool tried = false;
    };
    std::map<std::wstring, Icon> icons_;
};

// The music popup under the menu bar's music icon: the song, its art, where it is, and its
// controls. Works with any app that tells Windows what it plays (Spotify, browsers, Media Player…).
class MusicPanel : public Panel {
public:
    bool Create();
    void OnMedia();

protected:
    float PanelW() const override { return 300.0f; }
    float PanelH() override;
    void OnOpen() override;
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnSlide(int id, float t, bool done) override;
    bool ExtraAnimating() override;

public:
    void ClickForTest(int id) { OnClick(id); }
    // The chips under the controls that pick which app to control: Automatic, then each app.
    static constexpr int kSourceChip0 = 20;
    static constexpr int kMaxSourceApps = 3;

private:
    float lastH_ = 0;
    mediaui::ArtImage art_;
    mediaui::Bars bars_;
    bool moving_ = false;
    float seekPreview_ = -1;
};
