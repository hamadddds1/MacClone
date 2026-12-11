#include "glass.h"

#include <d2d1effects.h>
#include <dxgi1_2.h>
#include <wincodec.h>

namespace {

// Effect ids, copied here so no extra GUID library is needed.
const GUID kClsidCrop = {0xe23f7110, 0x0e9a, 0x4324, {0xaf, 0x47, 0x6a, 0x2c, 0x0c, 0x46, 0xf3, 0x5b}};
const GUID kClsidBlur = {0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};
const GUID kClsidColorMatrix = {0x921f03d6, 0x641c, 0x47df, {0x85, 0x2d, 0xb4, 0xbb, 0x61, 0x53, 0xae, 0x11}};

struct Effects {
    ComPtr<ID2D1Effect> crop, blur, color;
    uint64_t gen = 0;
} g_fx;

bool EnsureEffects(ID2D1DeviceContext* dc) {
    const uint64_t gen = Gfx::Get().Generation();
    if (g_fx.gen == gen && g_fx.crop) return true;
    g_fx = Effects{};
    if (FAILED(dc->CreateEffect(kClsidCrop, &g_fx.crop)) || FAILED(dc->CreateEffect(kClsidBlur, &g_fx.blur)) ||
        FAILED(dc->CreateEffect(kClsidColorMatrix, &g_fx.color)))
        return false;
    g_fx.blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    g_fx.blur->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, static_cast<UINT32>(1)); // balanced
    g_fx.blur->SetInputEffect(0, g_fx.crop.Get());
    g_fx.color->SetInputEffect(0, g_fx.blur.Get());
    g_fx.gen = gen;
    return true;
}

// Saturation boost plus a slight brightness shift, like the vibrancy behind macOS glass.
D2D1_MATRIX_5X4_F SaturationMatrix(float s, float gain, float lift) {
    const float lr = 0.2126f, lg = 0.7152f, lb = 0.0722f, t = 1 - s;
    D2D1_MATRIX_5X4_F m = {};
    m.m[0][0] = (lr * t + s) * gain;
    m.m[0][1] = lr * t * gain;
    m.m[0][2] = lr * t * gain;
    m.m[1][0] = lg * t * gain;
    m.m[1][1] = (lg * t + s) * gain;
    m.m[1][2] = lg * t * gain;
    m.m[2][0] = lb * t * gain;
    m.m[2][1] = lb * t * gain;
    m.m[2][2] = (lb * t + s) * gain;
    m.m[3][3] = 1;
    m.m[4][0] = lift;
    m.m[4][1] = lift;
    m.m[4][2] = lift;
    return m;
}

bool Intersects(const RECT& a, const RECT& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

RECT PrimaryRect() {
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mc::HomeMonitor(), &mi);
    return mi.rcMonitor;
}

D2D1_COLOR_F C(float r, float g, float b, float a) { return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a); }

