#include "shot.h"
#include "app.h"
#include "apps.h"
#include "dock.h"
#include "quicklook.h"

#include <knownfolders.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>

using namespace ui;

namespace shot {
namespace {
std::mutex g_ownM;
std::set<std::wstring> g_own;

// FOLDERID_Screenshots and BHID_DataObject, written out so no extra import library is needed.
const GUID kScreenshots = {0xb7bede81, 0xdf94, 0x4682, {0xa7, 0xd8, 0x57, 0xa5, 0x26, 0x20, 0xb8, 0x6f}};
} // namespace
const GUID kBhidDataObject = {0xb8c0bd9f, 0xed24, 0x455c, {0x83, 0xe6, 0xd5, 0x39, 0x0c, 0x4f, 0xe8, 0xc4}};
namespace {

std::wstring Known(const GUID& id) {
    PWSTR p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p)) && p) r = p;
    if (p) CoTaskMemFree(p);
    return r;
}
} // namespace

std::wstring Folder() {
    std::wstring f = Known(kScreenshots);
    if (f.empty()) {
        f = Known(FOLDERID_Pictures);
        if (f.empty()) return L"";
        f += L"\\Screenshots";
    }
    CreateDirectoryW(f.c_str(), nullptr);
    return f;
}

std::wstring FileName(const SYSTEMTIME& t) {
    wchar_t b[96];
    swprintf(b, 96, L"Screenshot %04u-%02u-%02u at %02u.%02u.%02u.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}

std::wstring FreePath(const std::wstring& folder, const SYSTEMTIME& t) {
    const std::wstring name = FileName(t);
    std::wstring p = folder + L"\\" + name;
    for (int i = 2; GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES && i < 100; ++i)
        p = folder + L"\\" + name.substr(0, name.size() - 4) + L" (" + std::to_wstring(i) + L").png";
    return p;
}

bool SavePng(const IconPixels& img, const std::wstring& path) {
    if (img.Empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    bool ok = SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    if (ok) ok = SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                 SUCCEEDED(frame->SetSize(img.w, img.h));
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (ok) ok = SUCCEEDED(frame->SetPixelFormat(&fmt));
    // The encoder may ask for another format (24-bit): convert when it does.
    if (ok && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        ok = SUCCEEDED(frame->WritePixels(img.h, img.w * 4, static_cast<UINT>(img.px.size()), const_cast<BYTE*>(img.px.data())));
    } else if (ok) {
        ComPtr<IWICBitmap> src;
        ComPtr<IWICFormatConverter> conv;
        ok = SUCCEEDED(wic->CreateBitmapFromMemory(img.w, img.h, GUID_WICPixelFormat32bppBGRA, img.w * 4, static_cast<UINT>(img.px.size()),
                                                   const_cast<BYTE*>(img.px.data()), &src)) &&
             SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
             SUCCEEDED(conv->Initialize(src.Get(), fmt, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
             SUCCEEDED(frame->WriteSource(conv.Get(), nullptr));
    }
    if (ok) ok = SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    stream.Reset();
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool PixelsFromDib(const void* dib, size_t bytes, IconPixels& out) {
    if (!dib || bytes < sizeof(BITMAPINFOHEADER)) return false;
    const auto* h = static_cast<const BITMAPINFOHEADER*>(dib);
    const int w = h->biWidth, hh = std::abs(h->biHeight);
    const bool topDown = h->biHeight < 0;
    const int bpp = h->biBitCount;
    if (w <= 0 || hh <= 0 || w > 32768 || hh > 32768 || (bpp != 24 && bpp != 32)) return false;
    if (h->biCompression != BI_RGB && h->biCompression != BI_BITFIELDS) return false;
    size_t offset = h->biSize;
    // Old-style headers keep three colour masks after the header for BI_BITFIELDS.
    if (h->biCompression == BI_BITFIELDS && h->biSize == sizeof(BITMAPINFOHEADER)) offset += 12;
    offset += static_cast<size_t>(h->biClrUsed) * 4;
    const size_t stride = (static_cast<size_t>(w) * bpp / 8 + 3) & ~static_cast<size_t>(3);
    if (bytes < offset + stride * hh) return false;
    const uint8_t* bits = static_cast<const uint8_t*>(dib) + offset;
    out.w = w;
    out.h = hh;
    out.px.resize(static_cast<size_t>(w) * hh * 4);
    for (int y = 0; y < hh; ++y) {
        const uint8_t* s = bits + stride * (topDown ? y : hh - 1 - y);
        uint8_t* d = &out.px[static_cast<size_t>(y) * w * 4];
        for (int x = 0; x < w; ++x) {
            d[x * 4 + 0] = s[x * (bpp / 8) + 0];
            d[x * 4 + 1] = s[x * (bpp / 8) + 1];
            d[x * 4 + 2] = s[x * (bpp / 8) + 2];
            d[x * 4 + 3] = 255; // screenshots are opaque; clipboard alpha is often left at 0
        }
    }
    return true;
}

bool ClipboardImage(HWND owner, IconPixels& out) {
    if (!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_DIBV5)) return false;
    bool open = false;
    for (int i = 0; i < 10 && !(open = OpenClipboard(owner)); ++i) Sleep(15);
    if (!open) return false;
    bool ok = false;
    HANDLE h = GetClipboardData(CF_DIB);
    if (!h) h = GetClipboardData(CF_DIBV5);
    if (h)
        if (const void* p = GlobalLock(h)) {
            ok = PixelsFromDib(p, GlobalSize(h), out);
            GlobalUnlock(h);
        }
    CloseClipboard();
    return ok;
}

bool IsImageFile(const std::wstring& path) {
    return mc::EndsWithI(path, L".png") || mc::EndsWithI(path, L".jpg") || mc::EndsWithI(path, L".jpeg") ||
           mc::EndsWithI(path, L".bmp") || mc::EndsWithI(path, L".gif") || mc::EndsWithI(path, L".webp");
}

void MarkOwn(const std::wstring& path) {
    std::lock_guard<std::mutex> l(g_ownM);
    if (g_own.size() > 64) g_own.clear();
    g_own.insert(mc::ToLower(path));
}

bool Watcher::Start(const std::wstring& folder, HWND notify, UINT msg) {
    Stop();
    if (folder.empty()) return false;
    dir_ = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir_ == INVALID_HANDLE_VALUE) return false;
    stopEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    folder_ = folder;
    notify_ = notify;
    msg_ = msg;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
    return true;
}

void Watcher::Stop() {
    stop_ = true;
    if (stopEv_) SetEvent(stopEv_);
    if (thread_.joinable()) thread_.join();
    if (dir_ != INVALID_HANDLE_VALUE) CloseHandle(dir_);
    if (stopEv_) CloseHandle(stopEv_);
    dir_ = INVALID_HANDLE_VALUE;
    stopEv_ = nullptr;
}

void Watcher::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); // for reading the picture (WIC)
    alignas(DWORD) uint8_t buf[8192];
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    while (!stop_ && ov.hEvent) {
        ResetEvent(ov.hEvent);
        if (!ReadDirectoryChangesW(dir_, buf, sizeof(buf), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, nullptr, &ov, nullptr)) break;
        // Sleeps here until a file appears in the folder or MacClone stops watching.
        const HANDLE waits[2] = {ov.hEvent, stopEv_};
        DWORD got = 0;
        if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
            CancelIoEx(dir_, &ov);
            GetOverlappedResult(dir_, &ov, &got, TRUE);
            break;
        }
        if (!GetOverlappedResult(dir_, &ov, &got, FALSE)) break;
        if (got == 0) continue; // too many changes at once: skip them
        std::vector<std::wstring> added;
        for (size_t off = 0;;) {
            const auto* fni = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buf + off);
            if (fni->Action == FILE_ACTION_ADDED || fni->Action == FILE_ACTION_RENAMED_NEW_NAME)
                added.push_back(folder_ + L"\\" + std::wstring(fni->FileName, fni->FileNameLength / sizeof(wchar_t)));
            if (!fni->NextEntryOffset) break;
            off += fni->NextEntryOffset;
        }
        for (const auto& p : added) {
            if (!IsImageFile(p)) continue;
            {
                std::lock_guard<std::mutex> l(g_ownM);
                if (g_own.count(mc::ToLower(p))) continue;
            }
            // Wait until the program writing it lets go (at most 3 seconds).
            for (int i = 0; i < 30 && !stop_; ++i) {
                HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                if (f != INVALID_HANDLE_VALUE) {
                    LARGE_INTEGER sz = {};
                    GetFileSizeEx(f, &sz);
                    CloseHandle(f);
                    if (sz.QuadPart > 0) break;
                }
                Sleep(100);
            }
            if (stop_) break;
            ql::Preview pv;
            if (!ql::Load(p, 640, pv) || pv.kind != ql::Preview::Image || pv.px.Empty()) continue;
            auto* r = new Ready{p, std::move(pv.px)};
            if (!PostMessageW(notify_, msg_, 0, reinterpret_cast<LPARAM>(r))) delete r;
        }
    }
    if (ov.hEvent) CloseHandle(ov.hEvent);
    CoUninitialize();
}
} // namespace shot

