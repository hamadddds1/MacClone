// Quick Look: select a file in File Explorer (or on the desktop) and press Space to see it in a
// glass window without opening any app, like the Mac. Pictures show whole, text and code show
// their first lines, everything else shows Windows' own thumbnail (PDFs, videos, Office files
// where Windows has a previewer) or its icon, with its type, size and date. Space or Esc closes
// it; the arrow keys move through the files in Explorer and the preview follows.
//
// Files are only read. The window never takes the focus from Explorer.
#pragma once
#include "imm.h"

#include <atomic>

namespace ocr {
struct Result;
}

namespace ql {
struct Preview {
    enum Kind { None, Image, Text, Thumb, Icon, Folder } kind = None;
    std::wstring path, name, type, info, openWith;
    IconPixels px;     // the picture, thumbnail or icon
    int imgW = 0, imgH = 0; // a picture's own size
    std::vector<std::wstring> lines; // text
    bool more = false; // the text goes on past what is shown
};
// Reads a file for preview (call off the UI thread; COM must be started on the calling thread).
bool Load(const std::wstring& path, int maxPx, Preview& out);
// True when the keyboard is in File Explorer's (or the desktop's) list of files.
bool ExplorerFocused(HWND foreground);
// The first selected item in that Explorer window (or on the desktop); "" when none.
std::wstring SelectedInExplorer(HWND foreground);
} // namespace ql

class QuickLook : public ImmSurface {
public:
    ~QuickLook() override;
    bool Create();
    // Space in Explorer: opens the selected file, or closes the preview.
    void Toggle();
    void Open(const std::wstring& path);
    void Close();
    bool IsOpen() const { return Visible() && !Closing(); }
    // Explorer's selection may have moved (arrow keys): follow it shortly.
    void Follow();
    void ForegroundChanged(HWND h);
    // Live Text: the text of the picture shown was read (after "Copy Text").
    void OnTextRead(const ocr::Result& r);

    // Self-test: loads at once (no worker) and opens.
    bool OpenNowForTest(const std::wstring& path);
    ql::Preview::Kind KindForTest() const { return pv_.kind; }
    int TextStateForTest() const { return textState_; }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnWheel(float notches) override;
    void DropCaches() override;
    void OnHidden() override;
    bool ExtraAnimating() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
    void Present(ql::Preview&& p);
    void Place();
    enum : int { kIdClose = 1, kIdOpen = 2, kIdBody = 3, kIdCopyText = 4 };
    // "Copy Text" on a picture: idle, reading, copied, no text, failed.
    enum : int { kTextIdle, kTextReading, kTextCopied, kTextNone, kTextFailed };
    int textState_ = kTextIdle;
    double textAt_ = 0;
    ql::Preview pv_;
    ComPtr<ID2D1Bitmap1> bmp_;
    uint64_t bmpGen_ = 0;
    ComPtr<ID2D1BitmapBrush1> bmpBrush_;
    ID2D1Bitmap* bmpBrushFor_ = nullptr;
    ComPtr<IDWriteTextFormat> mono_;
    HWND explorer_ = nullptr;
    uint64_t gen_ = 0;
    float scroll_ = 0, pw_ = 0, ph_ = 0; // panel size in DIPs
    glass::Cache cache_;
};