// The window a live wallpaper app (Wallpaper Engine, Lively and the like) draws into: it sits
// behind the desktop icons, in a WorkerW (or straight in Progman) that has no icon view.
HWND LiveWallpaperWindow() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return nullptr;
    auto isBehindIcons = [](HWND w) {
        wchar_t c[32] = {};
        GetClassNameW(w, c, 32);
        return !wcscmp(c, L"WorkerW") && IsWindowVisible(w) && !FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr);
    };
    auto drawn = [](HWND w) -> HWND {
        for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            if (IsWindowVisible(c)) return c;
        return nullptr;
    };
    // Windows 11 24H2 keeps the WorkerW inside Progman; older Windows makes it a top-level window.
    for (HWND w = GetWindow(progman, GW_CHILD); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (isBehindIcons(w))
            if (HWND c = drawn(w)) return c;
        wchar_t cls[32] = {};
        GetClassNameW(w, cls, 32);
        if (IsWindowVisible(w) && wcscmp(cls, L"SHELLDLL_DefView") && wcscmp(cls, L"WorkerW")) return w; // put straight in Progman
    }
    HWND found = nullptr;
    EnumWindows([](HWND w, LPARAM out) -> BOOL {
        wchar_t c[32] = {};
        GetClassNameW(w, c, 32);
        if (wcscmp(c, L"WorkerW") || !IsWindowVisible(w) || FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr)) return TRUE;
        for (HWND ch = GetWindow(w, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT))
            if (IsWindowVisible(ch)) {
                *reinterpret_cast<HWND*>(out) = ch;
                return FALSE;
            }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

// A still of the live wallpaper under the monitor, at w x h (premultiplied BGRA, opaque).
// False when there is none, or the copy came out blank (some apps can't be copied).
bool CaptureLiveWallpaper(const RECT& monitor, UINT w, UINT h, std::vector<uint8_t>& px) {
    HWND wnd = LiveWallpaperWindow();
    if (!wnd) return false;
    RECT wr = {};
    if (!GetWindowRect(wnd, &wr)) return false;
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    if (ww < 64 || wh < 64 || ww > 16384 || wh > 16384) return false;
    HDC screen = GetDC(nullptr);
    HDC full = CreateCompatibleDC(screen);
    HBITMAP fullBmp = CreateCompatibleBitmap(screen, ww, wh);
    HGDIOBJ oldFull = SelectObject(full, fullBmp);
    const bool printed = PrintWindow(wnd, full, 2 /*PW_RENDERFULLCONTENT*/) != FALSE;
    // Down to w x h, the monitor's part only (a wallpaper window can span every screen).
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = static_cast<LONG>(w);
    bi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC small = CreateCompatibleDC(screen);
    HBITMAP smallBmp = CreateDIBSection(small, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (printed && smallBmp && bits) {
        HGDIOBJ oldSmall = SelectObject(small, smallBmp);
        SetStretchBltMode(small, HALFTONE);
        SetBrushOrgEx(small, 0, 0, nullptr);
        StretchBlt(small, 0, 0, static_cast<int>(w), static_cast<int>(h), full, monitor.left - wr.left, monitor.top - wr.top,
                   monitor.right - monitor.left, monitor.bottom - monitor.top, SRCCOPY);
        GdiFlush();
        const uint8_t* p = static_cast<const uint8_t*>(bits);
        px.assign(p, p + static_cast<size_t>(w) * h * 4);
        // Blank (all one color) means the app's picture couldn't be copied.
        int lo = 255, hi = 0;
        for (size_t i = 0; i < px.size(); i += 4 * 97) {
            const int v = (px[i] + px[i + 1] * 2 + px[i + 2]) / 4;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        ok = hi - lo > 12;
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
        SelectObject(small, oldSmall);
    }
    if (smallBmp) DeleteObject(smallBmp);
    DeleteDC(small);
    SelectObject(full, oldFull);
    DeleteObject(fullBmp);
    DeleteDC(full);
    ReleaseDC(nullptr, screen);
    if (!ok) px.clear();
    return ok;
}

} // namespace

namespace glass {

Glass& Glass::Get() {
    static Glass g;
    return g;
}

void Glass::Start(HWND notify, int mode) {
    Stop();
    notify_ = notify;
    requested_ = mode;
    monitor_ = PrimaryRect();
    failed_ = false;
    haveFrame_ = false;
    needFullCopy_ = true;
    ReleaseSource();
    if (mode == kLive) {
        ComPtr<IDXGIAdapter1> adapter = Gfx::Get().Adapter();
        DXGI_ADAPTER_DESC1 desc = {};
        if (adapter && SUCCEEDED(adapter->GetDesc1(&desc))) {
            luid_ = desc.AdapterLuid;
            mode_ = kLive;
            stop_ = false;
            posted_ = false;
            frames_ = 0;
            seenFrames_ = 0;
            sharedHandle_ = nullptr;
            if (!wake_) wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            thread_ = std::thread([this] { CaptureThread(); });
            ++version_;
            return;
        }
        mc::Log(L"Glass: no GPU adapter for live blur; using the wallpaper");
        mode = kWallpaper;
    }
    mode_ = mode;
    if (mode_ == kWallpaper) ReloadWallpaper();
    ++version_;
}

void Glass::Stop() {
    if (thread_.joinable()) {
        stop_ = true;
        if (wake_) SetEvent(wake_);
        thread_.join();
    }
    sharedOnUi_.Reset();
    uiMutex_.Reset();
}

void Glass::Restart() { Start(notify_, requested_); }

void Glass::Resume() {
    if (!notify_) return;
    if (requested_ == kLive && (mode_ != kLive || failed_)) {
        mc::Log(L"Glass: trying live blur again");
        Restart();
        return;
    }
    if (mode_ == kLive) {
        awaitingFull_ = true;
        forceFull_ = true;
        if (wake_) SetEvent(wake_);
    }
}

void Glass::ReleaseSource() {
    source_.Reset();
    local_.Reset();
    sharedOnUi_.Reset();
    uiMutex_.Reset();
    haveFrame_ = false;
}

void Glass::SetInterest(const std::vector<RECT>& rects) {
    std::vector<RECT> rel;
    RECT box = {LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
    const LONG mw = monitor_.right - monitor_.left, mh = monitor_.bottom - monitor_.top;
    for (RECT r : rects) {
        OffsetRect(&r, -monitor_.left, -monitor_.top);
        r.left = std::max<LONG>(0, r.left);
        r.top = std::max<LONG>(0, r.top);
        r.right = std::min<LONG>(mw, r.right);
        r.bottom = std::min<LONG>(mh, r.bottom);
        if (r.right <= r.left || r.bottom <= r.top) continue;
        rel.push_back(r);
        box.left = std::min(box.left, r.left);
        box.top = std::min(box.top, r.top);
        box.right = std::max(box.right, r.right);
        box.bottom = std::max(box.bottom, r.bottom);
    }
    if (rel.empty()) box = RECT{};
    {
        std::lock_guard<std::mutex> lock(mu_);
        interest_ = rel;
        box_ = box;
    }
    if (wake_) SetEvent(wake_);
    // The capture thread keeps a mirror of the whole screen. When a panel moves somewhere new,
    // take in what the mirror got since the last copy (nothing, usually: then no new blur).
    if (mode_ == kLive && !rel.empty() && memcmp(&box, &lastBox_, sizeof(RECT)) != 0) {
        lastBox_ = box;
        OnCaptureMessage();
    }
}

bool Glass::EnsureSource() {
    Gfx& g = Gfx::Get();
    if (sourceGen_ != g.Generation()) {
        ReleaseSource();
        sourceGen_ = g.Generation();
        needFullCopy_ = true;
        if (mode_ == kWallpaper) ReloadWallpaper();
    }
    if (mode_ != kLive) return source_ != nullptr;
    if (!sharedOnUi_) {
        HANDLE h = sharedHandle_.load();
        if (!h || !g.D3D()) return false;
        if (FAILED(g.D3D()->OpenSharedResource(h, __uuidof(ID3D11Texture2D),
                                               reinterpret_cast<void**>(sharedOnUi_.GetAddressOf()))))
            return false;
        sharedOnUi_.As(&uiMutex_);
        D3D11_TEXTURE2D_DESC d = {};
        sharedOnUi_->GetDesc(&d);
        d.MiscFlags = 0;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.CPUAccessFlags = 0;
        if (FAILED(g.D3D()->CreateTexture2D(&d, nullptr, &local_))) return false;
        ComPtr<IDXGISurface> surf;
        local_.As(&surf);
        D2D1_BITMAP_PROPERTIES1 props = {};
        props.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
        props.dpiX = props.dpiY = 96.0f;
        if (FAILED(g.DC()->CreateBitmapFromDxgiSurface(surf.Get(), &props, &source_))) return false;
        sourceScale_ = 1.0f;
        needFullCopy_ = true;
    }
    return true;
}

void Glass::SetFrozen(bool frozen) {
    if (frozen_ == frozen) return;
    frozen_ = frozen;
    if (!frozen) {
        // What was copied while frozen may show MacClone: start the mirror over.
        if (mode_ == kLive) {
            awaitingFull_ = true;
            forceFull_ = true;
        }
        if (wake_) SetEvent(wake_);
    }
}

bool Glass::OnCaptureMessage() {
    posted_ = false;
    if (mode_ == kLive && haveFrame_ && (frozen_ || awaitingFull_)) return false;
    if (failed_ && mode_ == kLive) {
        mc::Log(L"Glass: live capture is not available; using the wallpaper");
        if (thread_.joinable()) {
            stop_ = true;
            SetEvent(wake_);
            thread_.join();
        }
        ReleaseSource();
        mode_ = kWallpaper;
        ReloadWallpaper();
        ++version_;
        return true;
    }
    if (mode_ != kLive || !EnsureSource()) return false;
    const uint64_t frames = frames_.load();
    if (frames == 0) return false;
    if (frames == seenFrames_ && !needFullCopy_) return false;
    RECT box;
    {
        std::lock_guard<std::mutex> lock(mu_);
        box = box_;
    }
    if (box.right <= box.left) return false;
    if (!uiMutex_ || FAILED(uiMutex_->AcquireSync(0, 8))) return false;
    ID3D11DeviceContext* ctx = nullptr;
    Gfx::Get().D3D()->GetImmediateContext(&ctx);
    if (ctx) {
        // The whole screen (a GPU-side copy): panels can then move anywhere without a new copy.
        ctx->CopyResource(local_.Get(), sharedOnUi_.Get());
        ctx->Release();
    }
    uiMutex_->ReleaseSync(0);
    seenFrames_ = frames;
    needFullCopy_ = false;
    lastBox_ = box;
    haveFrame_ = true;
    ++version_;
    return true;
}

namespace {
// Errors that only mean "not now": the lock screen or a UAC prompt holds the screen, the session is
// on another console (remote desktop, switched user), or the screen is changing mode.
bool Waitable(HRESULT hr) {
    return hr == E_ACCESSDENIED || hr == DXGI_ERROR_SESSION_DISCONNECTED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ||
           hr == DXGI_ERROR_MODE_CHANGE_IN_PROGRESS || hr == DXGI_ERROR_ACCESS_LOST;
}
} // namespace

void Glass::CaptureThread() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) {
        failed_ = true;
        PostMessageW(notify_, WM_MC_GLASS, 0, 0);
        return;
    }
    HMONITOR primary = mc::HomeMonitor(); // the screen MacClone lives on
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;
    for (UINT i = 0; !output; ++i) {
        ComPtr<IDXGIAdapter1> a;
        if (factory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 ad = {};
        a->GetDesc1(&ad);
        if (ad.AdapterLuid.LowPart != luid_.LowPart || ad.AdapterLuid.HighPart != luid_.HighPart) continue;
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> o;
            if (a->EnumOutputs(j, &o) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC d = {};
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == primary && d.Rotation <= DXGI_MODE_ROTATION_IDENTITY) {
                o.As(&output);
                adapter = a;
                break;
            }
        }
    }
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    if (!output || FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev,
                                            nullptr, &ctx))) {
        failed_ = true;
        PostMessageW(notify_, WM_MC_GLASS, 0, 0);
        return;
    }

    DXGI_OUTPUT_DESC od = {};
    output->GetDesc(&od);
    const UINT mw = od.DesktopCoordinates.right - od.DesktopCoordinates.left;
    const UINT mh = od.DesktopCoordinates.bottom - od.DesktopCoordinates.top;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = mw;
    td.Height = mh;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<ID3D11Texture2D> shared;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<IDXGIResource> res;
    HANDLE handle = nullptr;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &shared)) || FAILED(shared.As(&mutex)) ||
        FAILED(shared.As(&res)) || FAILED(res->GetSharedHandle(&handle))) {
        failed_ = true;
        PostMessageW(notify_, WM_MC_GLASS, 0, 0);
        return;
    }
    sharedHandle_ = handle;

    ComPtr<IDXGIOutputDuplication> dup;
    std::vector<BYTE> meta;
    int failures = 0;
    bool fullCopy = true;

    while (!stop_) {
        bool idle;
        {
            std::lock_guard<std::mutex> lock(mu_);
            idle = interest_.empty();
        }
        if (idle) {
            // Nothing on screen needs glass: let go of the duplication entirely until something does.
            dup.Reset();
            fullCopy = true;
            WaitForSingleObject(wake_, INFINITE);
            continue;
        }
        if (!dup) {
            HRESULT hr = output->DuplicateOutput(dev.Get(), &dup);
            if (FAILED(hr)) {
                dup.Reset();
                if (Waitable(hr)) { // the lock screen or UAC is up, or the session is elsewhere: wait
                    WaitForSingleObject(wake_, 1000);
                    continue;
                }
                if (++failures > 6) {
                    failed_ = true;
                    PostMessageW(notify_, WM_MC_GLASS, 0, 0);
                    return;
                }
                WaitForSingleObject(wake_, 1500);
                continue;
            }
            failures = 0;
            fullCopy = true;
        }

        DXGI_OUTDUPL_FRAME_INFO info = {};
        ComPtr<IDXGIResource> frame;
        HRESULT hr = dup->AcquireNextFrame(250, &info, &frame);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {
            dup.Reset();
            // Access is lost on every lock, UAC prompt or mode change; the next copy is a whole one.
            fullCopy = true;
            if (hr != DXGI_ERROR_ACCESS_LOST) WaitForSingleObject(wake_, Waitable(hr) ? 1000 : 200);
            continue;
        }

        if (forceFull_.exchange(false)) fullCopy = true;
        if (info.LastPresentTime.QuadPart != 0 || fullCopy) {
            std::vector<RECT> dirty;
            if (!fullCopy && info.TotalMetadataBufferSize > 0) {
                meta.resize(info.TotalMetadataBufferSize);
                UINT used = 0;
                if (SUCCEEDED(dup->GetFrameMoveRects(static_cast<UINT>(meta.size()),
                                                     reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(meta.data()), &used))) {
                    auto mv = reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(meta.data());
                    for (UINT i = 0; i < used / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++i) dirty.push_back(mv[i].DestinationRect);
                }
                used = 0;
                if (SUCCEEDED(dup->GetFrameDirtyRects(static_cast<UINT>(meta.size()),
                                                      reinterpret_cast<RECT*>(meta.data()), &used))) {
                    auto dr = reinterpret_cast<RECT*>(meta.data());
                    for (UINT i = 0; i < used / sizeof(RECT); ++i) dirty.push_back(dr[i]);
                }
            }
            if (fullCopy || dirty.size() > 48) dirty.assign(1, RECT{0, 0, static_cast<LONG>(mw), static_cast<LONG>(mh)});

            bool touches = false;
            {
                std::lock_guard<std::mutex> lock(mu_);
                for (const RECT& d : dirty)
                    for (const RECT& r : interest_)
                        if (Intersects(d, r)) touches = true;
            }
            ComPtr<ID3D11Texture2D> tex;
            if (!dirty.empty() && SUCCEEDED(frame.As(&tex)) && SUCCEEDED(mutex->AcquireSync(0, 100))) {
                // Keep a mirror of the whole screen, copying only what changed.
                for (RECT d : dirty) {
                    d.left = std::max<LONG>(0, d.left);
                    d.top = std::max<LONG>(0, d.top);
                    d.right = std::min<LONG>(mw, d.right);
                    d.bottom = std::min<LONG>(mh, d.bottom);
                    if (d.right <= d.left || d.bottom <= d.top) continue;
                    D3D11_BOX b = {static_cast<UINT>(d.left), static_cast<UINT>(d.top), 0, static_cast<UINT>(d.right),
                                   static_cast<UINT>(d.bottom), 1};
                    ctx->CopySubresourceRegion(shared.Get(), 0, d.left, d.top, 0, tex.Get(), 0, &b);
                }
                mutex->ReleaseSync(0);
                ++frames_;
                if (fullCopy) awaitingFull_ = false;
                fullCopy = false;
                if ((touches || frames_ == 1) && !posted_.exchange(true)) PostMessageW(notify_, WM_MC_GLASS, 0, 0);
            }
        }
        dup->ReleaseFrame();
    }
    sharedHandle_ = nullptr;
}