// ---- The thumbnail ------------------------------------------------------------------------------

namespace {
const float kPad = 26;       // room for the shadow
const float kMargin = 18;    // from the screen's edge
const double kStay = 5.0;    // seconds on screen (longer while the mouse is on it)
const UINT_PTR kTimerCheck = 1;
} // namespace

bool ShotThumb::Create() {
    if (!CreateWindowFor(L"MacClone.ShotThumb", WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, nullptr,
                         L"MacClone Screenshot"))
        return false;
    ExcludeFromCapture(true); // never in the next screenshot, as on the Mac
    return true;
}

void ShotThumb::Present(const std::wstring& path, const IconPixels& px) {
    if (px.Empty()) return;
    path_ = path;
    px_ = px;
    bmp_.Reset();
    brush_.Reset();
    leaving_ = dragging_ = false;
    if (menuMade_ && menu_.IsOpen()) menu_.Close();
    // As large as fits in 220 x 150, keeping the shape; very thin shots stay readable.
    const float k = std::min(220.0f / px.w, 150.0f / px.h);
    pw_ = std::max(60.0f, px.w * k);
    ph_ = std::max(40.0f, px.h * k);
    Place();
    const bool reduce = App::Get().Cfg().reduceMotion;
    Show(true, false);
    AnimateSlideIn(reduce ? 0.0f : (pw_ + kPad + kMargin) * scale_, 0.0f, reduce ? 0.2f : 0.45f, true);
    shownAt_ = mc::Now();
    SetTimer(hwnd_, kTimerCheck, 400, nullptr);
    Repaint();
}

