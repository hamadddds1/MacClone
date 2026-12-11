// The menu bar at the top of the screen.
// Left: the MacClone menu, the name of the app in front and its menus.
// Right: tray icons, wifi, battery, volume, search, Control Center, then day, date and time.
#pragma once
#include "app.h"
#include "sysinfo.h"
#include "tray.h"

#include <map>

class MenuBar : public ImmSurface, public GlassSource {
public:
    void OpenAppMenuForTest() { OpenTitle(2); } // kBarApp
    POINT AppMenuAnchorForTest() const { return MenuAnchor(2, 44); }
    bool Create();
    void Relayout();
    void SetSuppressed(bool s);
    void OnForeground(HWND h);
    void OnStatus();
    void OnNetworks();
    // Settings changed (seconds on or off).
    void RestartClock() { clock_ = ClockText(); ScheduleClock(); Repaint(); }
    void GlassRects(std::vector<RECT>& out) override;
    int HeightPx() const;
    // Screen point under the right end, for panels that hang below it.
    POINT PanelAnchor(int which) const; // 0 control center, 1 clock, 2 music (control center if hidden)
    // The song or its state changed: the music icon comes, goes or changes.
    void OnMedia() { Repaint(); }
    // Other apps' tray icons changed (WM_MC_TRAY).
    void OnTray();
    size_t TrayIconsForTest() const { return trayShown_; }
    void OpenTrayForTest() { trayOpen_ = true; Repaint(); }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnHover(int id) override;
    void OnMouseMove() override;
    void OnRightClick(int id) override;
    void TickUI(double now, float dt) override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    struct Title {
        std::wstring text;
        int index = -1;        // position in the app's real menu, or generic menu number
        D2D1_RECT_F r = {};
    };
    void BuildTitles();
    void OpenTitle(int id);
    void OpenLogoMenu();
    void OpenAppMenu();
    void OpenWifiMenu();
    void OpenBatteryMenu();
    void OpenStatsMenu(int id);
    std::vector<MenuItem> StatsItems();
    std::wstring StatsKey() const;
    bool statsTimer_ = false;
    std::vector<MenuItem> BatteryItems();
    std::vector<MenuItem> RealMenu(HMENU menu, int depth);
    std::vector<MenuItem> GenericMenu(int which);
    std::wstring ClockText() const;
    void SendKeys(std::vector<WORD> keys);
    void SetOpen(int id);
    void ScheduleClock();

    HWND target_ = nullptr;        // the app window the menus act on
    std::wstring appName_;
    HMENU realMenu_ = nullptr;
    std::vector<Title> titles_;
    int openId_ = -1;              // the title whose menu is open
    bool suppressed_ = false;
    bool wifiMenuWanted_ = false;
    std::wstring clock_;
    D2D1_RECT_F ccRect_ = {}, clockRect_ = {}, musicRect_ = {};
    glass::Cache cache_;
    std::map<int, D2D1_RECT_F> itemRects_; // where each bar item was drawn, for menus to open under
    POINT MenuAnchor(int id, float fallbackX) const;
    // Status icons: each remembers its last state, and a change makes it pop (scale with a bounce).
    float Pop(int key, int state);
    std::map<int, int> iconState_;
    bool wifiJoining_ = false;
    // Other apps' tray icons: the list, their bitmaps, and whether the hidden ones are shown.
    struct TrayIcon {
        tray::Item item;
        ComPtr<ID2D1Bitmap1> bmp;
        uint64_t bmpGen = 0, devGen = 0;
        bool hidden = false;
        D2D1_RECT_F r = {};
    };
    std::vector<TrayIcon> tray_;
    bool trayOpen_ = false;
    size_t trayShown_ = 0;
    void ClickTray(int id, tray::Mouse m);
};

// Ids of the menu bar's parts.
enum : int {
    kBarLogo = 1,
    kBarApp = 2,
    kBarTitle0 = 10,
    kBarClock = 100,
    kBarCC = 101,
    kBarSearch = 102,
    kBarVolume = 103,
    kBarWifi = 104,
    kBarBattery = 105,
    kBarTray = 106,
    kBarMusic = 107,
    kBarFocus = 108,
    kBarStats = 109,
    kBarNet = 110,
    kBarPrivacy = 111,
    kBarTrayIcon0 = 2000, // + index into the tray icon list
};