void Glass::ReloadWallpaper() {
    if (mode_ != kWallpaper) return;
    Gfx& g = Gfx::Get();
    if (!g.DC()) return;
    source_.Reset();
    sourceGen_ = g.Generation();
    monitor_ = PrimaryRect();
    const UINT mw = monitor_.right - monitor_.left, mh = monitor_.bottom - monitor_.top;
    sourceScale_ = 0.25f; // a quarter of the screen size is plenty for a strong blur
    const UINT w = std::max(1u, static_cast<UINT>(mw * sourceScale_)), h = std::max(1u, static_cast<UINT>(mh * sourceScale_));
    ComPtr<ID2D1Bitmap1> target = g.MakeTarget(w, h);
    if (!target) return;

    wallPx_.clear();
    wallW_ = wallH_ = 0;
    ComPtr<ID2D1Bitmap> picture;
    // A live wallpaper app draws over Windows' own picture: blur what is really on screen.
    std::vector<uint8_t> live;
    const bool wasLive = liveWallpaper_;
    liveWallpaper_ = CaptureLiveWallpaper(monitor_, w, h, live);
    if (liveWallpaper_) {
        g.DC()->CreateBitmap(D2D1::SizeU(w, h), live.data(), w * 4,
                             D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                             &picture);
        wallPx_ = std::move(live);
        wallW_ = static_cast<int>(w);
        wallH_ = static_cast<int>(h);
        if (!wasLive) mc::Log(L"Glass: blurring the live wallpaper app's picture");
    }
    wchar_t path[MAX_PATH] = {};
    if (!picture) SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    if (path[0]) {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv))) {
            // Scale on the CPU first so huge wallpapers do not exceed the GPU's bitmap limit.
            UINT fw = 0, fh = 0;
            frame->GetSize(&fw, &fh);
            ComPtr<IWICBitmapScaler> scaler;
            IWICBitmapSource* src = frame.Get();
            if (fw > 0 && fh > 0 && SUCCEEDED(wic->CreateBitmapScaler(&scaler))) {
                const float k = std::max(w / static_cast<float>(fw), h / static_cast<float>(fh));
                const UINT sw = std::max(1u, static_cast<UINT>(fw * k + 1)), sh = std::max(1u, static_cast<UINT>(fh * k + 1));
                if (SUCCEEDED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant))) src = scaler.Get();
            }
            if (SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                           WICBitmapPaletteTypeMedianCut))) {
                g.DC()->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &picture);
                // Keep the screen-sized middle on the CPU too, for the blur fallback.
                UINT cw = 0, ch = 0;
                conv->GetSize(&cw, &ch);
                if (cw >= w && ch >= h) {
                    wallPx_.assign(static_cast<size_t>(w) * h * 4, 0);
                    const WICRect rc = {static_cast<INT>((cw - w) / 2), static_cast<INT>((ch - h) / 2), static_cast<INT>(w), static_cast<INT>(h)};
                    if (SUCCEEDED(conv->CopyPixels(&rc, w * 4, static_cast<UINT>(wallPx_.size()), wallPx_.data()))) {
                        wallW_ = static_cast<int>(w);
                        wallH_ = static_cast<int>(h);
                    } else {
                        wallPx_.clear();
                    }
                }
            }
        }
    }

    ComPtr<ID2D1Image> old;
    g.DC()->GetTarget(&old);
    g.DC()->SetTarget(target.Get());
    g.DC()->BeginDraw();
    g.DC()->SetTransform(D2D1::Matrix3x2F::Identity());
    const DWORD bg = GetSysColor(COLOR_DESKTOP);
    g.DC()->Clear(D2D1::ColorF(GetRValue(bg) / 255.0f, GetGValue(bg) / 255.0f, GetBValue(bg) / 255.0f, 1.0f));
    if (picture) {
        // "Fill": cover the screen, cropping the middle.
        const D2D1_SIZE_F ps = picture->GetSize();
        const float k = std::max(w / ps.width, h / ps.height);
        const float dw = ps.width * k, dh = ps.height * k;
        g.DC()->DrawBitmap(picture.Get(), D2D1::RectF((w - dw) / 2, (h - dh) / 2, (w + dw) / 2, (h + dh) / 2), 1.0f,
                           D2D1_INTERPOLATION_MODE_LINEAR);
    }
    g.DC()->EndDraw();
    g.DC()->SetTarget(old.Get());
    source_ = target;
    haveFrame_ = true;
    ++version_;
}