void ShotThumb::Place() {
    const RECT m = App::Get().MonitorRect();
    HMONITOR hm = MonitorFromRect(&m, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(hm, &mi);
    UINT dx = 96, dy = 96;
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static GetDpi getDpi = reinterpret_cast<GetDpi>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor")));
    if (getDpi) getDpi(hm, 0, &dx, &dy);
    const float s = dx / 96.0f;
    int bottom = m.bottom;
    if (Dock* d = App::Get().DockPtr()) bottom -= d->ReservedHeight();
    bottom = std::min<int>(bottom, mi.rcWork.bottom);
    const int w = static_cast<int>(std::ceil((pw_ + 2 * kPad) * s)), h = static_cast<int>(std::ceil((ph_ + 2 * kPad) * s));
    // The picture's corner sits kMargin from the screen's edge and the dock; the shadow pad lies outside.
    const int x = m.right - static_cast<int>((kMargin - kPad) * s) - w;
    const int y = bottom - static_cast<int>((kMargin - kPad) * s) - h;
    SetBounds(x, y, w, h);
    UpdateScale();
}

void ShotThumb::Check() {
    if (!Visible() || leaving_ || dragging_) return;
    if (MouseInside() || (menuMade_ && menu_.IsOpen())) {
        shownAt_ = mc::Now(); // wait while the mouse is on it
        return;
    }
    if (mc::Now() - shownAt_ > kStay) Dismiss();
}

void ShotThumb::Dismiss() {
    if (!Visible() || leaving_) return;
    leaving_ = true;
    KillTimer(hwnd_, kTimerCheck);
    const bool reduce = App::Get().Cfg().reduceMotion;
    AnimateSlideOut(reduce ? 0.0f : (pw_ + kPad + kMargin) * scale_, 0.0f, reduce ? 0.15f : 0.3f);
}

void ShotThumb::OnHidden() {
    KillTimer(hwnd_, kTimerCheck);
    leaving_ = false;
    bmp_.Reset();
    brush_.Reset();
    px_ = IconPixels();
}

void ShotThumb::DropCaches() {
    bmp_.Reset();
    brush_.Reset();
}

bool ShotThumb::ExtraAnimating() { return false; }

LRESULT ShotThumb::HandleMore(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerCheck) {
        Check();
        return 0;
    }
    if (m == WM_LBUTTONDOWN) {
        downX_ = GET_X_LPARAM(l) / scale_;
        downY_ = GET_Y_LPARAM(l) / scale_;
    }
    return ImmSurface::HandleMore(m, w, l);
}

