// A small widget kit for MacClone's own windows (Control Center, Settings, menus, launcher...).
//
// Each frame, DrawUI() draws the window in DIPs and registers the clickable areas with HitArea().
// Mouse input is matched against the areas of the last frame, and the window gets OnClick(id),
// OnSlide(id, t) and friends. Small animations use Anim(key, target), which eases toward the
// target and keeps frames coming until it settles.
#pragma once
#include "glass.h"
#include "ui.h"

#include <map>

class ImmSurface : public Surface {
public:
    // Popups close when they lose focus.
    void SetCloseOnDeactivate(bool v) { closeOnDeactivate_ = v; }
    // The window's region follows the glass panels it draws (DrawGlass) and their shadows, plus
    // these extra rectangles (window pixels, e.g. a close button that sits over the edge).
    void UseGlassRegion(std::vector<RECT> extra = {}) {
        glassRegion_ = true;
        extraHit_ = std::move(extra);
    }

protected:
    virtual void DrawUI(ID2D1DeviceContext* dc) = 0;
    // The part this window belongs to, for crash::Within ("controlcenter", L"Control Center").
    virtual const char* CrashPart() const { return nullptr; }
    virtual const wchar_t* CrashName() const { return nullptr; }
    virtual void OnClick(int /*id*/) {}
    virtual void OnRightClick(int /*id*/) {}
    virtual void OnSlide(int /*id*/, float /*t*/, bool /*done*/) {}
    virtual void OnHover(int /*id*/) {}
    virtual bool OnKey(WPARAM /*vk*/) { return false; }
    virtual void OnChar(wchar_t /*c*/) {}
    virtual void OnWheel(float /*notches*/) {}
    virtual void OnMouseMove() {}
    virtual void OnMouseLeave() {}
    virtual void OnDeactivated() {}
    virtual bool ExtraAnimating() { return false; }
    virtual void TickUI(double /*now*/, float /*dt*/) {}
    virtual LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) { return Surface::Handle(m, w, l); }
    // Areas (DIPs) that drag the whole window, like a title bar. MacClone moves the window itself
    // (not Windows' move loop), so it keeps drawing while dragged and the glass follows at once.
    virtual bool DragsWindow(float /*x*/, float /*y*/) { return false; }
    // The mouse pointer over the window (an arrow unless a window wants another).
    virtual HCURSOR Cursor() { return LoadCursorW(nullptr, IDC_ARROW); }
    virtual void OnWindowMoved() {}

    // Registers a clickable area (DIPs). Returns true while the mouse is over it.
    bool HitArea(int id, const D2D1_RECT_F& r, bool slider = false);
    bool Hover(int id) const { return hover_ == id; }
    bool Pressed(int id) const { return press_ == id && hover_ == id; }
    // Eases a value toward target (rate per second). Keys are free-form.
    float Anim(int key, float target, float rate = 16.0f);
    void SetAnim(int key, float value) { anim_[key] = value; }
    // Puts a spring at a value at rest (it moves from there to the next target it gets).
    void SetSpring(int key, float value) { springs_[key] = SpringState{value, 0}; }
    // A spring toward target: starts gently, moves fast in the middle and settles without a jump.
    // omega sets the speed (higher is faster), zeta the bounce (1 = none, below 1 = a little).
    float Spring(int key, float target, float omega = 24.0f, float zeta = 1.0f);

    // Widgets. They register their own hit areas.
    void Toggle(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, bool on);
    // value 0..1; the whole rect is the track. Calls OnSlide while dragging.
    void Slider(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, float value,
                void (*glyph)(ID2D1DeviceContext*, const D2D1_RECT_F&, D2D1_COLOR_F) = nullptr, bool big = false);
    bool Button(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, const std::wstring& text, bool primary = false);
    // Segmented control; ids are id + index.
    void Segmented(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, const std::vector<std::wstring>& labels,
                   int selected);
    void Check(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, bool on);
    // A row with a hover highlight.
    bool Row(ID2D1DeviceContext* dc, int id, const D2D1_RECT_F& r, float radius = 6.0f);

    // Glass panel at a DIP rect.
    void DrawGlass(ID2D1DeviceContext* dc, glass::Cache& cache, const D2D1_RECT_F& r, float radius, bool shadow = true,
                   float tintBoost = 0.0f);

    float MouseX() const { return mx_; }
    float MouseY() const { return my_; }
    bool MouseInside() const { return inside_; }
    int HoverId() const { return hover_; }
    int PressId() const { return press_; }
    double FrameTime() const { return now_; }
    float FrameDt() const { return dt_; }
    float Dw() const { return w_ / scale_; }
    float Dh() const { return h_ / scale_; }
    // DIPs to screen pixels.
    POINT ToScreen(float x, float y) const {
        return POINT{x_ + static_cast<LONG>(x * scale_), y_ + static_cast<LONG>(y * scale_)};
    }
    void Repaint() { dirty_ = true; }

    LRESULT Handle(UINT m, WPARAM w, LPARAM l) final;

private:
    void Draw(ID2D1DeviceContext* dc) final;
    bool Animating() final { return animActive_ || dragging_ || ExtraAnimating(); }
    void Tick(double now, float dt) final;
    int HitAt(float x, float y, bool* slider = nullptr) const;
    void UpdateHover();

    struct Hit {
        int id;
        D2D1_RECT_F r;
        bool slider;
    };
    std::vector<Hit> hits_;
    std::map<int, float> anim_;
    struct SpringState {
        float x, v;
    };
    std::map<int, SpringState> springs_;
    bool animActive_ = false;
    double now_ = 0;
    float dt_ = 0.016f;
    float mx_ = -1, my_ = -1;
    bool inside_ = false, tracking_ = false, dragging_ = false;
    int hover_ = -1, press_ = -1;
    bool closeOnDeactivate_ = false;
    bool glassRegion_ = false;
    std::vector<RECT> extraHit_;
    std::vector<HitShape> glassShapes_;
    // Window drag.
    bool winDrag_ = false, movePending_ = false, releasing_ = false;
    POINT dragCursor_ = {}, dragWin_ = {}, moveTo_ = {};
};

// Widget ids used across windows must not collide with these.
enum : int { kIdNone = -1 };

// The glass look chosen in Settings (defined by the app).
glass::Style AppGlassStyle();