ID2D1Bitmap1* Glass::CpuBlurred(ID2D1DeviceContext* dc, float blurPx, bool dark, float saturation) {
    const uint64_t gen = Gfx::Get().Generation();
    if (cpuBlur_ && cpuBlurGen_ == gen && cpuBlurAmount_ == blurPx && cpuBlurDark_ == dark && cpuBlurVersion_ == version_)
        return cpuBlur_.Get();
    // Runs only when the wallpaper, theme or blur setting changes, never per frame.
    (void)dc;
    if (wallPx_.empty()) {
        // No picture (plain colour desktop): the colour itself.
        const DWORD bg = GetSysColor(COLOR_DESKTOP);
        wallW_ = wallH_ = 8;
        wallPx_.assign(8 * 8 * 4, 255);
        for (size_t i = 0; i < wallPx_.size(); i += 4) {
            wallPx_[i] = GetBValue(bg);
            wallPx_[i + 1] = GetGValue(bg);
            wallPx_[i + 2] = GetRValue(bg);
        }
    }
    const int w = wallW_, h = wallH_;
    std::vector<float> px(static_cast<size_t>(w) * h * 3), tmp(px.size());
    for (size_t i = 0, j = 0; i < px.size(); i += 3, j += 4)
        for (int c = 0; c < 3; ++c) px[i + c] = wallPx_[j + c];
    // Three box blurs approximate a Gaussian (same strength as the GPU path).
    const int r = std::max(1, static_cast<int>(blurPx * sourceScale_ * 0.9f));
    auto pass = [&](std::vector<float>& in, std::vector<float>& out, bool horizontal) {
        const int n = horizontal ? w : h, lines = horizontal ? h : w;
        for (int l = 0; l < lines; ++l) {
            auto idx = [&](int i) { return horizontal ? (static_cast<size_t>(l) * w + i) * 3 : (static_cast<size_t>(i) * w + l) * 3; };
            for (int c = 0; c < 3; ++c) {
                float sum = 0;
                for (int i = -r; i <= r; ++i) sum += in[idx(std::min(n - 1, std::max(0, i)))+ c];
                for (int i = 0; i < n; ++i) {
                    out[idx(i) + c] = sum / (2 * r + 1);
                    sum += in[idx(std::min(n - 1, i + r + 1)) + c] - in[idx(std::max(0, i - r)) + c];
                }
            }
        }
    };
    for (int i = 0; i < 3; ++i) {
        pass(px, tmp, true);
        pass(tmp, px, false);
    }
    IconPixels out;
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * h * 4);
    const float gain = dark ? 0.82f : 1.0f, lift = dark ? 0.0f : 0.06f * 255;
    for (size_t i = 0, j = 0; i < px.size(); i += 3, j += 4) {
        const float b = px[i], g = px[i + 1], rr = px[i + 2];
        const float lum = 0.0722f * b + 0.7152f * g + 0.2126f * rr;
        for (int c = 0; c < 3; ++c) {
            const float v = (lum + (px[i + c] - lum) * saturation) * gain + lift;
            out.px[j + c] = static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, v)));
        }
        out.px[j + 3] = 255;
    }
    cpuBlur_ = Gfx::Get().MakeBitmap(out);
    cpuBlurGen_ = gen;
    cpuBlurAmount_ = blurPx;
    cpuBlurDark_ = dark;
    cpuBlurVersion_ = version_;
    return cpuBlur_.Get();
}

