// A frozen picture of the screen to drag a rectangle over (Live Text, screenshots) or to pick one
// pixel from (the colour picker). The screen under the mouse is captured first, then shown full
// screen and dimmed; the chosen area comes back as pixels. Esc, a right-click or switching away
// cancels.
#pragma once
#include "imm.h"

#include <functional>

namespace capture {
// Physical screen pixels of `r` (virtual-screen coordinates), opaque BGRA.
IconPixels Grab(const RECT& r);
// The part `r` (image pixels) of a picture, clamped to it; empty when nothing is left.
IconPixels Crop(const IconPixels& img, RECT r);
// The rectangle between two corners, whichever way it was dragged.
RECT Span(POINT a, POINT b);
} // namespace capture

class ScreenPicker : public ImmSurface {
public:
    enum class Mode { Region, Color };
    struct Pick {
        bool ok = false;
        RECT screen = {};  // what was picked, in screen pixels
        IconPixels img;    // its pixels (Region)
        COLORREF color = 0; // the pixel (Color)
    };
    using Done = std::function<void(const Pick&)>;

    bool Create();
    // Captures the screen under the mouse and shows it. `hint` is the line shown at the top.
    void Start(Mode mode, const std::wstring& hint, Done done);
    void Cancel();
    bool IsOpen() const { return open_; }

    // Self-test: start over a given picture, and drag across it (window pixels).
    void StartForTest(IconPixels shot, const RECT& monitor, Mode mode, const std::wstring& hint, Done done);
    void DragForTest(POINT a, POINT b);
    void PointForTest(POINT p); // hover (and a Color pick on click)
    void ShowDragForTest(POINT a, POINT b); // a drag in progress, for screenshots

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnRightClick(int id) override;
    bool OnKey(WPARAM vk) override;
    void OnMouseMove() override;
    void OnDeactivated() override { Cancel(); }
    HCURSOR Cursor() override { return LoadCursorW(nullptr, IDC_CROSS); }
    void DropCaches() override;
    void OnHidden() override;

private:
    enum : int { kCanvas = 1 };
    void Open(IconPixels shot, const RECT& monitor, Mode mode, const std::wstring& hint, Done done, bool activate);
    void Finish(bool ok);
    POINT ToPixel(float x, float y) const; // DIPs -> picture pixels

    bool open_ = false, selecting_ = false;
    Mode mode_ = Mode::Region;
    std::wstring hint_;
    Done done_;
    IconPixels shot_;
    RECT monitor_ = {};
    ComPtr<ID2D1Bitmap1> bmp_;
    uint64_t bmpGen_ = 0;
    float ax_ = 0, ay_ = 0, bx_ = 0, by_ = 0; // drag corners, DIPs
    float hx_ = 0, hy_ = 0;                   // where the pointer was before the button went down
};
