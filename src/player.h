// Music pieces shared by the menu bar's music popup and the Control Center's music tile:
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
// The app a song plays in, from Windows' app id ("Spotify.exe" → "Spotify").
std::wstring FriendlyApp(const std::wstring& id);

} // namespace mediaui