void Glass::DrawShadow(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, float size, float alpha) {
    if (size <= 0.5f || alpha <= 0) return;
    // Concentric rounded rectangles: growing a rounded rectangle by e gives exactly a rounded
    // rectangle with its radius grown by e, so the stack shades by true distance from the panel,
    // round at the corners like the panel itself. The darkness falls smoothly to nothing at
    // distance "size", which is where the window's region ends (Surface::SetHitShapes).
    const gfx::Reach k = gfx::ShadowReach(size);
    const int n = std::clamp(static_cast<int>(size / 1.25f), 3, 24);
    const float peak = alpha * 0.85f;
    auto target = [&](float d) {
        const float u = mc::Clamp(1.0f - d / size, 0, 1);
        return peak * u * u * std::sqrt(u); // u^2.5: soft tail, no visible ring
    };
    float outer = 0; // coverage of the layers already drawn (outside this one)
    for (int j = n - 1; j >= 0; --j) {
        const float e = size * (j + 1) / n;
        const float want = target(e - size / (2.0f * n));
        const float a = 1.0f - (1.0f - want) / std::max(0.001f, 1.0f - outer);
        outer = want;
        if (a <= 0.0005f) continue;
        const D2D1_RECT_F rr = D2D1::RectF(r.left - e, r.top + k.oy - e, r.right + e, r.bottom + k.oy + e);
        dc->FillRoundedRectangle(D2D1::RoundedRect(rr, radius + e, radius + e), Gfx::Get().Brush(D2D1::ColorF(0, 0, 0, a)));
    }
}

