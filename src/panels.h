// The panels that hang under the menu bar: Control Center and the calendar with notifications.
#pragma once
#include "app.h"
#include "player.h"
#include "sysinfo.h"

// A glass popup anchored under the right side of the menu bar. Closes when it loses focus.
class Panel : public ImmSurface {
public:
    bool CreatePanel(const wchar_t* cls, const wchar_t* title);
    // Opens with its top-right corner under the given screen point.
    void OpenAt(POINT anchor);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

protected:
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

protected:
    float PanelW() const override { return 320.0f; }
    float PanelH() override;
    void OnOpen() override;
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnSlide(int id, float t, bool done) override;
    void OnWheel(float notches) override;
    bool ExtraAnimating() override { return IsOpen() && !wifiPage_ && playing_; }

private:
    void DrawMain(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void DrawWifiPage(ID2D1DeviceContext* dc, const D2D1_RECT_F& p);
    void Tile(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void Circle(ID2D1DeviceContext* dc, int id, float cx, float cy, float d, bool on,
                void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F), bool enabled = true);

    bool wifiPage_ = false;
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

private:
    void Shift(int months);
    int year_ = 2026, month_ = 1; // month shown, 1..12
};
