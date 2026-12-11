// GPU drawing shared by every MacClone window.
//
// One Direct3D 11 device and one Direct2D context draw everything. Each window ("Surface") has its
// own premultiplied-alpha swap chain shown through DirectComposition, so Windows composes it with
// per-pixel transparency and no Windows glass. Open and close animations run on the compositor
// (DirectComposition animations), so they cost no CPU while they play.
#pragma once
#include "common.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>

#include <atomic>
#include <thread>

class Surface;

class Gfx {
public:
    static Gfx& Get();

    bool Init();
    bool Ok() const { return dc_ != nullptr; }
    // Running under Wine (used only by the tests): Wine's Direct2D draws gradient stops without
    // their transparency, so see-through gradients are approximated there.
    static bool IsWine();

    ID2D1DeviceContext* DC() const { return dc_.Get(); }
    ID2D1Factory1* Factory() const { return factory_.Get(); }
    IDWriteFactory* DWrite() const { return dwrite_.Get(); }
    IDCompositionDevice* DComp() const { return dcomp_.Get(); }
    ID3D11Device* D3D() const { return d3d_.Get(); }
    IDXGIFactory2* Dxgi() const { return dxgiFactory_.Get(); }
    IDXGIAdapter1* Adapter() const { return adapter_.Get(); }

    // Increases every time the device is recreated; bitmaps made earlier must be made again.
    uint64_t Generation() const { return generation_; }

    // Recreates the device after it was lost (driver update, GPU reset).
    void SetLost() { lost_ = true; }
    bool Lost() const { return lost_; }
    bool Recover();

    ComPtr<ID2D1Bitmap1> MakeBitmap(const IconPixels& icon);
    // An offscreen bitmap that can be drawn into and drawn from.
    ComPtr<ID2D1Bitmap1> MakeTarget(UINT w, UINT h);

    // One shared brush; set its color before use.
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& c);

    // Pushes DirectComposition changes (transforms, animations) to the screen.
    void Commit();

    // Fallback when DirectComposition is missing (some remote sessions, Wine) or forced with
    // --layered: windows are layered windows updated from a CPU copy of each frame, paced by a
    // shared 60 Hz timer. Slower, but everything still works.
    bool Layered() const { return layered_; }
    void ForceLayered() { forceLayered_ = true; }
    HANDLE FrameTimer();

    // Frame clock for the DirectComposition path. A helper thread waits for the main screen's
    // vertical blank and signals FrameEvent() once per refresh, but only while WantFrames(true):
    // when nothing animates the thread sleeps and wakes nobody.
    HANDLE FrameEvent();
    void WantFrames(bool on);
    // When the frame being drawn now will reach the screen (seconds, same clock as mc::Now()).
    // Animations are timed with this, so every frame moves by exactly one refresh.
    double FrameTime();
    double RefreshInterval() const { return refresh_.load(); }
    // The time of the frame being drawn (set by the main loop). Drawing code times its animations
    // with this rather than the wall clock, so motion steps evenly from frame to frame.
    double FrameNow() const { return frameNow_ > 0 ? frameNow_ : mc::Now(); }
    void SetFrameNow(double t) { frameNow_ = t; }
    const wchar_t* ClockName() const { return clockName_.load(); }

    // Where frame time goes (cumulative, ms): building the drawing (MacClone's own code), finishing
    // it (EndDraw: Direct2D and the driver), and handing it to the screen (Present, or the CPU copy
    // in the layered fallback). Read by the benchmark.
    struct Timing {
        double build = 0, finish = 0, present = 0;
        uint64_t draws = 0;
    };
    Timing& Times() { return times_; }

    // Hands back memory the GPU driver and Direct2D keep for reuse (after windows let go of
    // their buffers). Cheap; nothing visible changes.
    void Trim();
    // Called whenever a hidden window let go of its buffers, so the app can trim soon.
    void SetReleasedHook(std::function<void()> f) { releasedHook_ = std::move(f); }
    void Released() {
        if (releasedHook_) releasedHook_();
    }

    void Register(Surface* s);
    void Unregister(Surface* s);
    const std::vector<Surface*>& Surfaces() const { return surfaces_; }

    // Keeps every MacClone window out of screen capture (needed by the live glass, which must
    // not see MacClone itself). Also applies to windows created later.
    void SetExcludeFromCapture(bool exclude);
    bool ExcludingFromCapture() const { return exclude_; }