void Glass::DrawRim(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float radius, bool dark, float strength) {
    // Bright inner edge that catches light at the top-left and bottom-right corners, like liquid glass.
    // Made once per theme and strength; each use only moves its end points.
    struct RimBrush {
        uint64_t gen = ~0ull;
        bool dark = false;
        float strength = -1;
        ComPtr<ID2D1Brush> brush;
    };
    static RimBrush rims[4];
    RimBrush* rb = nullptr;
    for (auto& x : rims)
        if (x.gen == Gfx::Get().Generation() && x.dark == dark && x.strength == strength) rb = &x;
    if (!rb) {
        static int next = 0;
        rb = &rims[next++ % 4];
        rb->brush.Reset();
        const D2D1_GRADIENT_STOP stops[] = {
            // Dark glass keeps only a faint catch-light; a bright rim on a dark panel reads as an outline.
            {0.00f, D2D1::ColorF(1, 1, 1, (dark ? 0.20f : 0.75f) * strength)},
            {0.30f, D2D1::ColorF(1, 1, 1, (dark ? 0.05f : 0.28f) * strength)},
            {0.70f, D2D1::ColorF(1, 1, 1, (dark ? 0.03f : 0.20f) * strength)},
            {1.00f, D2D1::ColorF(1, 1, 1, (dark ? 0.12f : 0.55f) * strength)},
        };
        if (Gfx::IsWine()) {
            ComPtr<ID2D1SolidColorBrush> solid; // Wine draws gradient stops opaque (tests only)
            dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (dark ? 0.1f : 0.45f) * strength), &solid);
            rb->brush = solid;
        } else {
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1LinearGradientBrush> lin;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 4, &coll)))
                dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(1, 1)), coll.Get(), &lin);
            rb->brush = lin;
        }
        rb->gen = Gfx::Get().Generation();
        rb->dark = dark;
        rb->strength = strength;
    }
    ComPtr<ID2D1LinearGradientBrush> lin;
    if (rb->brush && SUCCEEDED(rb->brush.As(&lin))) {
        lin->SetStartPoint(D2D1::Point2F(r.left, r.top));
        lin->SetEndPoint(D2D1::Point2F(r.right, r.bottom));
    }
    if (rb->brush) {
        const D2D1_ROUNDED_RECT inner = {D2D1::RectF(r.left + 0.75f, r.top + 0.75f, r.right - 0.75f, r.bottom - 0.75f),
                                         std::max(0.0f, radius - 0.75f), std::max(0.0f, radius - 0.75f)};
        dc->DrawRoundedRectangle(inner, rb->brush.Get(), 1.0f);
    }
    // A hairline outside so the edge reads on any background.
    const D2D1_ROUNDED_RECT outer = {D2D1::RectF(r.left - 0.5f, r.top - 0.5f, r.right + 0.5f, r.bottom + 0.5f),
                                     radius + 0.5f, radius + 0.5f};
    dc->DrawRoundedRectangle(outer, Gfx::Get().Brush(D2D1::ColorF(0, 0, 0, (dark ? 0.30f : 0.10f) * strength)), 1.0f);
}