void ShotThumb::OnMouseMove() {
    Repaint();
    // Pressing on the picture and moving away starts a drag of the file into another app.
    if (PressId() == kIdPic && !dragging_ && !path_.empty() && std::hypot(MouseX() - downX_, MouseY() - downY_) > 6) DragOut();
}

void ShotThumb::DragOut() {
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(path_.c_str(), nullptr, IID_PPV_ARGS(&item)))) return;
    ComPtr<IDataObject> data;
    if (FAILED(item->BindToHandler(nullptr, shot::kBhidDataObject, IID_PPV_ARGS(&data)))) return;
    static bool ole = SUCCEEDED(OleInitialize(nullptr)); // drag and drop needs OLE on this thread
    if (!ole) return;
    dragging_ = true;
    DWORD effect = 0;
    // Windows draws the dragged picture and runs the drag until the button goes up.
    const HRESULT hr = SHDoDragDrop(hwnd_, data.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    dragging_ = false;
    if (hr == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE) Dismiss(); // dropped somewhere: done, as on the Mac
    else shownAt_ = mc::Now();
}

void ShotThumb::OnClick(int id) {
    if (id == kIdClose) {
        Dismiss();
        return;
    }
    if (id == kIdEdit && !path_.empty()) {
        const std::wstring path = path_;
        Dismiss();
        App::Get().OpenMarkup(path);
        return;
    }
    if (id == kIdPic && !path_.empty()) {
        apps::OpenAsync(path_);
        Dismiss();
    }
}

void ShotThumb::OnRightClick(int id) {
    if (id != kIdPic || path_.empty()) return;
    if (!menuMade_) menuMade_ = menu_.Create();
    if (!menuMade_) return;
    const std::wstring path = path_;
    std::vector<MenuItem> items;
    items.push_back(MenuItem::Act(mc::T(L"Buka", L"Open"), [this, path] {
        apps::OpenAsync(path);
        Dismiss();
    }));
    items.push_back(MenuItem::Act(mc::T(L"Tampilkan di Folder", L"Show in Folder"), [this, path] {
        const std::wstring args = L"/select,\"" + path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        Dismiss();
    }));
    // Copy puts the file on the clipboard: it pastes into Explorer, chats and mail.
    items.push_back(MenuItem::Act(mc::T(L"Salin", L"Copy"), [this, path] {
        ComPtr<IShellItem> item;
        ComPtr<IDataObject> data;
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            SUCCEEDED(item->BindToHandler(nullptr, shot::kBhidDataObject, IID_PPV_ARGS(&data)))) {
            static bool ole = SUCCEEDED(OleInitialize(nullptr));
            if (ole && SUCCEEDED(OleSetClipboard(data.Get()))) OleFlushClipboard();
        }
        Dismiss();
    }));
    items.push_back(MenuItem::Act(mc::T(L"Buramkan Bagian\u2026", L"Blur Parts\u2026"), [this, path] {
        Dismiss();
        App::Get().OpenMarkup(path);
    }));
    items.push_back(MenuItem::Sep());
    items.push_back(MenuItem::Act(mc::T(L"Hapus", L"Delete"), [this, path] {
        // To the Recycle Bin, so it can be brought back.
        std::wstring from = path;
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        SHFileOperationW(&op);
        Dismiss();
    }));
    items.push_back(MenuItem::Act(mc::T(L"Tutup", L"Close"), [this] { Dismiss(); }));
    menu_.Open(std::move(items), ToScreen(MouseX(), MouseY()));
    shownAt_ = mc::Now();
}

