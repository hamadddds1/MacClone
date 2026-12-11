// The floating music controller, and the pieces the Control Center's music tile shares with it:
// album art drawn from Windows' media session and the animated bars.
#pragma once
#include "app.h"
#include "media.h"

namespace mediaui {

// The current song's album art as a Direct2D bitmap, rebuilt when the song or the device changes.
struct ArtImage {
    ComPtr<ID2D1Bitmap> bmp;
    ComPtr<ID2D1BitmapBrush> brush;
    uint64_t gen = ~0ull, dev = ~0ull;
    D2D1_COLOR_F tint = {0.35f, 0.55f, 1.0f, 1.0f}; // the art's main color, for the bars and ripples
    bool Update(ID2D1DeviceContext* dc);
};
// Art in a rounded square; a music note on a soft gradient when there is no art.
void DrawArt(ID2D1DeviceContext* dc, ArtImage& art, const D2D1_RECT_F& r, float radius, float alpha = 1.0f);

// Bar heights that follow the music (or, without a loopback device, a gentle made-up beat).
struct Bars {
    float v[media::kBands] = {};
    float vel[media::kBands] = {};
    // Returns true while the bars still move.
    bool Step(float dt, double now, bool playing, bool real);
};
// count bars spread over r; mirrored grows them up and down from the middle.
void DrawBars(ID2D1DeviceContext* dc, const Bars& b, const D2D1_RECT_F& r, int count, D2D1_COLOR_F c, bool mirrored);
std::wstring Clock(double seconds);

} // namespace mediaui

class PlayerWindow : public ImmSurface {
public:
    bool Create();
    void Open();
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }
    void OnMedia();

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnSlide(int id, float t, bool done) override;
    bool ExtraAnimating() override;
    bool DragsWindow(float x, float y) override;
    void OnWindowMoved() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void SetListening(bool on);
    glass::Cache cache_;
    mediaui::ArtImage art_;
    mediaui::Bars bars_;
    bool listening_ = false;
    bool moving_ = false;
    float seekPreview_ = -1;
    double rippleUntil_ = 0;
    double openedAt_ = 0;
};