ID2D1BitmapBrush* Glass::BlurredBrush(ID2D1DeviceContext* dc, const Style& s, float* qOut) {
    Gfx& g = Gfx::Get();
    const uint64_t gen = g.Generation();
    ++useTick_;
    // Strong blurs lose nothing at a quarter of the screen size; light ones need half.
    const float q = s.blur >= 14.0f ? 0.25f : 0.5f;
    Blurred* b = nullptr;
    for (auto& x : blurred_)
        if (x.gen == gen && x.blur == s.blur && x.saturation == s.saturation && x.dark == s.dark && x.q == q) b = &x;
    if (!b) {
        b = &blurred_[0];
        for (auto& x : blurred_)
            if (x.used < b->used) b = &x;
        *b = Blurred{};
        b->blur = s.blur;
        b->saturation = s.saturation;
        b->dark = s.dark;
        b->q = q;
        b->gen = gen;
    }
    b->used = useTick_;
    *qOut = q;
    if (b->bmp && b->version == version_) return b->brush.Get();

    const UINT mw = static_cast<UINT>(monitor_.right - monitor_.left), mh = static_cast<UINT>(monitor_.bottom - monitor_.top);
    const UINT bw = std::max(1u, static_cast<UINT>(mw * q + 0.5f)), bh = std::max(1u, static_cast<UINT>(mh * q + 0.5f));
    if (!b->bmp || b->bmp->GetPixelSize().width != bw || b->bmp->GetPixelSize().height != bh) {
        b->bmp = g.MakeTarget(bw, bh);
        b->brush.Reset();
        if (!b->bmp) return nullptr;
        const D2D1_BITMAP_BRUSH_PROPERTIES bp = D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        dc->CreateBitmapBrush(b->bmp.Get(), bp, D2D1::BrushProperties(), &b->brush);
        if (!b->brush) return nullptr;
    }

    // Input at the blur's size: the wallpaper source already is small; the live picture is scaled
    // down once per change (shared by every look).
    ID2D1Image* input = source_.Get();
    float inScale = sourceScale_; // input pixels per screen pixel
    ComPtr<ID2D1Image> old;
    dc->GetTarget(&old);
    D2D1_MATRIX_3X2_F oldTransform;
    dc->GetTransform(&oldTransform);
    if (sourceScale_ > q * 1.01f) {
        if (!small_ || smallGen_ != gen || small_->GetPixelSize().width != bw || small_->GetPixelSize().height != bh) {
            small_ = g.MakeTarget(bw, bh);
            smallVersion_ = ~0ull;
            smallGen_ = gen;
        }
        if (small_ && smallVersion_ != version_) {
            dc->SetTarget(small_.Get());
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            const D2D1_SIZE_U ss = source_->GetPixelSize();
            dc->DrawBitmap(source_.Get(), D2D1::RectF(0, 0, static_cast<float>(bw), static_cast<float>(bh)), 1.0f,
                           D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                           D2D1::RectF(0, 0, static_cast<float>(ss.width), static_cast<float>(ss.height)));
            smallVersion_ = version_;
        }
        if (small_) {
            input = small_.Get();
            inScale = q;
        }
    }
    g_fx.crop->SetInput(0, input);
    g_fx.crop->SetValue(D2D1_CROP_PROP_RECT, D2D1::Vector4F(0, 0, mw * inScale, mh * inScale));
    g_fx.blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, std::max(0.5f, s.blur * inScale / 2.0f));
    g_fx.color->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,
                         SaturationMatrix(s.saturation, s.dark ? 0.82f : 1.0f, s.dark ? 0.0f : 0.06f));
    dc->SetTarget(b->bmp.Get());
    dc->SetTransform(D2D1::Matrix3x2F::Scale(q / inScale, q / inScale));
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    ComPtr<ID2D1Image> out;
    g_fx.color->GetOutput(&out);
    dc->DrawImage(out.Get(), D2D1::Point2F(0, 0), D2D1_INTERPOLATION_MODE_LINEAR);
    dc->SetTarget(old.Get());
    dc->SetTransform(oldTransform);
    b->version = version_;
    ++blurCount_;
    return b->brush.Get();
}