void ShotThumb::DrawUI(ID2D1DeviceContext* dc) {
    const D2D1_RECT_F pic = D2D1::RectF(kPad, kPad, kPad + pw_, kPad + ph_);
    const float rad = 7.0f;
    // A soft shadow under the picture.
    for (int i = 0; i < 6; ++i) {
        const float g = 2.0f + i * 3.0f;
        FillRR(dc, D2D1::RectF(pic.left - g * 0.6f, pic.top - g * 0.3f, pic.right + g * 0.6f, pic.bottom + g), rad + g, Rgba(0, 0, 0, 0.035f));
    }
    if (!px_.Empty() && (!bmp_ || bmpGen_ != Gfx::Get().Generation())) {
        bmp_ = Gfx::Get().MakeBitmap(px_);
        brush_.Reset();
        bmpGen_ = Gfx::Get().Generation();
    }
    if (bmp_ && !brush_) dc->CreateBitmapBrush(bmp_.Get(), nullptr, nullptr, &brush_);
    if (brush_) {
        brush_->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        brush_->SetTransform(D2D1::Matrix3x2F::Scale(pw_ / px_.w, ph_ / px_.h) * D2D1::Matrix3x2F::Translation(pic.left, pic.top));
        dc->FillRoundedRectangle(D2D1::RoundedRect(pic, rad, rad), brush_.Get());
    } else {
        FillRR(dc, pic, rad, Rgba(128, 128, 128, 0.5f));
    }
    const bool hot = HitArea(kIdPic, pic);
    StrokeRR(dc, Inset(pic, 0.5f, 0.5f), rad, Rgba(255, 255, 255, 0.85f), 1.5f);
    StrokeRR(dc, Inset(pic, -0.5f, -0.5f), rad + 0.5f, Rgba(0, 0, 0, 0.18f), 1.0f);
    if (hot && Pressed(kIdPic)) FillRR(dc, pic, rad, Rgba(0, 0, 0, 0.12f));
    // The close button shows while the mouse is on the thumbnail, at its top-left corner.
    if (MouseInside()) {
        const float cx = pic.left + 2, cy = pic.top + 2, r = 10;
        const D2D1_RECT_F xr = D2D1::RectF(cx - r, cy - r, cx + r, cy + r);
        const bool xh = HitArea(kIdClose, xr);
        FillCircle(dc, cx, cy, r, xh ? Rgba(70, 70, 74, 0.98f) : Rgba(40, 40, 44, 0.92f));
        StrokeRR(dc, xr, r, Rgba(255, 255, 255, 0.5f), 1.0f);
        GClose(dc, Inset(xr, 6.5f, 6.5f), Rgba(255, 255, 255, 0.95f));
        // Markup (blur) at the top-right corner.
        if (!path_.empty()) {
            const float ex = pic.right - 2, ey = pic.top + 2, er = 11;
            const D2D1_RECT_F mr = D2D1::RectF(ex - er, ey - er, ex + er, ey + er);
            const bool mh = HitArea(kIdEdit, mr);
            FillCircle(dc, ex, ey, er, mh ? Rgba(70, 70, 74, 0.98f) : Rgba(40, 40, 44, 0.92f));
            StrokeRR(dc, mr, er, Rgba(255, 255, 255, 0.5f), 1.0f);
            GMarkup(dc, Inset(mr, 5.0f, 5.0f), Rgba(255, 255, 255, 0.95f));
        }
    }
}
