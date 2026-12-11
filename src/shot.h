// Screenshots, the Mac way: after Print Screen, Win+Shift+S or any tool that saves into
// Pictures\Screenshots, a small picture of the shot slides into the corner for a few seconds.
// Click it to open the shot, drag it into any app (a chat, a mail) to drop the file there,
// right-click for more, or leave it and it slides away. A shot that only went to the clipboard is
// saved into Pictures\Screenshots too, so it can be found later, like on the Mac.
#pragma once
#include "imm.h"
#include "menu.h"

#include <atomic>
#include <thread>

namespace shot {
// Pictures\Screenshots (Windows' own screenshot folder), made if missing.
std::wstring Folder();
// "Screenshot 2026-12-11 at 18.40.12.png", the Mac's naming.
std::wstring FileName(const SYSTEMTIME& t);
// A free path in `folder` for a shot taken at `t` (adds " (2)" and so on when taken).
std::wstring FreePath(const std::wstring& folder, const SYSTEMTIME& t);
// Saves opaque BGRA pixels as a PNG file.
bool SavePng(const IconPixels& img, const std::wstring& path);
// A clipboard bitmap (CF_DIB / CF_DIBV5 bytes) as opaque top-down BGRA pixels.
bool PixelsFromDib(const void* dib, size_t bytes, IconPixels& out);
// The picture on the clipboard, if there is one.
bool ClipboardImage(HWND owner, IconPixels& out);
bool IsImageFile(const std::wstring& path);
extern const GUID kBhidDataObject; // asks a shell item for its drag-and-drop data
// Remembers a file MacClone itself saved, so the folder watcher doesn't announce it twice.
void MarkOwn(const std::wstring& path);

// A new shot, ready to show: its file and a small copy of its picture (at most 640 px).
struct Ready {
    std::wstring path;
    IconPixels px;
};
// Watches a folder for new pictures on a worker thread and, once each one is completely written,
// reads a small copy and posts `msg` with a new Ready* (the receiver deletes it).
class Watcher {
public:
    ~Watcher() { Stop(); }
    bool Start(const std::wstring& folder, HWND notify, UINT msg);
    void Stop();

private:
    void Run();
    std::wstring folder_;
    HWND notify_ = nullptr;
    UINT msg_ = 0;
    HANDLE dir_ = INVALID_HANDLE_VALUE;
    HANDLE stopEv_ = nullptr;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};
} // namespace shot

class ShotThumb : public ImmSurface {
public:
    bool Create();
    // Shows the shot `path` (its picture `px`, any size) in the corner.
    void Present(const std::wstring& path, const IconPixels& px);
    void Dismiss();
    bool IsOpen() const { return Visible() && !leaving_; }
    const std::wstring& PathForTest() const { return path_; }
    void TickForTest(double secondsLater) { shownAt_ -= secondsLater; Check(); }

protected:
    void DrawUI(ID2D1DeviceContext* dc) override;
    void OnClick(int id) override;
    void OnRightClick(int id) override;
    void OnMouseMove() override;
    void OnMouseLeave() override { Repaint(); }
    bool ExtraAnimating() override;
    void DropCaches() override;
    void OnHidden() override;
    LRESULT HandleMore(UINT m, WPARAM w, LPARAM l) override;

private:
public:
    enum : int { kIdPic = 1, kIdClose = 2, kIdEdit = 3 };
    void ClickForTest(int id) { OnClick(id); }

private:
    void Place();
    void Check(); // time to leave?
    void DragOut();
    std::wstring path_;
    IconPixels px_;
    ComPtr<ID2D1Bitmap1> bmp_;
    ComPtr<ID2D1BitmapBrush1> brush_;
    uint64_t bmpGen_ = 0;
    float pw_ = 0, ph_ = 0; // the picture's size in DIPs
    double shownAt_ = 0;
    bool leaving_ = false, dragging_ = false;
    float downX_ = 0, downY_ = 0;
    MenuPopup menu_;
    bool menuMade_ = false;
};