private:
    bool CreateDevice();
    void ReleaseDevice();

    ComPtr<ID2D1Factory1> factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGIDevice> dxgiDevice_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    uint64_t generation_ = 0;
    bool lost_ = false;
    bool exclude_ = false;
    bool layered_ = false, forceLayered_ = false;
    HANDLE frameTimer_ = nullptr;
    // Frame clock.
    void ClockThread();
    HANDLE frameEvent_ = nullptr, wantEvent_ = nullptr;
    std::atomic<bool> want_{false}, clockStop_{false};
    std::atomic<double> refresh_{1.0 / 60.0};
    std::atomic<const wchar_t*> clockName_{L"timer"};
    double lastFrameTime_ = 0;
    double frameNow_ = 0;
    std::vector<Surface*> surfaces_;
    Timing times_;
    std::function<void()> releasedHook_;
};

// A top-level window drawn on the GPU.
class Surface {
public:
    Surface() = default;
    virtual ~Surface();
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    bool CreateWindowFor(const wchar_t* className, DWORD exStyle, DWORD style, HWND owner, const wchar_t* title);
    HWND Hwnd() const { return hwnd_; }
    // Removes any border, rounding, backdrop or frame Windows (or a theming tool) adds to the window.
    void StripSystemFrame();

    // Position and size in physical pixels.
    void SetBounds(int x, int y, int w, int h);
    int X() const { return x_; }
    int Y() const { return y_; }
    int W() const { return w_; }
    int H() const { return h_; }
    RECT ScreenRect() const { return RECT{x_, y_, x_ + w_, y_ + h_}; }
    float Scale() const { return scale_; }
    void UpdateScale();

    void Show(bool show, bool activate = false);
    bool Visible() const { return visible_; }
    bool Closing() const { return closing_; }

    void Invalidate() { dirty_ = true; }
    bool NeedsFrame();
    bool MotionActive() const { return motion_.on; }
    void Render(double now, float dt);

    // Only these rectangles (window pixels) see the mouse; everything else clicks through.
    void SetHitRects(const std::vector<RECT>& rects);
    void ClearHitRects();
    // The window's shape: rounded panels (window pixels) with the soft shadow each one casts
    // (gfx::ShadowReach). Windows clips everything a window draws to its region, so the region
    // follows the rounded panel and reaches as far as its shadow does, and the shadow fades to
    // nothing exactly at the region's edge: no square corner and no cut-off shadow can show.
    struct HitShape {
        RECT r = {};          // the solid panel
        float radius = 0;     // its corner radius
        float shadow = 0;     // shadow size (0 = none)
    };
    void SetHitShapes(const std::vector<HitShape>& shapes);
    // True when the point (window pixels) is on a solid panel, not on its shadow.
    bool InSolid(int x, int y) const;
    bool HasShapes() const { return hitSet_ && !shapes_.empty(); }

    // Compositor-driven open and close animations (fade + scale around an origin + slide).
    void AnimateOpen(float fromScale, float originX, float originY, float seconds, float fromDy = 0);
    void AnimateClose(float toScale, float seconds, float toDy = 0);
    // Slides the window's picture from an offset (pixels) into place on a spring, fading it in if
    // asked. Used for banners: the compositor moves the finished picture, nothing is redrawn.
    void AnimateSlideIn(float fromDx, float fromDy, float seconds, bool fadeIn);
    // Slides the picture away by an offset while it fades out, then hides the window.
    void AnimateSlideOut(float toDx, float toDy, float seconds);
    void ResetMotion();

