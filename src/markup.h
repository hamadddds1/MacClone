// Markup for screenshots: hide private things before sharing. Drag over a name, an email, a
// number, and it's blurred for good (pixelated, not just softened). Undo steps back; Copy puts the
// picture on the clipboard; Done saves it over the screenshot. Opened from the screenshot
// thumbnail's pencil button or its right-click menu.
#pragma once
#include "glass.h"
#include "imm.h"

namespace markup {
// Blurs the part `r` (picture pixels) of `img` beyond reading: a coarse mosaic, then softened.
void Blur(IconPixels& img, RECT r);
// Where an edited picture is saved: over the file when it's a PNG, else beside it as a PNG.
std::wstring SavePath(const std::wstring& original);
} // namespace markup

class Markup : public ImmSurface {
public:
    bool Create();
    // Opens the picture file `path`. False when it can't be read.
    bool Open(const std::wstring& path);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }

    // Self-test.
    bool OpenForTest(const std::wstring& path, IconPixels img);
    void BlurForTest(RECT r) { Apply(r); }
    void ClickForTest(int id) { OnClick(id); }
    size_t UndoCountForTest() const { return undo_.size(); }
    const IconPixels& PictureForTest() const { return img_; }
    void ShowDragForTest(float ax, float ay, float bx, float by);
    enum : int { kIdClose = 1, kIdUndo = 2, kIdCopy = 3, kIdDone = 4, kIdCanvas = 5 };

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnMouseMove() override;
    bool OnKey(WPARAM vk) override;
    void OnWheel(float notches) override;
    HCURSOR Cursor() override;
    void DropCaches() override;
    void OnHidden() override;

private:
    void Present();
    void Place();
    void Apply(RECT r); // blur, keeping an undo step
    void Undo();
    bool Copy();
    bool Save();
    D2D1_RECT_F PicRect() const;

    std::wstring path_;
    IconPixels img_, view_;
    std::vector<IconPixels> undo_;
    ComPtr<ID2D1Bitmap1> bmp_;
    uint64_t bmpGen_ = 0;
    bool viewDirty_ = true;
    glass::Cache cache_;
    float pw_ = 0, ph_ = 0; // the panel, DIPs
    float iw_ = 0, ih_ = 0; // the picture as drawn, DIPs
    float viewH_ = 0;       // how much of it shows (a tall scrolling shot scrolls)
    float scroll_ = 0;
    bool selecting_ = false;
    float ax_ = 0, ay_ = 0, bx_ = 0, by_ = 0, hx_ = 0, hy_ = 0;
    double copiedAt_ = -100;
};
