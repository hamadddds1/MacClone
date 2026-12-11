// Desktop widgets, like the Mac's: small glass squares that sit on the desktop under every
// window. Clock (a clock face), Calendar (this month), Batteries (the laptop and Bluetooth
// devices) and Music (the song playing, with play/pause). They redraw only when something they
// show changes: the clock once a minute, the rest on Windows' own events.
#pragma once
#include "imm.h"
#include "player.h"

namespace widgets {
// Where each of n widgets goes in a grid of `cols` columns starting at (x, y).
std::vector<D2D1_RECT_F> Grid(int n, int cols, float x, float y, float size, float gap);
// The weeks of a month as day numbers (0 = a blank cell), weeks starting on Monday or Sunday.
std::vector<int> MonthCells(int year, int month, bool mondayFirst);
} // namespace widgets

class DesktopWidgets : public ImmSurface {
public:
    enum Kind { kClock = 0, kCalendar = 1, kBatteries = 2, kMusic = 3, kCount = 4 };
    ~DesktopWidgets() override;
    bool Create();
    // Reads which widgets are on and where, and shows them.
    void Configure();
    void OnStatus() { Repaint(); }
    void OnMedia() { Repaint(); }
    void OnBluetooth() { Repaint(); }
    // Something came to the front: stay under it.
    void KeepDown();

    int ShownForTest() const { return static_cast<int>(shown_.size()); }
    // Self-test: the clock as if it were this time.
    void SetTimeForTest(const SYSTEMTIME* t) {
        testTime_ = t ? *t : SYSTEMTIME{};
        useTestTime_ = t != nullptr;
        Repaint();
    }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void DropCaches() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    enum : int { kIdWidget0 = 10, kIdPlay = 30 };
    void Arm();
    SYSTEMTIME Now() const;
    void DrawClock(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void DrawCalendar(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void DrawBatteries(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);
    void DrawMusic(ID2D1DeviceContext* dc, const D2D1_RECT_F& r);

    std::vector<Kind> shown_;
    std::vector<D2D1_RECT_F> rects_;
    glass::Cache cache_[kCount];
    mediaui::ArtImage art_;
    SYSTEMTIME testTime_ = {};
    bool useTestTime_ = false;
};