void Glass::Draw(ID2D1DeviceContext* dc, Cache& cache, const D2D1_RECT_F& rect, POINT origin, const Style& s) {
    const float w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (w < 1 || h < 1) return;
    const D2D1_ROUNDED_RECT shape = {rect, s.radius, s.radius};
    if (s.shadow) DrawShadow(dc, rect, s.radius, s.shadowSize, s.shadowAlpha);

    RECT screen = {origin.x + static_cast<LONG>(std::floor(rect.left)), origin.y + static_cast<LONG>(std::floor(rect.top)),
                   origin.x + static_cast<LONG>(std::ceil(rect.right)), origin.y + static_cast<LONG>(std::ceil(rect.bottom))};
    const bool onMonitor = screen.left >= monitor_.left - 2 && screen.top >= monitor_.top - 2 &&
                           screen.right <= monitor_.right + 2 && screen.bottom <= monitor_.bottom + 2;
    bool blurred = false;
    const bool haveSource = mode_ != kSolid && onMonitor && EnsureSource() && haveFrame_ && source_;
    if (haveSource && !EnsureEffects(dc) && mode_ == kWallpaper) {
        // No GPU blur: use the wallpaper blurred once on the CPU, drawn through a bitmap brush.
        if (ID2D1Bitmap1* pic = CpuBlurred(dc, s.blur, s.dark, s.saturation)) {
            // Drawn through a bitmap brush, so the rounded shape needs no clip or layer.
            const uint64_t gen = Gfx::Get().Generation();
            if (!cache.brush || cache.gen != gen || cache.version != cpuBlurVersion_) {
                cache.brush.Reset();
                cache.bmp.Reset();
                const D2D1_BITMAP_BRUSH_PROPERTIES bp = D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                                                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                dc->CreateBitmapBrush(pic, bp, D2D1::BrushProperties(), &cache.brush);
                cache.gen = gen;
                cache.version = cpuBlurVersion_;
            }
            if (cache.brush) {
                const float k = sourceScale_;
                cache.brush->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / k, 1.0f / k) *
                                          D2D1::Matrix3x2F::Translation(static_cast<float>(monitor_.left - origin.x),
                                                                        static_cast<float>(monitor_.top - origin.y)));
                dc->FillRoundedRectangle(shape, cache.brush.Get());
                blurred = true;
            }
        }
    } else if (haveSource && EnsureEffects(dc)) {
        float q = 0.25f;
        if (ID2D1BitmapBrush* brush = BlurredBrush(dc, s, &q)) {
            // Only the brush moves with the panel: no blur, no copy, no new bitmap per frame.
            brush->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / q, 1.0f / q) *
                                D2D1::Matrix3x2F::Translation(static_cast<float>(monitor_.left - origin.x),
                                                              static_cast<float>(monitor_.top - origin.y)));
            dc->FillRoundedRectangle(shape, brush);
            blurred = true;
        }
    }

    // Tint over the blur (or a frosted solid fill without one).
    const float tint = blurred ? 0.12f + s.tint * 0.6f : 0.86f + s.tint * 0.1f;
    dc->FillRoundedRectangle(shape, Gfx::Get().Brush(s.dark ? C(26, 26, 30, tint) : C(246, 246, 249, tint)));

    // A soft sheen from the top, the light that lives inside the glass.
    // Made once per window and theme; each frame only moves it.
    if (!cache.sheen || cache.sheenDark != s.dark || cache.sheenGen != Gfx::Get().Generation()) {
        cache.sheen.Reset();
        const D2D1_GRADIENT_STOP stops[] = {{0.0f, D2D1::ColorF(1, 1, 1, s.dark ? 0.09f : 0.30f)},
                                            {0.55f, D2D1::ColorF(1, 1, 1, 0.0f)}};
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &coll)))
            dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1)), coll.Get(),
                                          &cache.sheen);
        cache.sheenDark = s.dark;
        cache.sheenGen = Gfx::Get().Generation();
    }
    if (cache.sheen && !Gfx::IsWine()) { // Wine would draw it opaque
        cache.sheen->SetStartPoint(D2D1::Point2F(0, rect.top));
        cache.sheen->SetEndPoint(D2D1::Point2F(0, rect.top + std::min(h, 160.0f)));
        dc->FillRoundedRectangle(shape, cache.sheen.Get());
    }

    if (s.rim) DrawRim(dc, rect, s.radius, s.dark);
}

} // namespace glass