    // Keeps this window out of screenshots and the live glass capture.
    void ExcludeFromCapture(bool exclude);

    void ReleaseGraphics();
    bool CreateGraphics();
    // A hidden window gives its buffers back after a while (they come back on the next show).
    // Also called by the self-test to do it at once.
    void ReleaseWhileHidden();
    bool HoldsGraphics() const { return swap_ || target_ || dib_; }

    // Layered fallback only: saves the last drawn frame as a PNG (used for screenshots in tests).
    bool SaveFramePng(const std::wstring& path);

protected:
    virtual void Draw(ID2D1DeviceContext* dc) = 0;
    virtual bool Animating() { return false; }
    virtual void Tick(double /*now*/, float /*dt*/) {}
    virtual LRESULT Handle(UINT m, WPARAM w, LPARAM l);
    virtual void OnHidden() {}
    virtual void OnScaleChanged() {}
    // Drops what the window can make again when shown (glass caches, bitmaps). Hidden only.
    virtual void DropCaches() {}
    // Windows that must keep their buffers while hidden (shown again at once, many times).
    virtual bool KeepWhileHidden() const { return false; }

    HWND hwnd_ = nullptr;
    int x_ = 0, y_ = 0, w_ = 0, h_ = 0;
    float scale_ = 1.0f;
    bool dirty_ = true;
    bool visible_ = false;
    bool closing_ = false;

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l);
    bool EnsureSwapChain();
    bool CreateTarget();

    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID2D1Bitmap1> target_;
    ComPtr<IDCompositionTarget> ctarget_;
    ComPtr<IDCompositionVisual> visual_;
    UINT swapW_ = 0, swapH_ = 0, swapFlags_ = 0;
    std::vector<RECT> hitRects_;
    std::vector<HitShape> shapes_;
    bool hitSet_ = false;

    // Layered fallback.
    bool PresentLayered(bool contentChanged);
    float MotionAlpha(double now, float* dy, float* dx = nullptr);
    ComPtr<ID2D1Bitmap1> cpu_;
    HDC memDC_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    void* bits_ = nullptr;
    struct Motion {
        bool on = false;
        double start = 0;
        float seconds = 0, fromA = 1, toA = 1, fromDy = 0, toDy = 0, fromDx = 0, toDx = 0;
    } motion_;
    int lastDy_ = 0, lastDx_ = 0;
    BYTE lastAlpha_ = 255;
    // Compositor open animation waiting for the window's first frame, so it starts on screen
    // together with the content instead of running while the window is still empty.
    struct PendingOpen {
        bool on = false;
        float fromScale = 1, ox = 0, oy = 0, seconds = 0, fromDy = 0, fromDx = 0;
        bool fade = true;
    } pendingOpen_;
    void StartOpenAnimation();
};

namespace gfx {
// How far a panel's soft shadow reaches past the panel for a shadow of size s: the shadow is the
// panel moved down by oy and grown by s, so it reaches s to the sides, 0.6 s above and 1.4 s below.
struct Reach {
    float side, top, bottom, oy;
};
inline Reach ShadowReach(float s) { return Reach{s, s * 0.6f, s * 1.4f, s * 0.4f}; }
// An animation value that eases out from a to b over the given seconds.
ComPtr<IDCompositionAnimation> EaseOut(float a, float b, float seconds);
// An ease-in (slow start, fast end), for things leaving.
ComPtr<IDCompositionAnimation> EaseIn(float a, float b, float seconds);
// A damped spring from a to b, run by the compositor (omega: speed, zeta: 1 = no overshoot).
ComPtr<IDCompositionAnimation> Spring(float a, float b, float omega, float zeta);
// Registers a window class once.
void RegisterClassOnce(const wchar_t* name, HCURSOR cursor = nullptr);
} // namespace gfx
