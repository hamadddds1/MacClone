// MacClone's own glass: a blurred, tinted, rimmed piece of whatever is behind a window.
//
// Three sources, picked in Settings:
//  - Live: a background thread copies the changed parts of the screen with the Desktop
//    Duplication API (MacClone's own windows are kept out of that copy), and each glass panel
//    blurs only its own area again when something behind it changed. When no glass is on
//    screen (a game in full screen, for example) the copy stops completely.
//  - Wallpaper: blurs the desktop picture once. Lightest, and MacClone shows in screenshots.
//  - Solid: no blur, a frosted solid fill.
#pragma once
#include "gfx.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace glass {

enum Mode { kLive = 0, kWallpaper = 1, kSolid = 2 };

struct Style {
    float radius = 12;        // corner radius in pixels
    float blur = 28;          // blur strength in pixels
    float tint = 0.45f;       // 0..1
    bool dark = true;
    float saturation = 1.8f;
    bool rim = true;
    bool shadow = true;
    float shadowSize = 18;    // pixels
    float shadowAlpha = 0.28f;
};

// Per-panel cache of its blurred background.
struct Cache {
    ComPtr<ID2D1Bitmap1> bmp;
    ComPtr<ID2D1BitmapBrush> brush;
    uint64_t version = ~0ull;
    uint64_t gen = 0;
    RECT screen = {};
    float blur = 0;
    // The sheen gradient, kept between frames (only its position changes).
    ComPtr<ID2D1LinearGradientBrush> sheen;
    bool sheenDark = false;
    uint64_t sheenGen = 0;
};

class Glass {
public:
    static Glass& Get();

    // notify receives WM_MC_GLASS when the picture behind a panel changed.
    void Start(HWND notify, int mode);
    void Stop();
    int Mode() const { return mode_; }        // the mode in use (live falls back to wallpaper on failure)
    int Requested() const { return requested_; }
    bool CaptureFailed() const { return failed_; }

    // Screen rectangles (physical pixels) currently covered by glass. Called when panels move or show.
    void SetInterest(const std::vector<RECT>& rects);
    // Called on the UI thread for WM_MC_GLASS. Returns true if the picture changed.
    bool OnCaptureMessage();
    void ReloadWallpaper();
    // Wallpaper glass shows a still of a live wallpaper app (refreshed now and then by the app).
    bool WallpaperIsLive() const { return mode_ == kWallpaper && liveWallpaper_; }
    // The desktop or resolution changed: start over.
    void Restart();
    // Back from the lock screen or sleep: live glass that gave up meanwhile starts again, and the
    // next picture is a whole fresh copy of the screen.
    void Resume();

    uint64_t Version() const { return version_; }

    // While frozen, the live picture behind the glass stays as it was (used while MacClone is
    // briefly visible to a screenshot, so the glass never blurs a picture of MacClone itself).
    // Unfreezing takes a fresh copy of the whole screen.
    void SetFrozen(bool frozen);
    bool Frozen() const { return frozen_; }

    // Draws a glass rounded rectangle. rect is in the surface's pixels; origin is the surface's
    // top-left corner on screen.
    void Draw(ID2D1DeviceContext* dc, Cache& cache, const D2D1_RECT_F& rect, POINT origin, const Style& s);
    // Only the soft shadow under a panel.
    static void DrawShadow(ID2D1DeviceContext* dc, const D2D1_RECT_F& rect, float radius, float size, float alpha);
    // Only the tint, sheen and rim (for parts that sit on glass already).
    static void DrawRim(ID2D1DeviceContext* dc, const D2D1_RECT_F& rect, float radius, bool dark, float strength = 1.0f);

private:
    void CaptureThread();
    // Without the GPU blur effect (some drivers, Wine), blur the wallpaper once on the CPU.
    ID2D1Bitmap1* CpuBlurred(ID2D1DeviceContext* dc, float blurPx, bool dark, float saturation);
    bool EnsureSource();
    void ReleaseSource();

    HWND notify_ = nullptr;
    int mode_ = kSolid, requested_ = kLive;
    RECT monitor_ = {};
    uint64_t version_ = 1;

    // Source picture on the UI device.
    ComPtr<ID2D1Bitmap1> source_;
    float sourceScale_ = 1.0f;     // source pixels per screen pixel
    uint64_t sourceGen_ = 0;
    ComPtr<ID3D11Texture2D> sharedOnUi_;
    ComPtr<IDXGIKeyedMutex> uiMutex_;
    ComPtr<ID3D11Texture2D> local_;
    bool haveFrame_ = false;
    bool needFullCopy_ = true;
    RECT lastBox_ = {};

    // Capture thread.
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> failed_{false};
    std::atomic<bool> posted_{false};
    std::atomic<bool> forceFull_{false};
    std::atomic<bool> awaitingFull_{false}; // after a freeze: wait for a whole new copy of the screen
    bool frozen_ = false;
    std::atomic<uint64_t> frames_{0};
    std::atomic<HANDLE> sharedHandle_{nullptr};
    HANDLE wake_ = nullptr;
    std::mutex mu_;
    std::vector<RECT> interest_;   // monitor-relative
    RECT box_ = {};                // union of interest, monitor-relative
    LUID luid_ = {};
    uint64_t seenFrames_ = 0;

    // The whole screen blurred once at reduced size, per look (blur, saturation, dark). Every panel
    // samples it through a moved brush, so sliding or dragging a panel never blurs again; only a
    // change behind the glass does (and that blur runs at a quarter of the screen's size).
    struct Blurred {
        ComPtr<ID2D1Bitmap1> bmp;
        ComPtr<ID2D1BitmapBrush> brush;
        float blur = -1, saturation = 0, q = 0.25f;
        bool dark = false;
        uint64_t version = ~0ull, gen = ~0ull;
        uint64_t used = 0;
    };
    ID2D1BitmapBrush* BlurredBrush(ID2D1DeviceContext* dc, const Style& s, float* q);
    Blurred blurred_[4];
    ComPtr<ID2D1Bitmap1> small_;    // the live picture scaled down before blurring
    uint64_t smallVersion_ = ~0ull, smallGen_ = ~0ull;
    uint64_t useTick_ = 0;
    uint64_t blurCount_ = 0;
public:
    uint64_t BlurCount() const { return blurCount_; } // how many times the screen was blurred (perf overlay)
private:

    ComPtr<ID2D1Bitmap1> cpuBlur_;
    bool liveWallpaper_ = false;   // the wallpaper picture came from a live wallpaper app's window
    std::vector<uint8_t> wallPx_;  // the scaled wallpaper as loaded (premultiplied BGRA), for the CPU blur
    int wallW_ = 0, wallH_ = 0;
    uint64_t cpuBlurVersion_ = 0, cpuBlurGen_ = 0;
    float cpuBlurAmount_ = -1;
    bool cpuBlurDark_ = false;
};

} // namespace glass
