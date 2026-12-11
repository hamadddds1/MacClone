// The dock's animated background: a GIF the user picked, or one of MacClone's own animations
// (ASCII rain, ASCII waves, stars, aurora, ASCII fire). Everything is drawn from scratch.
//
// Light on purpose: GIF frames are decoded once on a worker thread, scaled down to the dock's
// height and kept as GPU bitmaps; the dock redraws only at the frame cap (or the GIF's own frame
// delay), and the animation stops while the dock is hidden, a game is full screen, battery saver
// is on (optional) or "reduce motion" is set.
#pragma once
#include "common.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <memory>
#include <mutex>

struct Config;

namespace dockbg {

const int kAnimCount = 5;
// Name of a built-in animation, for Settings.
const wchar_t* AnimName(int i);

struct Frames {
    std::vector<IconPixels> frames;
    std::vector<int> delayMs;
    std::wstring error;
};
// Decodes an animated (or still) GIF, composing each frame, shrinking it to cover outW x outH
// and cropping the middle. Runs on any thread.
bool DecodeGif(const std::wstring& path, int outW, int outH, Frames& out);

class Background {
public:
    // Reads the settings; starts decoding a newly picked GIF on a worker thread that posts
    // WM_MC_DOCKBG to notify when done.
    void Configure(const Config& c, HWND notify, int widthPx, int heightPx);
    // The decode finished (call on the UI thread after WM_MC_DOCKBG).
    void OnLoaded();
    bool Enabled() const { return mode_ != 0; }
    // Seconds until the next frame is due.
    double FrameInterval() const;
    // Draws into a rounded rectangle (pixels).
    void Draw(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, float scale, double now, bool dark);
    // Status text for Settings ("" when fine).
    std::wstring Status() const;

private:
    void DrawGif(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, double now);
    void DrawBuiltIn(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float scale, double now, bool dark);

    int mode_ = 0, anim_ = 0, fps_ = 24;
    float opacity_ = 0.7f;
    std::wstring gifPath_;
    int gifW_ = 0, gifH_ = 0;

    // GIF.
    struct Shared {
        std::mutex mu;
        Frames result;
        bool ready = false;
    };
    std::shared_ptr<Shared> pending_;
    bool loading_ = false;
    Frames cpu_;                                // kept until uploaded to the GPU
    std::vector<ComPtr<ID2D1Bitmap1>> bmps_;
    std::vector<int> delays_;
    uint64_t bmpGen_ = 0;
    int frame_ = 0;
    double frameStart_ = 0;
    std::wstring error_;

    // Built-in animation state.
    std::vector<float> state_;
    std::vector<wchar_t> chars_;
    ComPtr<IDWriteTextFormat> font_;
    float fontPx_ = 0;
    ComPtr<ID2D1RadialGradientBrush> blobs_[3];
    uint64_t blobGen_ = 0;
    int cols_ = 0, rows_ = 0, stateFor_ = -1;
    double lastStep_ = 0;
    uint32_t rng_ = 12345;
};

} // namespace dockbg
