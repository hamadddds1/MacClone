// Dynamic Island: a black pill in the middle of the menu bar that grows when something happens.
//  - While music plays: a small pill with the album art and moving bars. Point at it and it opens
//    into a player (title, artist, progress, previous / play / next).
//  - For a moment when something happens: headphones connect, the charger goes in or out, a Focus
//    starts or ends, or a new song starts.
// Nothing to show: no window. While music plays the bars draw at 15 frames a second; otherwise it
// only draws while it changes size.
#pragma once
#include "imm.h"
#include "player.h"

class Island : public ImmSurface {
public:
    enum Kind { kSong = 0, kDevice, kPower, kFocus, kPrivacy };
    struct Activity {
        Kind kind = kSong;
        std::wstring title, sub;
        int device = 0;      // bt::Kind for kDevice
        int focus = 0;       // focus::Mode for kFocus
        float level = -1;    // battery 0..1, -1 none
        bool on = true;      // connected / charging / Focus on / camera (kPrivacy: false = microphone)
    };

    bool Create();
    void OnMedia();                  // the song or its state changed
    void News(const Activity& a);    // a moment of news (about 3 seconds)
    void SetQuiet(bool quiet);       // full-screen game or video: stay away

    enum State { kHidden = 0, kCompact, kPlayer, kNews };
    State StateForTest() const { return state_; }
    const Activity& NewsForTest() const { return news_; }
    void EndNewsForTest();
    void HoverForTest(bool on) { hover_ = on; Update(); }
    int DeviceNewsForTest() const { return deviceNews_; }

protected:
    void DropCaches() override { art_ = mediaui::ArtImage(); }
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnMouseMove() override;
    void OnMouseLeave() override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void Update();              // pick the state, size the pill, start or stop the bar timer
    void Place();
    D2D1_SIZE_F SizeFor(State s) const;
    void DrawNews(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a);
    void DrawCompact(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a);
    void DrawPlayer(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float a);

    State state_ = kHidden;
    Activity news_;
    double newsUntil_ = 0, newsAt_ = 0;
    bool hover_ = false, quiet_ = false, playing_ = false, hasSong_ = false, placed_ = false;
    std::wstring song_;          // title + artist, to see a new song start
    bool firstSong_ = true;
    mediaui::ArtImage art_;
    mediaui::Bars bars_;
    int deviceNews_ = 0;
};
